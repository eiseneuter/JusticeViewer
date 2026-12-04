#include "SyncSettings.h"

#include "core/Paths.h"

#include <QFile>
#include <QHostInfo>
#include <QJsonDocument>
#include <QMutex>
#include <QPasswordDigestor>
#include <QSaveFile>
#include <QSslCipher>
#include <QSslSocket>
#include <QUuid>

#ifndef JV_VERSION
#define JV_VERSION "dev"
#endif

namespace jv::sync {

namespace {

quint16 portFromEnv(const char *name, quint16 fallback)
{
    bool ok = false;
    const int value = qEnvironmentVariableIntValue(name, &ok);
    return ok && value > 0 && value < 65536 ? quint16(value) : fallback;
}

QMutex &settingsMutex()
{
    static QMutex mutex;
    return mutex;
}

// Lesen-Ändern-Schreiben unter einer Sperre, damit sich Hauptfaden und Arbeitsfäden nicht überschreiben.
template <typename Fn> void updateSettings(Fn change)
{
    QMutexLocker lock(&settingsMutex());
    QFile f(settingsFile());
    QJsonObject settings;
    if (f.open(QIODevice::ReadOnly))
        settings = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    change(settings);
    QSaveFile out(settingsFile());
    if (!out.open(QIODevice::WriteOnly))
        return;
    out.write(QJsonDocument(settings).toJson(QJsonDocument::Indented));
    out.commit();
    // Der Schlüssel geht nur den Besitzer etwas an.
    QFile::setPermissions(settingsFile(), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

} // namespace

quint16 tcpPort() { return portFromEnv("JV_SYNC_PORT", kDefaultPort); }
quint16 discoveryPort() { return portFromEnv("JV_SYNC_DISCOVERY_PORT", kDefaultPort); }
bool bindLocalOnly() { return qEnvironmentVariableIsSet("JV_SYNC_BIND_LOCAL"); }
bool skipFirewall() { return qEnvironmentVariableIsSet("JV_SYNC_SKIP_FIREWALL"); }

QString appVersion() { return QStringLiteral(JV_VERSION); }

QString localHostName()
{
    QString name = QHostInfo::localHostName();
    const qsizetype dot = name.indexOf(QLatin1Char('.'));
    if (dot > 0)
        name.truncate(dot);
    return name.isEmpty() ? QStringLiteral("computer") : name;
}

QString settingsFile() { return configDir() + QStringLiteral("/sync.json"); }

QJsonObject loadSettings()
{
    QMutexLocker lock(&settingsMutex());
    QFile f(settingsFile());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

bool saveSettings(const QJsonObject &settings)
{
    updateSettings([&settings](QJsonObject &current) { current = settings; });
    return true;
}

QByteArray syncKey()
{
    const QByteArray key = QByteArray::fromHex(loadSettings().value(QStringLiteral("sync_key")).toString().toLatin1());
    return key.size() == 32 ? key : QByteArray();
}

bool isConfigured() { return !syncKey().isEmpty(); }

QByteArray deriveKey(const QString &password)
{
    // Festes Salz der Anwendung: beide Rechner müssen aus demselben Passwort denselben Schlüssel gewinnen.
    static const QByteArray salt = QByteArrayLiteral("JusticeViewer.sync.psk.v1/7c1e9a52d4b84f0e");
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, password.toUtf8(), salt, 600000, 32);
}

void storePassword(const QString &password)
{
    const QString hex = QString::fromLatin1(deriveKey(password).toHex());
    updateSettings([&hex](QJsonObject &s) { s.insert(QStringLiteral("sync_key"), hex); });
}

QString deviceId()
{
    QString id = loadSettings().value(QStringLiteral("device_id")).toString();
    if (id.size() >= 16)
        return id;
    updateSettings([&id](QJsonObject &s) {
        // Zwischen Lesen und Sperren kann ein anderer Faden die Kennung schon angelegt haben.
        const QString existing = s.value(QStringLiteral("device_id")).toString();
        if (existing.size() >= 16) {
            id = existing;
            return;
        }
        id = QUuid::createUuid().toString(QUuid::Id128);
        s.insert(QStringLiteral("device_id"), id);
    });
    return id;
}

bool firewallDone() { return loadSettings().value(QStringLiteral("firewall_done")).toBool(false); }

void setFirewallDone(bool done)
{
    updateSettings([done](QJsonObject &s) { s.insert(QStringLiteral("firewall_done"), done); });
}

LastPeer lastPeer()
{
    const QJsonObject o = loadSettings().value(QStringLiteral("last_peer")).toObject();
    return {o.value(QStringLiteral("device")).toString(), o.value(QStringLiteral("host")).toString(),
            o.value(QStringLiteral("address")).toString()};
}

void setLastPeer(const LastPeer &peer)
{
    updateSettings([&peer](QJsonObject &s) {
        s.insert(QStringLiteral("last_peer"), QJsonObject{{QStringLiteral("device"), peer.deviceId},
                                                          {QStringLiteral("host"), peer.host},
                                                          {QStringLiteral("address"), peer.address}});
    });
}

bool ensureTlsBackend(QString *error)
{
    static const QString wanted = QStringLiteral("openssl");
    if (QSslSocket::activeBackend() != wanted && QSslSocket::availableBackends().contains(wanted))
        QSslSocket::setActiveBackend(wanted);
    if (QSslSocket::activeBackend() == wanted && QSslSocket::supportsSsl())
        return true;
    if (error)
        *error = QStringLiteral("The encryption library (OpenSSL) is not available on this computer, "
                                "so synchronizing is not possible.");
    return false;
}

QSslConfiguration tlsConfiguration()
{
    QSslConfiguration config;
    config.setPeerVerifyMode(QSslSocket::VerifyNone);   // keine Zertifikate – beide Seiten weisen sich über den PSK aus
    config.setProtocol(QSsl::TlsV1_2);                  // Qt bietet PSK nur über die TLS-1.2-Rückrufe an
    QList<QSslCipher> strong, other;
    const QList<QSslCipher> all = QSslConfiguration::supportedCiphers();
    for (const QSslCipher &cipher : all) {
        const QString name = cipher.name();
        if (!name.contains(QLatin1String("PSK")) || name.contains(QLatin1String("NULL")) || cipher.usedBits() < 128)
            continue;
        const bool forwardSecret = name.contains(QLatin1String("DHE-PSK"));   // auch ECDHE-PSK
        const bool aead = name.contains(QLatin1String("GCM")) || name.contains(QLatin1String("CHACHA20"));
        (forwardSecret && aead ? strong : other) << cipher;
    }
    config.setCiphers(strong.isEmpty() ? other : strong);
    return config;
}

} // namespace jv::sync
