#include "SyncFiles.h"

#include "core/Paths.h"
#include "core/TextFormat.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QMutex>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

namespace jv::sync {

namespace {

bool isTxt(const QString &name) { return name.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive); }

QString legacyTxtName(const QString &name)
{
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    return (dot > 0 ? name.left(dot) : name) + QStringLiteral(".txt");
}

// Begleit-TXT zu einer Hauptdatei: "<name>.txt", sonst der Altbestand "<stamm>.txt".
// Reine Textdokumente haben keine.
QString companionName(const QSet<QString> &names, const QString &name)
{
    if (isTxt(name))
        return {};
    const QString primary = name + QStringLiteral(".txt");
    if (names.contains(primary))
        return primary;
    const QString legacy = legacyTxtName(name);
    if (legacy != name && names.contains(legacy))
        return legacy;
    return {};
}

QString companionOnDisk(const QString &dir, const QString &name)
{
    if (isTxt(name))
        return {};
    const QDir d(dir);
    const QString primary = name + QStringLiteral(".txt");
    if (QFile::exists(d.filePath(primary)))
        return primary;
    const QString legacy = legacyTxtName(name);
    if (legacy != name && QFile::exists(d.filePath(legacy)))
        return legacy;
    return {};
}

QString hashFile(const QString &path, const std::atomic_bool *cancel)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buffer(1 << 20, Qt::Uninitialized);
    for (;;) {
        if (cancel && cancel->load())
            return {};
        const qint64 n = f.read(buffer.data(), buffer.size());
        if (n < 0)
            return {};
        if (n == 0)
            break;
        hash.addData(QByteArrayView(buffer.constData(), n));
    }
    return QString::fromLatin1(hash.result().toHex());
}

// Hash-Zwischenspeicher: absoluter Pfad -> Größe, Änderungszeit, Hash. Einmal je Programmlauf
// geladen, im Speicher gepflegt und am Ende jeder Bestandsaufnahme gesichert.
struct CacheEntry {
    qint64 size = 0, mtime = 0;
    QString hash;
};
QMutex &cacheMutex()
{
    static QMutex mutex;
    return mutex;
}
QString cacheFile() { return configDir() + QStringLiteral("/sync_hash_cache.json"); }

// Nur unter cacheMutex() benutzen.
QHash<QString, CacheEntry> &cacheLocked()
{
    static QHash<QString, CacheEntry> cache;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        QFile f(cacheFile());
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
                const QJsonObject e = it.value().toObject();
                cache.insert(it.key(), {qint64(e.value(QStringLiteral("s")).toDouble()),
                                        qint64(e.value(QStringLiteral("m")).toDouble()),
                                        e.value(QStringLiteral("h")).toString()});
            }
        }
    }
    return cache;
}

void saveCacheLocked()
{
    QJsonObject o;
    const QHash<QString, CacheEntry> &cache = cacheLocked();
    for (auto it = cache.constBegin(); it != cache.constEnd(); ++it)
        o.insert(it.key(), QJsonObject{{QStringLiteral("s"), double(it->size)},
                                       {QStringLiteral("m"), double(it->mtime)},
                                       {QStringLiteral("h"), it->hash}});
    QSaveFile f(cacheFile());
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    f.commit();
}

// Nach einer eigenen Dateiaktion: der alte Eintrag gilt nicht mehr.
void cacheForget(const QString &path)
{
    QMutexLocker lock(&cacheMutex());
    cacheLocked().remove(path);
}

QString snapshotFile(const QString &peerId, const QString &dbName)
{
    // Der Ordnername wird für den Dateinamen entschärft; der kurze Hash hält ähnliche Namen auseinander.
    const QString tag = QString::fromLatin1(
        QCryptographicHash::hash(dbName.toUtf8(), QCryptographicHash::Sha256).toHex().left(8));
    const QString dir = configDir() + QStringLiteral("/sync_snapshots");
    QDir().mkpath(dir);
    return dir + QStringLiteral("/%1__%2_%3.json").arg(sanitizeDbTagName(peerId), sanitizeDbTagName(dbName), tag);
}

} // namespace

QJsonObject DocEntry::toJson() const
{
    QJsonObject o{{QStringLiteral("name"), name},
                  {QStringLiteral("size"), double(size)},
                  {QStringLiteral("mtime"), double(mtime)},
                  {QStringLiteral("hash"), hash}};
    if (hasTxt()) {
        o.insert(QStringLiteral("txt"), txtName);
        o.insert(QStringLiteral("txt_hash"), txtHash);
        o.insert(QStringLiteral("txt_mtime"), double(txtMtime));
        o.insert(QStringLiteral("tags"), tags);
    }
    return o;
}

