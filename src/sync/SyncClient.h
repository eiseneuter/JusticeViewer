// Die aktive Seite der Verbindung. Arbeitet blockierend und gehört deshalb in einen Arbeitsfaden
// (siehe SyncWorker); der Socket lebt in dem Faden, der connectToPeer() aufruft.
#pragma once

#include "SyncFiles.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

class QSslSocket;

namespace jv::sync {

class SyncClient : public QObject
{
    Q_OBJECT
public:
    enum class Failure {
        None,
        WrongPassword,   // TLS-Handshake abgelehnt: die Schlüssel passen nicht
        Refused,         // dort lauscht niemand
        Unreachable,     // Name unbekannt, Zeitüberschreitung, Firewall
        Version,
        Connection,      // Verbindung mittendrin verloren
        Remote,          // die Gegenstelle meldet einen Fehler (Verbindung bleibt nutzbar)
        Local,           // Fehler auf diesem Rechner (Datei nicht schreibbar …)
        Cancelled
    };
    struct Peer {
        QString deviceId, host, app;
    };

    explicit SyncClient(QObject *parent = nullptr);
    ~SyncClient() override;

    void setCancelFlag(const std::atomic_bool *cancel) { m_cancel = cancel; }
    bool connectToPeer(const QString &host, quint16 port, const QByteArray &key);
    void close();
    bool isConnected() const;

    Failure failure() const { return m_failure; }
    QString errorString() const { return m_error; }
    QString errorCode() const { return m_errorCode; }
    const Peer &peer() const { return m_peer; }

    bool listDatabases(QStringList *names);
    bool openDatabase(const QString &name);
    // Zweigeteilt, damit dieser Rechner seine Liste bilden kann, während die Gegenstelle rechnet.
    bool requestInventory();
    bool readInventory(Inventory *out, const ProgressFn &progress);
    bool getFile(const QString &remoteName, const QString &localDir, const QString &localName, bool replace);
    bool putFile(const QString &localPath, const QString &remoteName, bool replace);
    bool renameDocument(const QString &name, const QString &to, QString *newTxtName = nullptr);
    bool trashDocument(const QString &name, bool companionOnly = false);
    bool done(const QList<SnapEntry> &snapshot);
    bool ping();
    // Beliebige Anfrage (für Tests und Diagnose).
    bool rawRequest(const QJsonObject &message, QJsonObject *reply = nullptr) { return request(message, reply); }

private:
    bool sendMessage(const QJsonObject &message);
    bool readMessage(QJsonObject *message, int timeoutMs);
    bool readReply(QJsonObject *reply, int timeoutMs);     // wertet ok/error aus
    bool request(const QJsonObject &message, QJsonObject *reply = nullptr, int timeoutMs = 30000);
    bool waitForBytes(qint64 count, int timeoutMs);
    bool fail(Failure failure, const QString &text);
    bool lost(const QString &what);
    bool cancelled();

    QSslSocket *m_socket = nullptr;
    QByteArray m_key;
    Failure m_failure = Failure::None;
    QString m_error, m_errorCode;
    Peer m_peer;
    const std::atomic_bool *m_cancel = nullptr;
};

} // namespace jv::sync
