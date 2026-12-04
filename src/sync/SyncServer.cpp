#include "SyncServer.h"

#include "SyncFiles.h"
#include "SyncProtocol.h"
#include "SyncSettings.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMutex>
#include <QSslPreSharedKeyAuthenticator>
#include <QSslServer>
#include <QSslSocket>
#include <QThread>
#include <QTimer>

namespace jv::sync {

class ServerCore : public QObject
{
    Q_OBJECT
public:
    SyncServer::Options options;

    QList<DbRef> databases()
    {
        QMutexLocker lock(&m_mutex);
        return m_databases;
    }
    void setDatabases(const QList<DbRef> &databases)
    {
        QMutexLocker lock(&m_mutex);
        m_databases = databases;
    }

    Q_INVOKABLE bool listen(QString *error);
    Q_INVOKABLE void shutdown();

signals:
    void databaseChanged(const QString &docDir, const QString &peerHost);

private:
    QMutex m_mutex;
    QList<DbRef> m_databases;
    QSslServer *m_server = nullptr;
};

namespace {

// Eine Verbindung. Lesen läuft als Zustandsautomat über readyRead, das Senden einer Datei
// portionsweise über bytesWritten – so bleibt nie eine ganze Datei im Speicher.
class Session : public QObject
{
public:
    Session(QSslSocket *socket, ServerCore *core) : QObject(core), m_socket(socket), m_core(core),
          m_sendHash(QCryptographicHash::Sha256)
    {
        socket->setParent(this);
        connect(socket, &QSslSocket::readyRead, this, [this] { onReadyRead(); });
        // Beide Signale: bytesWritten meldet nur das Verschlüsseln, der eigentliche Abfluss ins Netz
        // (und damit Platz im Puffer) zeigt sich an encryptedBytesWritten.
        connect(socket, &QSslSocket::bytesWritten, this, [this] { pumpSend(); });
        connect(socket, &QSslSocket::encryptedBytesWritten, this, [this] { pumpSend(); });
        connect(socket, &QSslSocket::disconnected, this, [this] { finish(); });
        connect(socket, &QSslSocket::errorOccurred, this, [this] {
            if (m_socket->state() != QAbstractSocket::ConnectedState)
                finish();
        });
        m_idle.setSingleShot(true);
        m_idle.setInterval(15 * 60 * 1000);
        connect(&m_idle, &QTimer::timeout, this, [this] { m_socket->abort(); finish(); });
        m_idle.start();
        if (socket->bytesAvailable() > 0)
            QTimer::singleShot(0, this, [this] { onReadyRead(); });
    }

private:
    enum class State { Message, FileBody };

    void send(const QJsonObject &message) { m_socket->write(frameMessage(message)); }
    void ok(QJsonObject message = {})
    {
        message.insert(QStringLiteral("ok"), true);
        send(message);
    }
    void fail(const QString &text, const QString &code = QString())
    {
        QJsonObject message{{QStringLiteral("ok"), false}, {QStringLiteral("error"), text}};
        if (!code.isEmpty())
            message.insert(QStringLiteral("code"), code);
        send(message);
    }
    // Protokollverstoß: nicht weiterreden.
    void drop()
    {
        m_socket->abort();
        finish();
    }

    void finish()
    {
        if (m_finished)
            return;
        m_finished = true;
        m_receiver.abort();
        m_sendFile.close();
        // Auch nach einem Abbruch mittendrin soll die Liste den neuen Stand zeigen.
        if (m_dirty)
            emit m_core->databaseChanged(m_dir, m_peerHost);
        m_dirty = false;
        deleteLater();
    }

