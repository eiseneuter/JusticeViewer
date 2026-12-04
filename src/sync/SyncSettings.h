// Einstellungen des Abgleichs zwischen zwei Rechnern: Ports, Schlüssel (aus dem Sync-Passwort
// abgeleitet), Geräte-Kennung, zuletzt benutzte Gegenstelle und die TLS-Konfiguration.
// Abgelegt in configDir()/sync.json – nicht in config.json, weil das Hauptfenster seine
// Konfiguration im Speicher hält und beim Sichern fremde Schlüssel überschreiben würde.
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QSslConfiguration>
#include <QString>

namespace jv::sync {

inline constexpr int kProtocolVersion = 1;
inline constexpr quint16 kDefaultPort = 47821;
inline constexpr int kMinPasswordLength = 8;

// Umgebungsvariablen für Tests: JV_SYNC_PORT, JV_SYNC_DISCOVERY_PORT, JV_SYNC_BIND_LOCAL,
// JV_SYNC_SKIP_FIREWALL.
quint16 tcpPort();
quint16 discoveryPort();
bool bindLocalOnly();
bool skipFirewall();

QString appVersion();
QString localHostName();

QString settingsFile();
QJsonObject loadSettings();
bool saveSettings(const QJsonObject &settings);

bool isConfigured();
QByteArray syncKey();                              // 32 Byte, leer ohne Einrichtung
QByteArray deriveKey(const QString &password);     // PBKDF2-HMAC-SHA256
void storePassword(const QString &password);       // legt nur den abgeleiteten Schlüssel ab
QString deviceId();                                // feste Zufallskennung dieses Rechners

bool firewallDone();
void setFirewallDone(bool done);

struct LastPeer {
    QString deviceId, host, address;
};
LastPeer lastPeer();
void setLastPeer(const LastPeer &peer);

// Wählt das OpenSSL-Backend (nötig für PSK). false + *error, wenn es fehlt.
bool ensureTlsBackend(QString *error = nullptr);
// TLS 1.2 nur mit PSK-Verfahren (vorzugsweise (EC)DHE-PSK mit AEAD), ohne Zertifikate.
QSslConfiguration tlsConfiguration();
inline const QByteArray kPskIdentity = QByteArrayLiteral("justiceviewer-sync");

} // namespace jv::sync