DocEntry DocEntry::fromJson(const QJsonObject &o)
{
    DocEntry e;
    e.name = o.value(QStringLiteral("name")).toString();
    e.size = qint64(o.value(QStringLiteral("size")).toDouble());
    e.mtime = qint64(o.value(QStringLiteral("mtime")).toDouble());
    e.hash = o.value(QStringLiteral("hash")).toString();
    e.txtName = o.value(QStringLiteral("txt")).toString();
    e.txtHash = o.value(QStringLiteral("txt_hash")).toString();
    e.txtMtime = qint64(o.value(QStringLiteral("txt_mtime")).toDouble());
    e.tags = o.value(QStringLiteral("tags")).toString();
    return e;
}

QJsonArray inventoryToJson(const Inventory &inventory)
{
    QJsonArray array;
    for (const DocEntry &e : inventory)
        array.append(e.toJson());
    return array;
}

Inventory inventoryFromJson(const QJsonArray &array)
{
    Inventory inventory;
    inventory.reserve(array.size());
    for (const QJsonValue &v : array) {
        DocEntry e = DocEntry::fromJson(v.toObject());
        // Namen von der Gegenstelle nie ungeprüft übernehmen.
        if (!isSafeName(e.name) || e.hash.isEmpty() || (e.hasTxt() && !isSafeName(e.txtName)))
            continue;
        inventory << e;
    }
    return inventory;
}

bool isSafeName(const QString &name)
{
    if (name.isEmpty() || name.size() > 255 || name == QLatin1String(".") || name == QLatin1String(".."))
        return false;
    if (name.startsWith(kTempPrefix))
        return false;
    for (const QChar c : name) {
        if (c == QLatin1Char('/') || c == QLatin1Char('\\') || c.unicode() < 0x20)
            return false;
#ifdef Q_OS_WIN
        // Laufwerks- und Datenstrom-Trenner sowie die unter Windows verbotenen Zeichen
        if (QStringLiteral(":*?\"<>|").contains(c))
            return false;
#endif
    }
    return true;
}

QString safePath(const QString &dir, const QString &name)
{
    if (dir.isEmpty() || !isSafeName(name))
        return {};
    const QString base = QDir::cleanPath(QDir(dir).absolutePath());
    const QString path = QDir::cleanPath(base + QLatin1Char('/') + name);
    // Gürtel und Hosenträger: der fertige Pfad muss unmittelbar im Ordner liegen.
    if (QFileInfo(path).absolutePath() != base || QFileInfo(path).fileName() != name)
        return {};
    return path;
}