    void onReadyRead()
    {
        if (m_busy || m_finished)
            return;
        m_busy = true;
        m_idle.start();
        while (!m_finished && !m_sendFile.isOpen()) {
            if (m_state == State::FileBody) {
                if (m_socket->bytesAvailable() <= 0)
                    break;
                const QByteArray chunk = m_socket->read(qMin<qint64>(m_bodyRemaining, 1 << 20));
                if (chunk.isEmpty())
                    break;
                m_bodyRemaining -= chunk.size();
                // Nach einem Schreibfehler den Rest des Stroms nur noch schlucken; die Antwort folgt bei put_end.
                if (m_bodyError.isEmpty() && !m_receiver.write(chunk, &m_bodyError))
                    m_receiver.abort();
                if (m_bodyRemaining == 0)
                    m_state = State::Message;
                continue;
            }
            if (m_expected == 0) {
                if (m_socket->bytesAvailable() < 4)
                    break;
                char raw[4];
                m_socket->read(raw, 4);
                m_expected = qFromBigEndian<quint32>(raw);
                if (m_expected == 0 || m_expected > kMaxMessageSize) {
                    drop();
                    break;
                }
            }
            if (m_socket->bytesAvailable() < m_expected)
                break;
            const QByteArray json = m_socket->read(m_expected);
            m_expected = 0;
            QJsonParseError parseError;
            const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
            if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
                drop();
                break;
            }
            handle(doc.object());
        }
        m_busy = false;
    }

    bool requireDb()
    {
        if (!m_dir.isEmpty() && QDir(m_dir).exists())
            return true;
        fail(QStringLiteral("No database selected."), QStringLiteral("no_database"));
        return false;
    }

    void handle(const QJsonObject &msg)
    {
        const QString op = msg.value(opKey()).toString();
        if (op == QLatin1String("hello")) {
            m_peerDevice = msg.value(QStringLiteral("device")).toString();
            m_peerHost = msg.value(QStringLiteral("host")).toString();
            const QJsonObject info{{QStringLiteral("proto"), kProtocolVersion},
                                   {QStringLiteral("app"), appVersion()},
                                   {QStringLiteral("device"), m_core->options.deviceId},
                                   {QStringLiteral("host"), m_core->options.hostName}};
            if (msg.value(QStringLiteral("proto")).toInt() != kProtocolVersion || m_peerDevice.isEmpty()) {
                QJsonObject reply = info;
                reply.insert(QStringLiteral("ok"), false);
                reply.insert(QStringLiteral("code"), QStringLiteral("version"));
                reply.insert(QStringLiteral("error"),
                             QStringLiteral("The two computers run incompatible versions of JusticeViewer."));
                send(reply);
                return;
            }
            m_hello = true;
            ok(info);
            return;
        }
        if (!m_hello) {
            drop();
            return;
        }
        if (op == QLatin1String("ping")) {
            ok();
        } else if (op == QLatin1String("list")) {
            QJsonArray array;
            const QList<DbRef> dbs = m_core->databases();
            for (const DbRef &db : dbs)
                array.append(QJsonObject{{QStringLiteral("name"), db.name}, {QStringLiteral("current"), db.current}});
            ok({{QStringLiteral("databases"), array}});
        } else if (op == QLatin1String("open")) {
            const QString name = msg.value(QStringLiteral("db")).toString();
            const QList<DbRef> dbs = m_core->databases();
            const DbRef *found = nullptr;
            for (const DbRef &db : dbs)
                if (db.name == name && QDir(db.path).exists() && (!found || db.current))
                    found = &db;
            if (!found) {
                fail(QStringLiteral("There is no database folder named '%1'.").arg(name), QStringLiteral("no_database"));
                return;
            }
            m_dir = found->path;
            m_dbName = found->name;
            ok();
        } else if (op == QLatin1String("inventory")) {
            if (!requireDb())
                return;
            Inventory inventory;
            QString error;
            const bool built = buildInventory(m_dir, &inventory, [this](int done, int total) {
                send({{QStringLiteral("progress"), true}, {QStringLiteral("done"), done}, {QStringLiteral("total"), total}});
                m_socket->flush();
            }, nullptr, &error);
            if (!built)
                fail(error);
            else
                ok({{QStringLiteral("docs"), inventoryToJson(inventory)}});
        } else if (op == QLatin1String("get")) {
            if (requireDb())
                startGet(msg.value(QStringLiteral("name")).toString());
        } else if (op == QLatin1String("put")) {
            if (requireDb())
                startPut(msg);
        } else if (op == QLatin1String("put_end")) {
            endPut(msg);
        } else if (op == QLatin1String("rename")) {
            if (!requireDb())
                return;
            QString newTxt;
            const QString error = renameDocument(m_dir, msg.value(QStringLiteral("name")).toString(),
                                                 msg.value(QStringLiteral("to")).toString(), &newTxt);
            if (error.isEmpty()) {
                m_dirty = true;
                ok({{QStringLiteral("txt"), newTxt}});
            } else {
                fail(error);
            }
        } else if (op == QLatin1String("trash")) {
            if (!requireDb())
                return;
            const QString error = trashDocument(m_dir, msg.value(QStringLiteral("name")).toString(),
                                                msg.value(QStringLiteral("companion_only")).toBool());
            if (error.isEmpty()) {
                m_dirty = true;
                ok();
            } else {
                fail(error);
            }
        } else if (op == QLatin1String("done")) {
            if (!requireDb())
                return;
            saveSnapshot(m_peerDevice, m_dbName, snapshotFromJson(msg.value(QStringLiteral("snapshot")).toArray()));
            if (m_dirty)
                emit m_core->databaseChanged(m_dir, m_peerHost);
            m_dirty = false;
            ok();
        } else {
            fail(QStringLiteral("Unknown request."), QStringLiteral("unknown"));
        }
    }

