// Firewall-Schritt der Einrichtung: erkennt eine aktive lokale Firewall (ufw, firewalld, Windows)
// und öffnet auf Wunsch den Sync-Port – unter Linux über pkexec (grafische Passwortabfrage),
// unter Windows über ein erhöht gestartetes netsh. Mit JV_SYNC_SKIP_FIREWALL wird nie etwas gestartet.
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;

namespace jv::sync::firewall {

enum class Kind { None, Ufw, Firewalld, Windows };

struct Status {
    Kind kind = Kind::None;
    QString name;              // "ufw", "firewalld", "Windows Firewall"
    QStringList subnets;       // private IPv4-Netze dieses Rechners, z. B. "192.168.1.0/24"
    QStringList commands;      // was ausgeführt wird (zum Anzeigen bzw. für das Terminal)
    QString tool;              // Pfad von ufw / firewall-cmd
    QString elevator;          // Pfad von pkexec, leer wenn nicht vorhanden
};

Status detect();
QStringList privateSubnets();
QStringList localAddresses();   // private IPv4-Adressen dieses Rechners, zur Anzeige

class Opener : public QObject
{
    Q_OBJECT
public:
    explicit Opener(QObject *parent = nullptr) : QObject(parent) {}
    bool isRunning() const { return m_process != nullptr; }
    // Startet die Freigabe; das Ergebnis kommt als finished().
    void open(const Status &status);

signals:
    void finished(bool ok, const QString &message);

private:
    QProcess *m_process = nullptr;
};

} // namespace jv::sync::firewall