bool buildInventory(const QString &dir, Inventory *out, const ProgressFn &progress,
                    const std::atomic_bool *cancel, QString *error)
{
    out->clear();
    const QDir d(dir);
    if (dir.isEmpty() || !d.exists()) {
        if (error)
            *error = QStringLiteral("The database folder does not exist.");
        return false;
    }
    removeStaleTempFiles(dir);
    const QString base = QDir::cleanPath(d.absolutePath());

    QStringList all = d.entryList(QDir::Files | QDir::Hidden | QDir::System, QDir::Name);
    all.erase(std::remove_if(all.begin(), all.end(), [](const QString &n) { return !isSafeName(n); }), all.end());
    const QSet<QString> names(all.cbegin(), all.cend());

    // Welche TXT-Dateien gehören als Begleittext zu einer Hauptdatei?
    QSet<QString> companions;
    QStringList docs;
    for (const QString &name : std::as_const(all)) {
        if (isTxt(name))
            continue;
        docs << name;
        const QString txt = companionName(names, name);
        if (!txt.isEmpty())
            companions.insert(txt);
    }
    for (const QString &name : std::as_const(all))
        if (isTxt(name) && !companions.contains(name))
            docs << name;   // Textdatei ohne Hauptdatei: selbst ein Dokument

    QHash<QString, CacheEntry> fresh;   // neue und bestätigte Einträge dieses Ordners
    auto hashOf = [&](const QString &name, qint64 *size, qint64 *mtime) -> QString {
        const QString path = base + QLatin1Char('/') + name;
        const QFileInfo fi(path);
        *size = fi.size();
        *mtime = fi.lastModified().toMSecsSinceEpoch();
        QString hash;
        {
            QMutexLocker lock(&cacheMutex());
            const CacheEntry cached = cacheLocked().value(path);
            if (cached.size == *size && cached.mtime == *mtime && cached.hash.size() == 64)
                hash = cached.hash;
        }
        if (hash.isEmpty())
            hash = hashFile(path, cancel);
        if (!hash.isEmpty())
            fresh.insert(path, {*size, *mtime, hash});
        return hash;
    };

    QElapsedTimer tick;
    tick.start();
    const int total = int(docs.size());
    bool ok = true;
    for (int i = 0; i < total; ++i) {
        if (cancel && cancel->load()) {
            ok = false;
            break;
        }
        DocEntry e;
        e.name = docs.at(i);
        e.hash = hashOf(e.name, &e.size, &e.mtime);
        if (e.hash.isEmpty()) {
            if (cancel && cancel->load()) {
                ok = false;
                break;
            }
            continue;   // nicht lesbar oder inzwischen verschwunden: auslassen
        }
        const QString txt = companionName(names, e.name);
        if (!txt.isEmpty()) {
            qint64 size = 0;
            const QString txtHash = hashOf(txt, &size, &e.txtMtime);
            if (!txtHash.isEmpty()) {
                e.txtName = txt;
                e.txtHash = txtHash;
                const QString first = readFirstLine(base + QLatin1Char('/') + txt).trimmed();
                if (isTxtHeaderLine(first))
                    e.tags = first;
            }
        }
        out->append(e);
        if (progress && (tick.elapsed() > 120 || i + 1 == total)) {
            progress(i + 1, total);
            tick.restart();
        }
    }
    if (progress && total == 0)
        progress(0, 0);

    {
        // Einträge dieses Ordners ersetzen, die der anderen Ordner behalten.
        QMutexLocker lock(&cacheMutex());
        QHash<QString, CacheEntry> &cache = cacheLocked();
        const QString prefix = base + QLatin1Char('/');
        if (ok)
            cache.removeIf([&prefix](const auto &entry) {
                return entry.key().startsWith(prefix) && !entry.key().mid(prefix.size()).contains(QLatin1Char('/'));
            });
        for (auto it = fresh.constBegin(); it != fresh.constEnd(); ++it)
            cache.insert(it.key(), it.value());
        saveCacheLocked();
    }
    if (!ok && error)
        *error = QStringLiteral("Cancelled.");
    return ok;
}

// --- Snapshot ---------------------------------------------------------------------------------

Snapshot loadSnapshot(const QString &peerId, const QString &dbName)
{
    Snapshot snapshot;
    QFile f(snapshotFile(peerId, dbName));
    if (!f.open(QIODevice::ReadOnly))
        return snapshot;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("db")).toString() != dbName || o.value(QStringLiteral("peer")).toString() != peerId)
        return snapshot;
    snapshot.valid = true;
    snapshot.entries = snapshotFromJson(o.value(QStringLiteral("docs")).toArray());
    return snapshot;
}

bool saveSnapshot(const QString &peerId, const QString &dbName, const QList<SnapEntry> &entries)
{
    QSaveFile f(snapshotFile(peerId, dbName));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    const QJsonObject o{{QStringLiteral("peer"), peerId},
                        {QStringLiteral("db"), dbName},
                        {QStringLiteral("time"), QDateTime::currentDateTime().toString(Qt::ISODate)},
                        {QStringLiteral("docs"), snapshotToJson(entries, false)}};
    f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    return f.commit();
}

QJsonArray snapshotToJson(const QList<SnapEntry> &entries, bool mirrored)
{
    QJsonArray array;
    for (const SnapEntry &e : entries)
        array.append(QJsonObject{{QStringLiteral("hash"), e.hash},
                                 {QStringLiteral("name"), mirrored ? e.peerName : e.name},
                                 {QStringLiteral("peer_name"), mirrored ? e.name : e.peerName}});
    return array;
}

QList<SnapEntry> snapshotFromJson(const QJsonArray &array)
{
    QList<SnapEntry> entries;
    entries.reserve(array.size());
    for (const QJsonValue &v : array) {
        const QJsonObject o = v.toObject();
        SnapEntry e{o.value(QStringLiteral("hash")).toString(), o.value(QStringLiteral("name")).toString(),
                    o.value(QStringLiteral("peer_name")).toString()};
        if (!e.hash.isEmpty())
            entries << e;
    }
    return entries;
}