    void startGet(const QString &name)
    {
        const QString path = safePath(m_dir, name);
        if (path.isEmpty()) {
            fail(QStringLiteral("Invalid file name."), QStringLiteral("bad_name"));
            return;
        }
        m_sendFile.setFileName(path);
        if (!QFileInfo(path).isFile() || !m_sendFile.open(QIODevice::ReadOnly)) {
            fail(QStringLiteral("'%1' cannot be read.").arg(name), QStringLiteral("not_found"));
            return;
        }
        m_sendRemaining = m_sendFile.size();
        m_sendHash.reset();
        ok({{QStringLiteral("size"), double(m_sendRemaining)},
            {QStringLiteral("mtime"), double(QFileInfo(path).lastModified().toMSecsSinceEpoch())}});
        pumpSend();
    }

    void pumpSend()
    {
        if (!m_sendFile.isOpen() || m_finished)
            return;
        m_idle.start();
        while (m_sendRemaining > 0 && m_socket->bytesToWrite() + m_socket->encryptedBytesToWrite() < kMaxBuffered) {
            const QByteArray chunk = m_sendFile.read(qMin(kChunkSize, m_sendRemaining));
            if (chunk.isEmpty()) {
                drop();   // Datei wurde unter uns kürzer: die zugesagte Länge ist nicht mehr lieferbar
                return;
            }
            m_sendHash.addData(chunk);
            m_sendRemaining -= chunk.size();
            m_socket->write(chunk);
        }
        if (m_sendRemaining == 0) {
            m_sendFile.close();
            send({{QStringLiteral("sha256"), QString::fromLatin1(m_sendHash.result().toHex())}});
            // Inzwischen eingetroffene Aufträge abarbeiten.
            QTimer::singleShot(0, this, [this] { onReadyRead(); });
        }
    }

    void startPut(const QJsonObject &msg)
    {
        const QString name = msg.value(QStringLiteral("name")).toString();
        const qint64 size = qint64(msg.value(QStringLiteral("size")).toDouble(-1));
        const QString path = safePath(m_dir, name);
        if (path.isEmpty() || size < 0) {
            fail(QStringLiteral("Invalid file name."), QStringLiteral("bad_name"));
            return;
        }
        m_putReplace = msg.value(QStringLiteral("replace")).toBool();
        if (!m_putReplace && QFileInfo::exists(path)) {
            fail(QStringLiteral("'%1' already exists.").arg(name), QStringLiteral("exists"));
            return;
        }
        QString error;
        if (!m_receiver.begin(m_dir, name, &error)) {
            fail(error);
            return;
        }
        m_putMtime = qint64(msg.value(QStringLiteral("mtime")).toDouble());
        m_bodyRemaining = size;
        m_bodyError.clear();
        m_putOpen = true;
        if (size > 0)
            m_state = State::FileBody;
        ok();
    }

