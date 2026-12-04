#include "SyncClient.h"

#include "SyncProtocol.h"
#include "SyncSettings.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSslPreSharedKeyAuthenticator>
#include <QSslSocket>

namespace jv::sync {

SyncClient::SyncClient(QObject *parent) : QObject(parent) {}

SyncClient::~SyncClient() { close(); }

bool SyncClient::fail(Failure failure, const QString &text)
{
    m_failure = failure;
    m_error = text;
    m_errorCode.clear();
    return false;
}

bool SyncClient::lost(const QString &what)
{
    QString detail = m_socket ? m_socket->errorString() : QString();
    close();
    return fail(Failure::Connection, QStringLiteral("The connection to the other computer was lost (%1%2).")
                                         .arg(what, detail.isEmpty() ? QString() : QStringLiteral(": ") + detail));
}

bool SyncClient::cancelled()
{
    if (!m_cancel || !m_cancel->load())
        return false;
    close();
    fail(Failure::Cancelled, QStringLiteral("Cancelled."));
    return true;
}

void SyncClient::close()
{
    if (!m_socket)
        return;
    if (m_socket->state() == QAbstractSocket::ConnectedState) {
        m_socket->disconnectFromHost();
        if (m_socket->state() != QAbstractSocket::UnconnectedState)
            m_socket->waitForDisconnected(1000);
    }
    delete m_socket;
    m_socket = nullptr;
}

bool SyncClient::isConnected() const
{
    return m_socket && m_socket->state() == QAbstractSocket::ConnectedState && m_socket->isEncrypted();
}

bool SyncClient::connectToPeer(const QString &host, quint16 port, const QByteArray &key)
{
    close();
    m_failure = Failure::None;
    m_error.clear();
    QString tlsError;
    if (!ensureTlsBackend(&tlsError))
        return fail(Failure::Local, tlsError);
    m_key = key;
    m_socket = new QSslSocket(this);
    m_socket->setSslConfiguration(tlsConfiguration());
    connect(m_socket, &QSslSocket::preSharedKeyAuthenticationRequired, this,
            [this](QSslPreSharedKeyAuthenticator *authenticator) {
                authenticator->setIdentity(kPskIdentity);
                authenticator->setPreSharedKey(m_key);
            }, Qt::DirectConnection);
    m_socket->connectToHostEncrypted(host, port);
    // In kurzen Scheiben warten, damit ein Abbruch (Dialog geschlossen) nicht zehn Sekunden hängt.
    QElapsedTimer connectTimer;
    connectTimer.start();
    while (!m_socket->isEncrypted() && connectTimer.elapsed() < 10000) {
        if (cancelled())
            return false;
        if (m_socket->waitForEncrypted(250) || m_socket->state() == QAbstractSocket::UnconnectedState)
            break;
    }
    if (!m_socket->isEncrypted()) {
        const QAbstractSocket::SocketError error = m_socket->error();
        const QString detail = m_socket->errorString();
        close();
        switch (error) {
        case QAbstractSocket::SslHandshakeFailedError:
            return fail(Failure::WrongPassword,
                        QStringLiteral("Wrong sync password: both computers must use the same sync password."));
        case QAbstractSocket::ConnectionRefusedError:
            return fail(Failure::Refused,
                        QStringLiteral("%1 does not answer: JusticeViewer is not running there or sync is not set up yet.").arg(host));
        case QAbstractSocket::RemoteHostClosedError:
            // Die Gegenstelle bricht einen Handshake mit falschem Schlüssel je nach Verfahren auch einfach ab.
            return fail(Failure::WrongPassword,
                        QStringLiteral("The other computer rejected the connection – most likely the sync passwords differ."));
        default:
            return fail(Failure::Unreachable,
                        QStringLiteral("%1 cannot be reached (%2). Is the computer switched on, in the same network, "
                                       "and is the firewall opened for JusticeViewer sync?").arg(host, detail));
        }
    }
    QJsonObject reply;
    if (!request({{opKey(), QStringLiteral("hello")},
                  {QStringLiteral("proto"), kProtocolVersion},
                  {QStringLiteral("app"), appVersion()},
                  {QStringLiteral("device"), deviceId()},
                  {QStringLiteral("host"), localHostName()}}, &reply, 10000)) {
        if (m_failure == Failure::Remote && m_errorCode == QLatin1String("version")) {
            const QString theirs = reply.value(QStringLiteral("app")).toString();
            close();
            return fail(Failure::Version,
                        QStringLiteral("The two computers run incompatible versions of JusticeViewer (here %1, there %2). "
                                       "Please update both to the same version.").arg(appVersion(), theirs));
        }
        const Failure failure = m_failure;
        const QString text = m_error;
        close();
        return fail(failure == Failure::Remote ? Failure::Connection : failure, text);
    }
    m_peer = {reply.value(QStringLiteral("device")).toString(), reply.value(QStringLiteral("host")).toString().left(64),
              reply.value(QStringLiteral("app")).toString()};
    if (m_peer.host.isEmpty())
        m_peer.host = host;
    return true;
}

bool SyncClient::sendMessage(const QJsonObject &message)
{
    if (!isConnected())
        return fail(Failure::Connection, QStringLiteral("Not connected to the other computer."));
    m_socket->write(frameMessage(message));
    m_socket->flush();
    return true;
}

bool SyncClient::waitForBytes(qint64 count, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (m_socket->bytesAvailable() < count) {
        if (cancelled())
            return false;
        if (m_socket->state() != QAbstractSocket::ConnectedState)
            return lost(QStringLiteral("closed"));
        const int left = timeoutMs - int(timer.elapsed());
        if (left <= 0)
            return lost(QStringLiteral("no answer"));
        // In kurzen Scheiben warten, damit ein Abbruch schnell greift.
        m_socket->waitForReadyRead(qMin(left, 250));
    }
    return true;
}

bool SyncClient::readMessage(QJsonObject *message, int timeoutMs)
{
    if (!m_socket)
        return fail(Failure::Connection, QStringLiteral("Not connected to the other computer."));
    if (!waitForBytes(4, timeoutMs))
        return false;
    char raw[4];
    m_socket->read(raw, 4);
    const quint32 size = qFromBigEndian<quint32>(raw);
    if (size == 0 || size > kMaxMessageSize)
        return lost(QStringLiteral("unexpected data"));
    if (!waitForBytes(size, qMax(timeoutMs, 60000)))
        return false;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(m_socket->read(size), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return lost(QStringLiteral("unexpected data"));
    *message = doc.object();
    return true;
}

bool SyncClient::readReply(QJsonObject *reply, int timeoutMs)
{
    QJsonObject local;
    QJsonObject &target = reply ? *reply : local;
    if (!readMessage(&target, timeoutMs))
        return false;
    if (target.value(QStringLiteral("ok")).toBool())
        return true;
    m_failure = Failure::Remote;
    m_error = target.value(QStringLiteral("error")).toString(QStringLiteral("The other computer reported an error."));
    m_errorCode = target.value(QStringLiteral("code")).toString();
    return false;
}

bool SyncClient::request(const QJsonObject &message, QJsonObject *reply, int timeoutMs)
{
    return sendMessage(message) && readReply(reply, timeoutMs);
}

bool SyncClient::ping() { return request({{opKey(), QStringLiteral("ping")}}, nullptr, 10000); }

bool SyncClient::listDatabases(QStringList *names)
{
    QJsonObject reply;
    if (!request({{opKey(), QStringLiteral("list")}}, &reply))
        return false;
    names->clear();
    const QJsonArray dbs = reply.value(QStringLiteral("databases")).toArray();
    for (const QJsonValue &v : dbs)
        names->append(v.toObject().value(QStringLiteral("name")).toString());
    return true;
}

bool SyncClient::openDatabase(const QString &name)
{
    return request({{opKey(), QStringLiteral("open")}, {QStringLiteral("db"), name}});
}

bool SyncClient::requestInventory() { return sendMessage({{opKey(), QStringLiteral("inventory")}}); }

bool SyncClient::readInventory(Inventory *out, const ProgressFn &progress)
{
    for (;;) {
        QJsonObject message;
        // Großzügig: eine einzelne sehr große Datei kann die Gegenstelle lange beschäftigen.
        if (!readMessage(&message, 10 * 60 * 1000))
            return false;
        if (message.value(QStringLiteral("progress")).toBool()) {
            if (progress)
                progress(message.value(QStringLiteral("done")).toInt(), message.value(QStringLiteral("total")).toInt());
            continue;
        }
        if (!message.value(QStringLiteral("ok")).toBool()) {
            m_failure = Failure::Remote;
            m_error = message.value(QStringLiteral("error")).toString(QStringLiteral("The other computer reported an error."));
            m_errorCode = message.value(QStringLiteral("code")).toString();
            return false;
        }
        *out = inventoryFromJson(message.value(QStringLiteral("docs")).toArray());
        return true;
    }
}

bool SyncClient::getFile(const QString &remoteName, const QString &localDir, const QString &localName, bool replace)
{
    if (safePath(localDir, localName).isEmpty() || !isSafeName(remoteName))
        return fail(Failure::Local, QStringLiteral("Invalid file name '%1'.").arg(localName));
    if (!replace && QFileInfo::exists(QDir(localDir).filePath(localName)))
        return fail(Failure::Local, QStringLiteral("'%1' already exists on this computer.").arg(localName));
    QJsonObject head;
    if (!request({{opKey(), QStringLiteral("get")}, {QStringLiteral("name"), remoteName}}, &head))
        return false;
    qint64 remaining = qint64(head.value(QStringLiteral("size")).toDouble(-1));
    if (remaining < 0)
        return lost(QStringLiteral("unexpected data"));
    FileReceiver receiver;
    QString localError;
    // Auch wenn hier nichts geschrieben werden kann, muss der Strom vollständig gelesen werden,
    // damit die Verbindung für die nächsten Dateien brauchbar bleibt.
    receiver.begin(localDir, localName, &localError);
    while (remaining > 0) {
        if (!waitForBytes(1, 60000))
            return false;
        const QByteArray chunk = m_socket->read(qMin<qint64>(remaining, 1 << 20));
        remaining -= chunk.size();
        if (localError.isEmpty())
            receiver.write(chunk, &localError);
    }
    QJsonObject trailer;
    if (!readMessage(&trailer, 60000))
        return false;
    if (!localError.isEmpty())
        return fail(Failure::Local, localError);
    if (!receiver.commit(qint64(head.value(QStringLiteral("mtime")).toDouble()),
                         trailer.value(QStringLiteral("sha256")).toString(), replace, &localError))
        return fail(Failure::Local, localError);
    return true;
}

bool SyncClient::putFile(const QString &localPath, const QString &remoteName, bool replace)
{
    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly))
        return fail(Failure::Local, QStringLiteral("'%1' cannot be read.").arg(QFileInfo(localPath).fileName()));
    const qint64 size = file.size();
    if (!request({{opKey(), QStringLiteral("put")},
                  {QStringLiteral("name"), remoteName},
                  {QStringLiteral("size"), double(size)},
                  {QStringLiteral("mtime"), double(QFileInfo(localPath).lastModified().toMSecsSinceEpoch())},
                  {QStringLiteral("replace"), replace}}))
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 remaining = size;
    while (remaining > 0) {
        if (cancelled())
            return false;
        const QByteArray chunk = file.read(qMin(kChunkSize, remaining));
        if (chunk.isEmpty())
            return lost(QStringLiteral("file changed while sending"));   // zugesagte Länge nicht mehr lieferbar
        hash.addData(chunk);
        remaining -= chunk.size();
        m_socket->write(chunk);
        QElapsedTimer stall;
        stall.start();
        while (m_socket->bytesToWrite() + m_socket->encryptedBytesToWrite() > kMaxBuffered) {
            if (m_socket->state() != QAbstractSocket::ConnectedState || stall.elapsed() > 60000)
                return lost(QStringLiteral("sending stalled"));
            if (cancelled())
                return false;
            m_socket->waitForBytesWritten(250);
        }
    }
    if (!sendMessage({{opKey(), QStringLiteral("put_end")},
                      {QStringLiteral("sha256"), QString::fromLatin1(hash.result().toHex())}}))
        return false;
    return readReply(nullptr, 120000);
}

bool SyncClient::renameDocument(const QString &name, const QString &to, QString *newTxtName)
{
    QJsonObject reply;
    if (!request({{opKey(), QStringLiteral("rename")}, {QStringLiteral("name"), name}, {QStringLiteral("to"), to}}, &reply))
        return false;
    if (newTxtName) {
        const QString txt = reply.value(QStringLiteral("txt")).toString();
        *newTxtName = isSafeName(txt) ? txt : QString();
    }
    return true;
}

bool SyncClient::trashDocument(const QString &name, bool companionOnly)
{
    return request({{opKey(), QStringLiteral("trash")},
                    {QStringLiteral("name"), name},
                    {QStringLiteral("companion_only"), companionOnly}});
}

bool SyncClient::done(const QList<SnapEntry> &snapshot)
{
    // Gespiegelt: aus Sicht der Gegenstelle ist "name" ihr eigener Dateiname.
    return request({{opKey(), QStringLiteral("done")}, {QStringLiteral("snapshot"), snapshotToJson(snapshot, true)}});
}

} // namespace jv::sync