QList<SnapEntry> makeSnapshot(const Inventory &local, const Inventory &remote, const Snapshot &previous)
{
    QList<SnapEntry> result;
    QHash<QString, QStringList> remoteByHash;   // Hash -> Namen drüben
    QHash<QString, QString> remoteHashByName;
    for (const DocEntry &e : remote) {
        remoteByHash[e.hash] << e.name;
        remoteHashByName.insert(e.name, e.hash);
    }
    QHash<QString, QString> localHashByName;
    QList<const DocEntry *> rest;
    // Erst gleiche Namen mit gleichem Inhalt, dann die übrigen über den Hash.
    for (const DocEntry &e : local) {
        localHashByName.insert(e.name, e.hash);
        if (remoteHashByName.value(e.name) == e.hash && remoteByHash[e.hash].removeOne(e.name))
            result.append({e.hash, e.name, e.name});
        else
            rest << &e;
    }
    for (const DocEntry *e : std::as_const(rest)) {
        const auto it = remoteByHash.find(e->hash);
        if (it != remoteByHash.end() && !it->isEmpty())
            result.append({e->hash, e->name, it->takeFirst()});
    }
    if (previous.valid) {
        // Noch nicht nachgezogene Löschungen: die Datei von damals liegt unverändert auf genau einer Seite.
        QSet<QString> pairedLocal, pairedRemote;
        for (const SnapEntry &e : std::as_const(result)) {
            pairedLocal.insert(e.name);
            pairedRemote.insert(e.peerName);
        }
        for (const SnapEntry &old : previous.entries) {
            const bool here = localHashByName.value(old.name) == old.hash && !pairedLocal.contains(old.name);
            const bool there = remoteHashByName.value(old.peerName) == old.hash && !pairedRemote.contains(old.peerName);
            if (here != there)
                result.append(old);
        }
    }
    return result;
}

// --- Dateiaktionen ----------------------------------------------------------------------------

QString trashFile(const QString &path)
{
    if (!QFileInfo::exists(path))
        return {};
    // Nie endgültig löschen: schlägt der Papierkorb fehl, bleibt die Datei liegen.
    if (!QFile::moveToTrash(path) || QFileInfo::exists(path))
        return QStringLiteral("Could not move '%1' to the system trash.").arg(QFileInfo(path).fileName());
    cacheForget(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    return {};
}

QString trashDocument(const QString &dir, const QString &name, bool companionOnly)
{
    const QString path = safePath(dir, name);
    if (path.isEmpty())
        return QStringLiteral("Invalid file name.");
    if (companionOnly) {
        if (!isTxt(name))
            return QStringLiteral("Not a text file.");
        return trashFile(path);
    }
    if (!QFileInfo::exists(path))
        return QStringLiteral("'%1' does not exist.").arg(name);
    const QString txt = companionOnDisk(dir, name);
    QString error = trashFile(path);
    if (error.isEmpty() && !txt.isEmpty())
        error = trashFile(QDir(dir).filePath(txt));
    return error;
}

QString renameDocument(const QString &dir, const QString &oldName, const QString &newName, QString *newTxtName)
{
    if (newTxtName)
        newTxtName->clear();
    const QString from = safePath(dir, oldName), to = safePath(dir, newName);
    if (from.isEmpty() || to.isEmpty())
        return QStringLiteral("Invalid file name.");
    if (oldName == newName) {
        if (newTxtName)
            *newTxtName = companionOnDisk(dir, oldName);
        return {};
    }
    if (!QFileInfo::exists(from))
        return QStringLiteral("'%1' does not exist.").arg(oldName);
    // Auf Dateisystemen ohne Groß-/Kleinschreibung "gibt" es das Ziel schon, wenn sich nur die Schreibweise ändert.
    const bool caseOnly = oldName.compare(newName, Qt::CaseInsensitive) == 0;
    if (!caseOnly && QFileInfo::exists(to))
        return QStringLiteral("'%1' already exists.").arg(newName);
    const QString txt = companionOnDisk(dir, oldName);
    QString txtTo;
    if (!txt.isEmpty()) {
        // Die Begleit-TXT behält ihr Namensschema, weicht aber auf "<name>.txt" aus, wenn der alte Stil belegt ist.
        const QString primary = newName + QStringLiteral(".txt");
        txtTo = txt == oldName + QStringLiteral(".txt") ? primary : legacyTxtName(newName);
        if (txtTo != primary && QFileInfo::exists(QDir(dir).filePath(txtTo)) && txtTo.compare(txt, Qt::CaseInsensitive) != 0)
            txtTo = primary;
        if (QFileInfo::exists(QDir(dir).filePath(txtTo)) && txtTo.compare(txt, Qt::CaseInsensitive) != 0)
            return QStringLiteral("'%1' already exists.").arg(txtTo);
    }
    if (!QFile::rename(from, to))
        return QStringLiteral("Could not rename '%1'.").arg(oldName);
    cacheForget(from);
    cacheForget(to);
    if (!txt.isEmpty() && !QFile::rename(QDir(dir).filePath(txt), QDir(dir).filePath(txtTo))) {
        QFile::rename(to, from);   // zusammen oder gar nicht
        return QStringLiteral("Could not rename the text file of '%1'.").arg(oldName);
    }
    if (!txt.isEmpty()) {
        cacheForget(safePath(dir, txt));
        cacheForget(safePath(dir, txtTo));
    }
    if (newTxtName)
        *newTxtName = txtTo;
    return {};
}

void removeStaleTempFiles(const QString &dir)
{
    const QDir d(dir);
    const QDateTime limit = QDateTime::currentDateTime().addDays(-1);
    const QFileInfoList stale = d.entryInfoList({kTempPrefix + QStringLiteral("*.part")}, QDir::Files | QDir::Hidden);
    for (const QFileInfo &fi : stale)
        if (fi.lastModified() < limit)
            QFile::remove(fi.absoluteFilePath());
}

// --- FileReceiver -----------------------------------------------------------------------------

bool FileReceiver::begin(const QString &dir, const QString &finalName, QString *error)
{
    abort();
    m_finalPath = safePath(dir, finalName);
    if (m_finalPath.isEmpty()) {
        *error = QStringLiteral("Invalid file name.");
        return false;
    }
    m_hash.reset();
    m_file.setFileName(QDir(dir).filePath(kTempPrefix + QUuid::createUuid().toString(QUuid::Id128) + QStringLiteral(".part")));
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        *error = QStringLiteral("Could not write into the database folder: %1").arg(m_file.errorString());
        return false;
    }
    return true;
}