    void endPut(const QJsonObject &msg)
    {
        if (!m_putOpen) {
            drop();
            return;
        }
        m_putOpen = false;
        QString error = m_bodyError;
        if (error.isEmpty() && m_receiver.commit(m_putMtime, msg.value(QStringLiteral("sha256")).toString(), m_putReplace, &error)) {
            m_dirty = true;
            ok();
            return;
        }
        m_receiver.abort();
        fail(error.isEmpty() ? QStringLiteral("The file could not be stored.") : error);
    }

    QSslSocket *m_socket;
    ServerCore *m_core;
    QTimer m_idle;
    State m_state = State::Message;
    quint32 m_expected = 0;
    bool m_busy = false, m_finished = false, m_hello = false, m_dirty = false;
    QString m_peerDevice, m_peerHost, m_dir, m_dbName;
    // Empfang (put)
    FileReceiver m_receiver;
    qint64 m_bodyRemaining = 0, m_putMtime = 0;
    bool m_putReplace = false, m_putOpen = false;
    QString m_bodyError;
    // Versand (get)
    QFile m_sendFile;
    qint64 m_sendRemaining = 0;
    QCryptographicHash m_sendHash;
};

} // namespace

bool ServerCore::listen(QString *error)
{
    shutdown();
    m_server = new QSslServer(this);
    m_server->setSslConfiguration(tlsConfiguration());
    m_server->setHandshakeTimeout(8000);
    connect(m_server, &QSslServer::preSharedKeyAuthenticationRequired, this,
            [this](QSslSocket *, QSslPreSharedKeyAuthenticator *authenticator) {
                authenticator->setPreSharedKey(options.key);
            });
    connect(m_server, &QSslServer::pendingConnectionAvailable, this, [this] {
        while (auto *socket = qobject_cast<QSslSocket *>(m_server->nextPendingConnection()))
            new Session(socket, this);
    });
    const QHostAddress address = options.localOnly ? QHostAddress(QHostAddress::LocalHost) : QHostAddress(QHostAddress::Any);
    if (!m_server->listen(address, options.port)) {
        if (error)
            *error = m_server->errorString();
        delete m_server;
        m_server = nullptr;
        return false;
    }
    return true;
}

void ServerCore::shutdown()
{
    if (!m_server)
        return;
    m_server->close();
    const QList<QSslSocket *> sockets = findChildren<QSslSocket *>();
    for (QSslSocket *socket : sockets)
        socket->abort();
    delete m_server;
    m_server = nullptr;
}

SyncServer::SyncServer(QObject *parent) : QObject(parent) {}

SyncServer::~SyncServer() { stop(); }

bool SyncServer::start(const Options &options, QString *error)
{
    stop();
    if (!ensureTlsBackend(error))
        return false;
    if (options.key.isEmpty()) {
        if (error)
            *error = QStringLiteral("No sync password has been set.");
        return false;
    }
    m_thread = new QThread(this);
    m_thread->setObjectName(QStringLiteral("jv-sync-server"));
    m_core = new ServerCore;
    m_core->options = options;
    m_core->setDatabases(m_databases);
    m_core->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_core, &QObject::deleteLater);
    connect(m_core, &ServerCore::databaseChanged, this, &SyncServer::databaseChanged);
    m_thread->start();
    bool listening = false;
    QString listenError;
    QMetaObject::invokeMethod(m_core, [&] { listening = m_core->listen(&listenError); }, Qt::BlockingQueuedConnection);
    if (!listening) {
        if (error)
            *error = listenError;
        stop();
        return false;
    }
    m_listening = true;
    return true;
}

void SyncServer::stop()
{
    m_listening = false;
    if (!m_thread)
        return;
    QMetaObject::invokeMethod(m_core, [core = m_core] { core->shutdown(); }, Qt::BlockingQueuedConnection);
    m_thread->quit();
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
    m_core = nullptr;
}

void SyncServer::setDatabases(const QList<DbRef> &databases)
{
    m_databases = databases;
    if (m_core)
        m_core->setDatabases(databases);
}

} // namespace jv::sync

#include "SyncServer.moc"
