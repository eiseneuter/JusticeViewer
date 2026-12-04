// Dateiseite des Abgleichs: Bestandsliste eines Datenbankordners (mit Hash-Zwischenspeicher),
// der Stand nach dem letzten Abgleich je Gegenstelle ("Snapshot") und die Dateiaktionen
// (Empfangen über eine Hilfsdatei, Umbenennen, Papierkorb). Alles arbeitet nur mit schlichten
// Dateinamen innerhalb des Ordners.
#pragma once

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

namespace jv::sync {

// Ein Dokument: Hauptdatei plus (falls vorhanden) Begleit-TXT.
struct DocEntry {
    QString name;
    qint64 size = 0;
    qint64 mtime = 0;          // ms seit 1970
    QString hash;              // SHA-256 (hex) der Hauptdatei
    QString txtName;           // leer: keine Begleit-TXT
    QString txtHash;
    qint64 txtMtime = 0;
    QString tags;              // Kopfzeile der Begleit-TXT ("#3; Court; Lawyers"), sonst leer

    bool hasTxt() const { return !txtName.isEmpty(); }
    QJsonObject toJson() const;
    static DocEntry fromJson(const QJsonObject &o);
};
using Inventory = QList<DocEntry>;
QJsonArray inventoryToJson(const Inventory &inventory);
Inventory inventoryFromJson(const QJsonArray &array);

// Schlichter Dateiname ohne Pfadanteile; Namen der eigenen Hilfsdateien sind ebenfalls tabu.
bool isSafeName(const QString &name);
// dir/name, leer bei unzulässigem Namen.
QString safePath(const QString &dir, const QString &name);
inline const QString kTempPrefix = QStringLiteral(".jvsync-");

using ProgressFn = std::function<void(int done, int total)>;
// Liest den Ordner ein und bildet die Hashes (unveränderte Dateien kommen aus dem Zwischenspeicher).
// false bei Abbruch oder Fehler.
bool buildInventory(const QString &dir, Inventory *out, const ProgressFn &progress = {},
                    const std::atomic_bool *cancel = nullptr, QString *error = nullptr);

// Stand nach dem letzten erfolgreichen Abgleich: Dokumente, die es auf beiden Seiten gab.
struct SnapEntry {
    QString hash;
    QString name;       // Name auf diesem Rechner
    QString peerName;   // Name auf dem anderen Rechner
};
struct Snapshot {
    bool valid = false;
    QList<SnapEntry> entries;
};
Snapshot loadSnapshot(const QString &peerId, const QString &dbName);
bool saveSnapshot(const QString &peerId, const QString &dbName, const QList<SnapEntry> &entries);
// Gemeinsamer Bestand beider Listen; aus dem alten Snapshot bleiben Einträge stehen, deren Dokument
// noch auf genau einer Seite liegt (eine noch nicht nachgezogene Löschung).
QList<SnapEntry> makeSnapshot(const Inventory &local, const Inventory &remote, const Snapshot &previous);
QJsonArray snapshotToJson(const QList<SnapEntry> &entries, bool mirrored);
QList<SnapEntry> snapshotFromJson(const QJsonArray &array);

// Dateiaktionen; Rückgabe: Fehlermeldung, leer bei Erfolg.
// newTxtName (optional): neuer Name der mit umbenannten Begleit-TXT, leer ohne Begleit-TXT.
QString renameDocument(const QString &dir, const QString &oldName, const QString &newName,
                       QString *newTxtName = nullptr);
QString trashDocument(const QString &dir, const QString &name, bool companionOnly = false);
QString trashFile(const QString &path);
// Verwaiste Hilfsdateien abgebrochener Übertragungen entfernen (älter als ein Tag).
void removeStaleTempFiles(const QString &dir);

// Schreibt eine eingehende Datei erst unter einem Hilfsnamen in denselben Ordner und benennt sie
// zum Schluss um. Ohne commit() bleibt nichts zurück.
class FileReceiver
{
public:
    FileReceiver() : m_hash(QCryptographicHash::Sha256) {}
    ~FileReceiver() { abort(); }
    FileReceiver(const FileReceiver &) = delete;
    FileReceiver &operator=(const FileReceiver &) = delete;

    bool begin(const QString &dir, const QString &finalName, QString *error);
    bool write(const QByteArray &chunk, QString *error);
    // replace: eine vorhandene Zieldatei wandert vorher in den Papierkorb.
    bool commit(qint64 mtimeMs, const QString &expectedHash, bool replace, QString *error);
    void abort();
    bool isActive() const { return m_file.isOpen(); }

private:
    QFile m_file;
    QString m_finalPath;
    QCryptographicHash m_hash;
};

} // namespace jv::sync

Q_DECLARE_METATYPE(jv::sync::DocEntry)
