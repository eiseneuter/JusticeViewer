#include "SyncFirewall.h"

#include "SyncSettings.h"
#include "core/Paths.h"

#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

#ifdef Q_OS_WIN
#include <QThread>
#include <qt_windows.h>
#include <shellapi.h>
#endif

namespace jv::sync::firewall {

namespace {

bool isPrivateV4(quint32 ip)
{
    return (ip & 0xff000000u) == 0x0a000000u       // 10.0.0.0/8
           || (ip & 0xfff00000u) == 0xac100000u    // 172.16.0.0/12
           || (ip & 0xffff0000u) == 0xc0a80000u;   // 192.168.0.0/16
}

template <typename Fn> void forEachPrivateEntry(Fn fn)
{
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : interfaces) {
        const auto flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack))
            continue;
        const QList<QNetworkAddressEntry> entries = iface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries) {
            bool v4 = false;
            const quint32 ip = entry.ip().toIPv4Address(&v4);
            if (v4 && entry.ip().protocol() == QAbstractSocket::IPv4Protocol && isPrivateV4(ip))
                fn(ip, entry.prefixLength());
        }
    }
}

#ifndef Q_OS_WIN
// Systemwerkzeuge liegen oft in sbin, das im PATH eines Benutzers fehlen kann.
QString systemTool(const QString &name)
{
    const QString found = QStandardPaths::findExecutable(name);
    if (!found.isEmpty())
        return found;
    return QStandardPaths::findExecutable(name, {QStringLiteral("/usr/sbin"), QStringLiteral("/sbin"),
                                                 QStringLiteral("/usr/bin"), QStringLiteral("/usr/local/sbin")});
}

bool ufwEnabled()
{
    // Ohne Root lesbar: /etc/ufw/ufw.conf enthält ENABLED=yes, wenn ufw beim Start aktiv wird.
    QFile f(QStringLiteral("/etc/ufw/ufw.conf"));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    static const QRegularExpression enabled(QStringLiteral("^\\s*ENABLED\\s*=\\s*\"?yes\"?\\s*$"),
                                            QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    return enabled.match(QString::fromUtf8(f.readAll())).hasMatch();
}

bool firewalldActive()
{
    const QString systemctl = systemTool(QStringLiteral("systemctl"));
    if (systemctl.isEmpty())
        return QFileInfo::exists(QStringLiteral("/run/firewalld"));
    QProcess p;
    p.setProcessEnvironment(cleanExternalEnvironment());
    p.start(systemctl, {QStringLiteral("is-active"), QStringLiteral("--quiet"), QStringLiteral("firewalld")});
    if (!p.waitForFinished(3000)) {
        p.kill();
        p.waitForFinished(500);
        return false;
    }
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}
#endif

} // namespace

QStringList privateSubnets()
{
    QStringList subnets;
    forEachPrivateEntry([&subnets](quint32 ip, int prefix) {
        if (prefix < 8 || prefix > 32)
            return;
        const quint32 mask = prefix == 32 ? 0xffffffffu : ~(0xffffffffu >> prefix);
        const QString subnet = QStringLiteral("%1/%2").arg(QHostAddress(ip & mask).toString()).arg(prefix);
        if (!subnets.contains(subnet))
            subnets << subnet;
    });
    return subnets;
}

QStringList localAddresses()
{
    QStringList addresses;
    forEachPrivateEntry([&addresses](quint32 ip, int) {
        const QString address = QHostAddress(ip).toString();
        if (!addresses.contains(address))
            addresses << address;
    });
    return addresses;
}

Status detect()
{
    Status status;
    status.subnets = privateSubnets();
    const int tcp = tcpPort(), udp = discoveryPort();
#if defined(Q_OS_WIN)
    status.kind = Kind::Windows;
    status.name = QStringLiteral("Windows Firewall");
    status.commands = {
        QStringLiteral("netsh advfirewall firewall add rule name=\"JusticeViewer Sync\" dir=in action=allow "
                       "protocol=TCP localport=%1 profile=private").arg(tcp),
        QStringLiteral("netsh advfirewall firewall add rule name=\"JusticeViewer Sync (discovery)\" dir=in action=allow "
                       "protocol=UDP localport=%1 profile=private").arg(udp)};
#else
    status.elevator = systemTool(QStringLiteral("pkexec"));
    const QString ufw = systemTool(QStringLiteral("ufw"));
    const QString firewallCmd = systemTool(QStringLiteral("firewall-cmd"));
    if (!ufw.isEmpty() && ufwEnabled()) {
        status.kind = Kind::Ufw;
        status.name = QStringLiteral("ufw");
        status.tool = ufw;
        for (const QString &subnet : std::as_const(status.subnets)) {
            status.commands << QStringLiteral("ufw allow from %1 to any port %2 proto tcp").arg(subnet).arg(tcp);
            status.commands << QStringLiteral("ufw allow from %1 to any port %2 proto udp").arg(subnet).arg(udp);
        }
    } else if (!firewallCmd.isEmpty() && firewalldActive()) {
        status.kind = Kind::Firewalld;
        status.name = QStringLiteral("firewalld");
        status.tool = firewallCmd;
        status.commands = {QStringLiteral("firewall-cmd --permanent --add-port=%1/tcp --add-port=%2/udp").arg(tcp).arg(udp),
                           QStringLiteral("firewall-cmd --reload")};
    }
#endif
    return status;
}

