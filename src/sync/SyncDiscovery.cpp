#include "SyncDiscovery.h"

#include "SyncSettings.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QSet>
#include <QTimer>
#include <QUdpSocket>

namespace jv::sync {

namespace {
const QString kMagic = QStringLiteral("JusticeViewerSync");
}

Discovery::Discovery(const QString &deviceId, const QString &hostName, quint16 tcpPort, QObject *parent)
    : QObject(parent), m_deviceId(deviceId), m_hostName(hostName), m_tcpPort(tcpPort)
{
    qRegisterMetaType<jv::sync::PeerInfo>();
}

void Discovery::setDatabasesProvider(std::function<void(QString *, QStringList *)> provider)
{
    m_provider = std::move(provider);
}

bool Discovery::start(quint16 udpPort, bool localOnly, QString *error)
{
    stop();
    m_udpPort = udpPort;
    m_localOnly = localOnly;
    m_socket = new QUdpSocket(this);
    const QHostAddress address = localOnly ? QHostAddress(QHostAddress::LocalHost) : QHostAddress(QHostAddress::AnyIPv4);
    if (!m_socket->bind(address, udpPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        if (error)
            *error = m_socket->errorString();
        stop();
        return false;
    }
    connect(m_socket, &QUdpSocket::readyRead, this, &Discovery::onDatagrams);
    return true;
}

void Discovery::stop()
{
    delete m_socket;
    m_socket = nullptr;
}

bool Discovery::isActive() const { return m_socket != nullptr; }

void Discovery::search(quint16 targetPort)
{
    const quint16 port = targetPort ? targetPort : m_udpPort;
    sendSearch(port);
    QTimer::singleShot(250, this, [this, port] { sendSearch(port); });
    QTimer::singleShot(700, this, [this, port] { sendSearch(port); });
}

void Discovery::sendSearch(quint16 targetPort)
{
    if (!m_socket)
        return;
    const QByteArray datagram = QJsonDocument(QJsonObject{{QStringLiteral("magic"), kMagic},
                                                          {QStringLiteral("type"), QStringLiteral("discover")},
                                                          {QStringLiteral("proto"), kProtocolVersion},
                                                          {QStringLiteral("device"), m_deviceId}})
                                    .toJson(QJsonDocument::Compact);
    if (m_localOnly) {
        m_socket->writeDatagram(datagram, QHostAddress(QHostAddress::LocalHost), targetPort);
        return;
    }
    QSet<QHostAddress> targets{QHostAddress(QHostAddress::Broadcast)};
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : interfaces) {
        const auto flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack) || !(flags & QNetworkInterface::CanBroadcast))
            continue;
        const QList<QNetworkAddressEntry> entries = iface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries)
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.broadcast().isNull())
                targets.insert(entry.broadcast());
    }
    for (const QHostAddress &target : std::as_const(targets))
        m_socket->writeDatagram(datagram, target, targetPort);
}

void Discovery::onDatagrams()
{
    while (m_socket && m_socket->hasPendingDatagrams()) {
        const QNetworkDatagram datagram = m_socket->receiveDatagram(16 * 1024);
        const QJsonObject o = QJsonDocument::fromJson(datagram.data()).object();
        if (o.value(QStringLiteral("magic")).toString() != kMagic)
            continue;
        const QString device = o.value(QStringLiteral("device")).toString();
        if (device.isEmpty() || device == m_deviceId)
            continue;   // die eigene Frage kommt über den Rundruf auch bei uns an
        const QString type = o.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("discover")) {
            QString current;
            QStringList all;
            if (m_provider)
                m_provider(&current, &all);
            const QJsonObject reply{{QStringLiteral("magic"), kMagic},
                                    {QStringLiteral("type"), QStringLiteral("here")},
                                    {QStringLiteral("proto"), kProtocolVersion},
                                    {QStringLiteral("device"), m_deviceId},
                                    {QStringLiteral("host"), m_hostName},
                                    {QStringLiteral("app"), appVersion()},
                                    {QStringLiteral("port"), int(m_tcpPort)},
                                    {QStringLiteral("current"), current},
                                    {QStringLiteral("databases"), QJsonArray::fromStringList(all)}};
            m_socket->writeDatagram(QJsonDocument(reply).toJson(QJsonDocument::Compact), datagram.senderAddress(),
                                    quint16(datagram.senderPort()));
        } else if (type == QLatin1String("here")) {
            PeerInfo peer;
            peer.deviceId = device;
            peer.host = o.value(QStringLiteral("host")).toString().left(64);
            QHostAddress sender = datagram.senderAddress();
            sender.setScopeId(QString());
            bool isV4 = false;
            const quint32 v4 = sender.toIPv4Address(&isV4);
            peer.address = isV4 ? QHostAddress(v4).toString() : sender.toString();
            peer.app = o.value(QStringLiteral("app")).toString().left(32);
            peer.proto = o.value(QStringLiteral("proto")).toInt();
            peer.port = quint16(o.value(QStringLiteral("port")).toInt());
            peer.currentDb = o.value(QStringLiteral("current")).toString();
            const QJsonArray dbs = o.value(QStringLiteral("databases")).toArray();
            for (const QJsonValue &v : dbs)
                peer.databases << v.toString();
            if (peer.port != 0)
                emit peerFound(peer);
        }
    }
}

} // namespace jv::sync