bool FileReceiver::write(const QByteArray &chunk, QString *error)
{
    if (!m_file.isOpen())
        return false;
    if (m_file.write(chunk) != chunk.size()) {
        *error = QStringLiteral("Could not write '%1': %2").arg(QFileInfo(m_finalPath).fileName(), m_file.errorString());
        abort();
        return false;
    }
    m_hash.addData(chunk);
    return true;
}

bool FileReceiver::commit(qint64 mtimeMs, const QString &expectedHash, bool replace, QString *error)
{
    if (!m_file.isOpen())
        return false;
    const QString name = QFileInfo(m_finalPath).fileName();
    auto fail = [&](const QString &message) {
        *error = message;
        abort();
        return false;
    };
    if (!m_file.flush())
        return fail(QStringLiteral("Could not write '%1': %2").arg(name, m_file.errorString()));
    if (!expectedHash.isEmpty() && QString::fromLatin1(m_hash.result().toHex()) != expectedHash)
        return fail(QStringLiteral("'%1' arrived damaged (checksum mismatch).").arg(name));
    if (mtimeMs > 0)
        m_file.setFileTime(QDateTime::fromMSecsSinceEpoch(mtimeMs), QFileDevice::FileModificationTime);
    m_file.close();
    if (QFileInfo::exists(m_finalPath)) {
        if (!replace)
            return fail(QStringLiteral("'%1' already exists.").arg(name));
        const QString trashError = trashFile(m_finalPath);
        if (!trashError.isEmpty())
            return fail(trashError);
    }
    if (!QFile::rename(m_file.fileName(), m_finalPath))
        return fail(QStringLiteral("Could not store '%1'.").arg(name));
    m_file.setFileName(QString());
    {
        // Der Hash der eben geschriebenen Datei ist bekannt – nicht noch einmal lesen müssen, und vor
        // allem keinen alten Eintrag stehen lassen (gleiche Größe und Zeit, anderer Inhalt).
        const QFileInfo fi(m_finalPath);
        QMutexLocker lock(&cacheMutex());
        cacheLocked().insert(m_finalPath, {fi.size(), fi.lastModified().toMSecsSinceEpoch(),
                                           QString::fromLatin1(m_hash.result().toHex())});
    }
    return true;
}

void FileReceiver::abort()
{
    if (m_file.isOpen())
        m_file.close();
    if (!m_file.fileName().isEmpty()) {
        QFile::remove(m_file.fileName());   // nur die eigene Hilfsdatei
        m_file.setFileName(QString());
    }
}

} // namespace jv::sync