void Opener::open(const Status &status)
{
    if (m_process)
        return;
    auto report = [this](bool ok, const QString &message) {
        // Nie aus open() heraus antworten: der Aufrufer verbindet sich oft erst danach.
        QTimer::singleShot(0, this, [this, ok, message] { emit finished(ok, message); });
    };
    if (status.kind == Kind::None) {
        report(true, QStringLiteral("No change is needed."));
        return;
    }
    if (skipFirewall()) {
        report(true, QStringLiteral("Firewall step skipped (test mode)."));
        return;
    }
    if (status.commands.isEmpty()) {
        report(false, QStringLiteral("No home network (private IPv4 address) was found on this computer. "
                                     "Connect to your network and try again."));
        return;
    }
#if defined(Q_OS_WIN)
    // Ein einziger erhöhter Aufruf (eine UAC-Abfrage) für beide Regeln. Vorher gleichnamige Regeln
    // entfernen, damit wiederholtes Einrichten keine Dubletten anlegt.
    QString script;
    for (const QString &name : {QStringLiteral("JusticeViewer Sync"), QStringLiteral("JusticeViewer Sync (discovery)")})
        script += QStringLiteral("netsh advfirewall firewall delete rule name=\"%1\" >nul 2>&1 & ").arg(name);
    script += status.commands.join(QStringLiteral(" && "));
    const std::wstring parameters = (QStringLiteral("/c ") + script).toStdWString();
    // Erhöht läuft nur die cmd.exe aus dem Systemordner, nie eine gleichnamige Datei von anderswo.
    wchar_t systemDir[MAX_PATH] = {};
    const UINT systemDirLength = GetSystemDirectoryW(systemDir, MAX_PATH);
    if (systemDirLength == 0 || systemDirLength >= MAX_PATH) {
        report(false, QStringLiteral("The firewall rule could not be added (error %1).").arg(GetLastError()));
        return;
    }
    const std::wstring shell = std::wstring(systemDir) + L"\\cmd.exe";
    SHELLEXECUTEINFOW info;
    ZeroMemory(&info, sizeof(info));
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = shell.c_str();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info) || !info.hProcess) {
        const DWORD error = GetLastError();
        report(false, error == ERROR_CANCELLED
                          ? QStringLiteral("The permission prompt was dismissed – nothing was changed.")
                          : QStringLiteral("The firewall rule could not be added (error %1).").arg(error));
        return;
    }
    // Auf das Ende warten, ohne die Oberfläche zu blockieren.
    const HANDLE process = info.hProcess;
    QThread *waiter = QThread::create([process] { WaitForSingleObject(process, 60000); });
    m_process = new QProcess(this);   // dient nur als Merker für "läuft"
    connect(waiter, &QThread::finished, this, [this, waiter, process] {
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        waiter->deleteLater();
        m_process->deleteLater();
        m_process = nullptr;
        emit finished(code == 0, code == 0 ? QStringLiteral("The Windows Firewall now allows JusticeViewer sync in private networks.")
                                           : QStringLiteral("The firewall rule could not be added (netsh exit code %1).").arg(code));
    });
    waiter->start();
#else
    if (status.elevator.isEmpty()) {
        report(false, QStringLiteral("The tool “pkexec” is not installed, so the firewall cannot be changed from here. "
                                     "Please run these commands in a terminal:\n%1")
                          .arg(QStringLiteral("sudo ") + status.commands.join(QStringLiteral("\nsudo "))));
        return;
    }
    // Ein einziger pkexec-Aufruf (eine Passwortabfrage) für alle Regeln. Die Zeile besteht nur aus
    // dem Werkzeugpfad, Zahlen und selbst berechneten Netzadressen – nichts davon stammt von außen.
    static const QRegularExpression harmless(QStringLiteral("^[A-Za-z0-9 ./=_-]+$"));
    QStringList parts;
    for (const QString &command : status.commands) {
        const QString line = status.tool + command.mid(command.indexOf(QLatin1Char(' ')));
        if (!harmless.match(line).hasMatch()) {
            report(false, QStringLiteral("Unexpected firewall command – nothing was changed."));
            return;
        }
        parts << line;
    }
    m_process = new QProcess(this);
    m_process->setProcessEnvironment(cleanExternalEnvironment());
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    const Kind kind = status.kind;
    auto done = [this, kind](bool started) {
        if (!m_process)
            return;
        const int code = started ? m_process->exitCode() : -1;
        const bool crashed = !started || m_process->exitStatus() != QProcess::NormalExit;
        const QString output = QString::fromLocal8Bit(m_process->readAll()).trimmed();
        m_process->deleteLater();
        m_process = nullptr;
        if (!crashed && code == 0) {
            emit finished(true, QStringLiteral("The firewall (%1) now allows JusticeViewer sync from your home network.")
                                    .arg(kind == Kind::Ufw ? QStringLiteral("ufw") : QStringLiteral("firewalld")));
        } else if (!crashed && (code == 126 || code == 127)) {
            emit finished(false, QStringLiteral("The password prompt was cancelled or the password was not accepted – nothing was changed."));
        } else {
            emit finished(false, QStringLiteral("The firewall could not be changed%1")
                                     .arg(output.isEmpty() ? QStringLiteral(".") : QStringLiteral(":\n") + output.left(400)));
        }
    };
    connect(m_process, &QProcess::finished, this, [done] { done(true); });
    connect(m_process, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done(false);
    });
    m_process->start(status.elevator, {QStringLiteral("/bin/sh"), QStringLiteral("-c"), parts.join(QStringLiteral(" && "))});
#endif
}

} // namespace jv::sync::firewall
