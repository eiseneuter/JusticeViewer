#include "SyncWorker.h"

#include "SyncSettings.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QTimer>

namespace jv::sync {

namespace {

QString quoted(const QStringList &names)
{
    QStringList out;
    for (const QString &name : names)
        out << QStringLiteral("“%1”").arg(name);
    return out.isEmpty() ? QStringLiteral("none") : out.join(QStringLiteral(", "));
}

// Rechnername als Teil eines Dateinamens.
QString hostForFileName(QString host)
{
    for (QChar &c : host)
        if (QStringLiteral("/\\:*?\"<>|").contains(c) || c.unicode() < 0x20)
            c = QLatin1Char('_');
    host = host.trimmed();
    return host.isEmpty() ? QStringLiteral("other computer") : host.left(40);
}

QString suffixedName(const QString &name, const QString &host, const QSet<QString> &taken)
{
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const QString stem = dot > 0 ? name.left(dot) : name, ext = dot > 0 ? name.mid(dot) : QString();
    for (int n = 1;; ++n) {
        const QString candidate = n == 1 ? QStringLiteral("%1 (from %2)%3").arg(stem, host, ext)
                                         : QStringLiteral("%1 (from %2 %4)%3").arg(stem, host, ext).arg(n);
        if (!taken.contains(candidate) && !taken.contains(candidate + QStringLiteral(".txt")))
            return candidate;
    }
}

} // namespace

QString ExecResult::summary() const
{
    QStringList parts;
    auto add = [&parts](int n, const QString &one, const QString &many) {
        if (n > 0)
            parts << (n == 1 ? one : many.arg(n));
    };
    add(copiedToRemote, QStringLiteral("1 document copied to the other computer"),
        QStringLiteral("%1 documents copied to the other computer"));
    add(copiedToLocal, QStringLiteral("1 document copied to this computer"),
        QStringLiteral("%1 documents copied to this computer"));
    add(trashedLocal, QStringLiteral("1 document moved to the trash here"),
        QStringLiteral("%1 documents moved to the trash here"));
    add(trashedRemote, QStringLiteral("1 document moved to the trash there"),
        QStringLiteral("%1 documents moved to the trash there"));
    add(renamed, QStringLiteral("1 document renamed"), QStringLiteral("%1 documents renamed"));
    add(textUpdates, QStringLiteral("1 text/tag update"), QStringLiteral("%1 text/tag updates"));
    add(keptBoth, QStringLiteral("1 document kept in both versions"),
        QStringLiteral("%1 documents kept in both versions"));
    add(skipped, QStringLiteral("1 skipped"), QStringLiteral("%1 skipped"));
    if (parts.isEmpty())
        return QStringLiteral("Nothing had to be changed.");
    return parts.join(QStringLiteral(", ")) + QLatin1Char('.');
}

SyncWorker::SyncWorker(QObject *parent) : QObject(parent), m_client(this), m_keepAlive(new QTimer(this))
{
    qRegisterMetaType<jv::sync::Comparison>();
    qRegisterMetaType<jv::sync::ExecResult>();
    qRegisterMetaType<QList<jv::sync::Item>>();
    m_client.setCancelFlag(&m_cancel);
    // Solange der Benutzer den Vergleich studiert, hält ein gelegentliches Lebenszeichen die Verbindung offen.
    m_keepAlive->setInterval(60 * 1000);
    connect(m_keepAlive, &QTimer::timeout, this, [this] {
        if (m_client.isConnected())
            m_client.ping();
    });
}

void SyncWorker::connectPeer(const QString &host, quint16 port, const QByteArray &key)
{
    m_cancel.store(false);
    if (!m_client.connectToPeer(host, port, key.isEmpty() ? syncKey() : key)) {
        emit connectFailed(int(m_client.failure()), m_client.errorString());
        return;
    }
    m_keepAlive->start();
    emit connected(m_client.peer().host, m_client.peer().deviceId);
}

void SyncWorker::disconnectPeer()
{
    m_keepAlive->stop();
    m_client.close();
}

bool SyncWorker::refreshInventories(const QString &hereText, const QString &thereText, QString *error)
{
    if (!m_client.requestInventory()) {
        *error = m_client.errorString();
        return false;
    }
    if (!buildInventory(m_dir, &m_local, [&](int done, int total) { emit progress(hereText, done, total); },
                        &m_cancel, error)) {
        m_client.close();   // die Antwort der Gegenstelle steht noch aus – Verbindung nicht weiterverwenden
        return false;
    }
    emit progress(thereText, 0, 0);
    if (!m_client.readInventory(&m_remote, [&](int done, int total) { emit progress(thereText, done, total); })) {
        *error = m_client.errorString();
        return false;
    }
    return true;
}

void SyncWorker::prepare(const QString &localDir)
{
    m_cancel.store(false);
    m_dir = QDir::cleanPath(QDir(localDir).absolutePath());
    m_dbName = QFileInfo(m_dir).fileName();
    const QString host = m_client.peer().host;

    QStringList remoteDbs;
    if (!m_client.listDatabases(&remoteDbs)) {
        emit prepareFailed(OtherError, m_client.errorString());
        return;
    }
    if (!remoteDbs.contains(m_dbName)) {
        emit prepareFailed(NoDatabase,
                           QStringLiteral("%1 has no database folder named “%2”.\n\n"
                                          "This computer: “%2”\n%1: %3\n\n"
                                          "Only databases whose folders have exactly the same name can be synchronized. "
                                          "Open the matching database on one of the two computers and try again.")
                               .arg(host, m_dbName, quoted(remoteDbs)));
        return;
    }
    if (!m_client.openDatabase(m_dbName)) {
        emit prepareFailed(m_client.errorCode() == QLatin1String("no_database") ? NoDatabase : OtherError,
                           m_client.errorString());
        return;
    }
    QString error;
    if (!refreshInventories(QStringLiteral("Reading the documents on this computer…"),
                            QStringLiteral("Waiting for %1 to read its documents…").arg(host), &error)) {
        emit prepareFailed(OtherError, error);
        return;
    }
    m_snapshot = loadSnapshot(m_client.peer().deviceId, m_dbName);
    m_comparison = compare(m_local, m_remote, m_snapshot);
    if (m_comparison.items.isEmpty()) {
        // Alles gleich: den Stand trotzdem festhalten, damit spätere Löschungen erkannt werden.
        const QList<SnapEntry> snapshot = makeSnapshot(m_local, m_remote, m_snapshot);
        if (saveSnapshot(m_client.peer().deviceId, m_dbName, snapshot))
            m_client.done(snapshot);
    }
    emit compared(m_comparison);
}

bool SyncWorker::finishSync(ExecResult *result)
{
    QString error;
    if (!refreshInventories(QStringLiteral("Checking the result on this computer…"),
                            QStringLiteral("Checking the result on %1…").arg(m_client.peer().host), &error))
        return false;
    const QList<SnapEntry> snapshot = makeSnapshot(m_local, m_remote, m_snapshot);
    Snapshot fresh;
    fresh.valid = true;
    fresh.entries = snapshot;
    result->remaining = int(compare(m_local, m_remote, fresh).items.size());
    if (!saveSnapshot(m_client.peer().deviceId, m_dbName, snapshot))
        return false;
    m_snapshot = fresh;
    return m_client.done(snapshot);
}

void SyncWorker::execute(const QList<Item> &chosen)
{
    m_cancel.store(false);
    ExecResult result;
    QList<Item> items = chosen;
    const QString remoteHost = m_client.peer().host;
    const QDir dir(m_dir);

    QSet<QString> taken;   // alle Namen beider Seiten, für "Keep both"
    for (const Inventory *inventory : {&m_local, &m_remote})
        for (const DocEntry &e : *inventory) {
            taken.insert(e.name);
            if (e.hasTxt())
                taken.insert(e.txtName);
        }

    QString localError;   // Fehler einer rein lokalen Dateiaktion des laufenden Eintrags
    // Begleit-TXT von src zum Dokument dstName der anderen Seite bringen (dst: dortiger Eintrag, falls vorhanden).
    auto copyCompanion = [&](bool toRemote, const DocEntry &src, const QString &dstName, const DocEntry *dst) -> bool {
        const bool dstHasTxt = dst && dst->hasTxt();
        if (!src.hasTxt()) {
            if (!dstHasTxt)
                return true;
            if (toRemote)
                return m_client.trashDocument(dst->txtName, true);
            localError = trashFile(dir.filePath(dst->txtName));
            return localError.isEmpty();
        }
        const QString target = dstHasTxt ? dst->txtName : dstName + QStringLiteral(".txt");
        return toRemote ? m_client.putFile(dir.filePath(src.txtName), target, dstHasTxt)
                        : m_client.getFile(src.txtName, m_dir, target, dstHasTxt);
    };
    auto copyDoc = [&](bool toRemote, const DocEntry &src, const QString &dstName, const DocEntry *dst) -> bool {
        const bool sent = toRemote ? m_client.putFile(dir.filePath(src.name), dstName, dst != nullptr)
                                   : m_client.getFile(src.name, m_dir, dstName, dst != nullptr);
        if (!sent)
            return false;
        (toRemote ? result.remoteChanged : result.localChanged) = true;
        return copyCompanion(toRemote, src, dstName, dst);
    };

    // Umbenennungen zuerst: die zugehörigen Text-Einträge arbeiten danach mit den neuen Namen.
    QList<int> order;
    for (int i = 0; i < items.size(); ++i)
        if (items.at(i).category == Category::Renamed)
            order << i;
    for (int i = 0; i < items.size(); ++i)
        if (items.at(i).category != Category::Renamed)
            order << i;

    int step = 0;
    const int total = int(order.size());
    for (const int index : std::as_const(order)) {
        Item &item = items[index];
        const Action action = resolvedAction(item);
        const QString name = item.displayName();
        ++step;
        if (action == Action::Skip) {
            ++result.skipped;
            continue;
        }
        if (!m_client.isConnected() || m_cancel.load()) {
            result.aborted = true;
            break;
        }
        localError.clear();
        bool ok = false;
        switch (action) {
        case Action::CopyToRemote:
            emit progress(QStringLiteral("Copying “%1” to %2…").arg(name, remoteHost), step, total);
            if ((ok = copyDoc(true, item.local, item.local.name, nullptr)))
                ++result.copiedToRemote;
            break;
        case Action::CopyToLocal:
            emit progress(QStringLiteral("Copying “%1” to this computer…").arg(name), step, total);
            if ((ok = copyDoc(false, item.remote, item.remote.name, nullptr)))
                ++result.copiedToLocal;
            break;
        case Action::TrashLocal:
            emit progress(QStringLiteral("Moving “%1” to the trash…").arg(name), step, total);
            localError = trashDocument(m_dir, item.local.name);
            if ((ok = localError.isEmpty())) {
                ++result.trashedLocal;
                result.localChanged = true;
            }
            break;
        case Action::TrashRemote:
            emit progress(QStringLiteral("Moving “%1” to the trash on %2…").arg(name, remoteHost), step, total);
            if ((ok = m_client.trashDocument(item.remote.name))) {
                ++result.trashedRemote;
                result.remoteChanged = true;
            }
            break;
        case Action::UseLocalName:
        case Action::UseRemoteName: {
            emit progress(QStringLiteral("Renaming “%1”…").arg(action == Action::UseLocalName ? item.remote.name : item.local.name),
                          step, total);
            QString newTxt;
            if (action == Action::UseLocalName) {
                ok = m_client.renameDocument(item.remote.name, item.local.name, &newTxt);
                result.remoteChanged |= ok;
            } else {
                localError = renameDocument(m_dir, item.local.name, item.remote.name, &newTxt);
                ok = localError.isEmpty();
                result.localChanged |= ok;
            }
            if (!ok)
                break;
            ++result.renamed;
            for (Item &other : items) {
                if (other.renameItem != index)
                    continue;
                DocEntry &entry = action == Action::UseLocalName ? other.remote : other.local;
                entry.name = action == Action::UseLocalName ? item.local.name : item.remote.name;
                entry.txtName = newTxt;
            }
            break;
        }
        case Action::KeepLocal:
            emit progress(QStringLiteral("Copying “%1” to %2…").arg(name, remoteHost), step, total);
            if ((ok = copyDoc(true, item.local, item.remote.name, &item.remote)))
                ++result.copiedToRemote;
            break;
        case Action::KeepRemote:
            emit progress(QStringLiteral("Copying “%1” to this computer…").arg(name), step, total);
            if ((ok = copyDoc(false, item.remote, item.local.name, &item.local)))
                ++result.copiedToLocal;
            break;
        case Action::KeepBoth: {
            // Die Fassung von drüben bekommt auf beiden Rechnern den Namenszusatz, unsere behält den Namen.
            emit progress(QStringLiteral("Keeping both versions of “%1”…").arg(name), step, total);
            const QString other = suffixedName(item.remote.name, hostForFileName(remoteHost), taken);
            QString newTxt;
            if (!m_client.renameDocument(item.remote.name, other, &newTxt))
                break;
            result.remoteChanged = true;
            taken.insert(other);
            DocEntry theirs = item.remote;
            theirs.name = other;
            theirs.txtName = newTxt;
            ok = copyDoc(false, theirs, other, nullptr) && copyDoc(true, item.local, item.local.name, nullptr);
            if (ok)
                ++result.keptBoth;
            break;
        }
        case Action::TakeLocal:
            emit progress(QStringLiteral("Updating the text of “%1” on %2…").arg(name, remoteHost), step, total);
            if ((ok = copyCompanion(true, item.local, item.remote.name, &item.remote))) {
                ++result.textUpdates;
                result.remoteChanged = true;
            }
            break;
        case Action::TakeRemote:
            emit progress(QStringLiteral("Updating the text of “%1” on this computer…").arg(name), step, total);
            if ((ok = copyCompanion(false, item.remote, item.local.name, &item.local))) {
                ++result.textUpdates;
                result.localChanged = true;
            }
            break;
        case Action::Skip:
        case Action::KeepNewer:
        case Action::TakeNewer:
            break;
        }
        if (ok)
            continue;
        const SyncClient::Failure failure = m_client.failure();
        if (failure == SyncClient::Failure::Cancelled) {
            result.aborted = true;
            break;
        }
        result.errors << QStringLiteral("%1: %2").arg(name, localError.isEmpty() ? m_client.errorString() : localError);
        if (!m_client.isConnected()) {
            result.aborted = true;
            break;
        }
    }
    if (result.aborted) {
        const int open = total - step + (m_cancel.load() ? 1 : 0);
        result.errors << (m_cancel.load() ? QStringLiteral("Cancelled – the remaining documents were not processed.")
                                          : QStringLiteral("The connection was lost – %1 remaining document(s) were not processed.").arg(qMax(open, 0)));
    } else {
        emit progress(QStringLiteral("Checking the result…"), 0, 0);
        result.snapshotSaved = finishSync(&result);
        if (!result.snapshotSaved)
            result.errors << QStringLiteral("The result could not be confirmed with the other computer: %1").arg(m_client.errorString());
    }
    emit executed(result);
}

} // namespace jv::sync
