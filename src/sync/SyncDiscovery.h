// Finden der Gegenstelle im Heimnetz per UDP-Rundruf. Fragen und Antworten laufen über denselben,
// fest gebundenen Port – so reicht eine einzige Firewall-Regel, und die Antwort kommt auch dann an,
// wenn die Firewall Antworten auf Rundrufe nicht als "zugehörig" erkennt.
#pragma once

#include <QHostAddress>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QUdpSocket;

namespace jv::sync {

struct PeerInfo {
    QString deviceId, host, address, app;
    int proto = 0;
    quint16 port = 0;
    QString currentDb;
    QStringList databases;   // Ordnernamen (aktuelle und bekannte, soweit vorhanden)
};

class Discovery : public QObject
{
    Q_OBJECT
public:
    Discovery(const QString &deviceId, const QString &hostName, quint16 tcpPort, QObject *parent = nullptr);

    // Liefert die Ordnernamen dieses Rechners für die Antwort.
    void setDatabasesProvider(std::function<void(QString *current, QStringList *all)> provider);
    bool start(quint16 udpPort, bool localOnly, QString *error = nullptr);
    void stop();
    bool isActive() const;
    // Rundruf (dreimal kurz hintereinander). targetPort 0 = der eigene Port.
    void search(quint16 targetPort = 0);

signals:
    void peerFound(const jv::sync::PeerInfo &peer);

private:
    void onDatagrams();
    void sendSearch(quint16 targetPort);

    QString m_deviceId, m_hostName;
    quint16 m_tcpPort = 0, m_udpPort = 0;
    bool m_localOnly = false;
    QUdpSocket *m_socket = nullptr;
    std::function<void(QString *, QStringList *)> m_provider;
};

} // namespace jv::sync

Q_DECLARE_METATYPE(jv::sync::PeerInfo)
