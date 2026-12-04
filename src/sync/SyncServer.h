// Die passive Seite: nimmt TLS-PSK-Verbindungen an und führt die Aufträge der Gegenstelle im
// eigenen Datenbankordner aus. Läuft in einem eigenen Faden, damit die Oberfläche frei bleibt.
#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

class QThread;

namespace jv::sync {

struct DbRef {
    QString name;      // Ordnername
    QString path;
    bool current = false;
};

class ServerCore;

class SyncServer : public QObject
{
    Q_OBJECT
public:
    struct Options {
        QByteArray key;
        QString deviceId, hostName;
        quint16 port = 0;
        bool localOnly = false;
    };

    explicit SyncServer(QObject *parent = nullptr);
    ~SyncServer() override;

    bool start(const Options &options, QString *error = nullptr);
    void stop();
    bool isListening() const { return m_listening; }
    // Die Datenbanken, die die Gegenstelle ansprechen darf (aktuelle zuerst).
    void setDatabases(const QList<DbRef> &databases);

signals:
    // Eine Gegenstelle hat Dateien in diesem Ordner geändert (nach ihrem Abschluss oder Abbruch).
    void databaseChanged(const QString &docDir, const QString &peerHost);

private:
    QThread *m_thread = nullptr;
    ServerCore *m_core = nullptr;
    bool m_listening = false;
    QList<DbRef> m_databases;
};

} // namespace jv::sync
