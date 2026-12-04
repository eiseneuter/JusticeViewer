#include "SyncManager.h"

#include "SyncDialog.h"
#include "SyncDiscovery.h"
#include "SyncServer.h"
#include "SyncSettings.h"
#include "SyncWizard.h"
#include "core/Paths.h"
#include "ui/Dialogs.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QTimer>

namespace jv {

using namespace sync;

namespace {

// Die aktuelle Datenbank zuerst, danach die bekannten, soweit ihr Ordner existiert.
QList<DbRef> collectDatabases(const QString &current)
{
    QList<DbRef> result;
    QSet<QString> seen;
    auto add = [&](const QString &dir, bool isCurrent) {
        if (dir.trimmed().isEmpty())
            return;
        const QString path = QDir::cleanPath(QDir(dir).absolutePath());
        const QString name = QFileInfo(path).fileName();
        if (name.isEmpty() || seen.contains(path) || !QDir(path).exists())
            return;
        seen.insert(path);
        result.append({name, path, isCurrent});
    };
    add(current, true);
    const QJsonArray known = loadConfig().value(QStringLiteral("known_doc_dirs")).toArray();
    for (const QJsonValue &v : known)
        add(v.toString(), false);
    return result;
}

} // namespace

SyncManager::SyncManager(QWidget *dialogParent, std::function<QString()> currentDocDir, QObject *parent)
    : QObject(parent), m_dialogParent(dialogParent), m_currentDocDir(std::move(currentDocDir)),
      m_server(new SyncServer(this)), m_refreshTimer(new QTimer(this))
{
    connect(m_server, &SyncServer::databaseChanged, this, [this](const QString &docDir, const QString &peerHost) {
        emit localDatabaseChanged(docDir);
        emit statusMessage(QStringLiteral("%1 synchronized “%2” with this computer.")
                               .arg(peerHost.isEmpty() ? QStringLiteral("Another computer") : peerHost,
                                    QFileInfo(docDir).fileName()));
    });
    // Der Server arbeitet in einem eigenen Faden und bekommt die Ordnerliste deshalb zugeschoben.
    m_refreshTimer->setInterval(2000);
    connect(m_refreshTimer, &QTimer::timeout, this, [this] { refreshDatabases(); });
}

SyncManager::~SyncManager() = default;

void SyncManager::start()
{
    if (isConfigured())
        restart(true);
}

void SyncManager::refreshDatabases()
{
    m_server->setDatabases(collectDatabases(m_currentDocDir ? m_currentDocDir() : QString()));
}

void SyncManager::restart(bool announceProblems)
{
    m_refreshTimer->stop();
    m_server->stop();
    delete m_discovery;
    m_discovery = nullptr;
    if (!isConfigured())
        return;
    QString error;
    if (!ensureTlsBackend(&error)) {
        if (announceProblems)
            emit statusMessage(QStringLiteral("Sync is not available: %1").arg(error));
        return;
    }
    SyncServer::Options options;
    options.key = syncKey();
    options.deviceId = deviceId();
    options.hostName = localHostName();
    options.port = tcpPort();
    options.localOnly = bindLocalOnly();
    refreshDatabases();
    if (!m_server->start(options, &error) && announceProblems)
        emit statusMessage(QStringLiteral("Sync cannot listen for the other computer (port %1): %2").arg(options.port).arg(error));

    m_discovery = new Discovery(options.deviceId, options.hostName, options.port, this);
    m_discovery->setDatabasesProvider([this](QString *current, QStringList *all) {
        const QList<DbRef> dbs = collectDatabases(m_currentDocDir ? m_currentDocDir() : QString());
        m_server->setDatabases(dbs);   // wer uns sucht, verbindet sich gleich danach
        for (const DbRef &db : dbs) {
            if (db.current)
                *current = db.name;
            if (!all->contains(db.name))
                all->append(db.name);
        }
    });
    m_discovery->start(discoveryPort(), bindLocalOnly());
    m_refreshTimer->start();
}

void SyncManager::openSyncDialog()
{
    if (m_dialogOpen)
        return;
    m_dialogOpen = true;
    struct Reset {
        bool &flag;
        ~Reset() { flag = false; }
    } reset{m_dialogOpen};

    QString error;
    if (!ensureTlsBackend(&error)) {
        dialogs::warning(m_dialogParent, QStringLiteral("Sync"), error);
        return;
    }
    if (!isConfigured()) {
        SyncWizard wizard(m_dialogParent, SyncWizard::Mode::FirstRun);
        const bool accepted = wizard.exec() == QDialog::Accepted;
        if (isConfigured())
            restart(true);
        if (!accepted || !isConfigured())
            return;
    } else if (!m_server->isListening()) {
        restart(false);
    }
    const QString docDir = m_currentDocDir ? m_currentDocDir() : QString();
    if (docDir.isEmpty() || !QDir(docDir).exists()) {
        dialogs::warning(m_dialogParent, QStringLiteral("Sync"), QStringLiteral("There is no open database to synchronize."));
        return;
    }
    refreshDatabases();
    SyncDialog dialog(m_dialogParent, docDir, m_discovery);
    // Der Dialog hält einen Zeiger auf die Suche: erst nach seinem Ende neu aufbauen.
    bool settingsChanged = false;
    connect(&dialog, &SyncDialog::settingsChanged, this, [this, &settingsChanged] {
        settingsChanged = true;
        // Der neue Schlüssel muss sofort gelten, sonst lehnt dieser Rechner die Gegenstelle weiter ab.
        SyncServer::Options options;
        options.key = syncKey();
        options.deviceId = deviceId();
        options.hostName = localHostName();
        options.port = tcpPort();
        options.localOnly = bindLocalOnly();
        m_server->stop();
        m_server->start(options);
    });
    dialog.exec();
    if (dialog.localChanged())
        emit localDatabaseChanged(docDir);
    if (!dialog.resultSummary().isEmpty())
        emit statusMessage(dialog.resultSummary());
    if (settingsChanged && !m_discovery)
        restart(false);
}

} // namespace jv
