// Abgleich der Dokumentendatenbank zwischen zwei Rechnern im Heimnetz – die einzige Klasse, die das
// Hauptfenster dafür kennen muss.
//
//   m_sync = new jv::SyncManager(this, [this] { return m_docDir; }, this);
//   connect(m_sync, &jv::SyncManager::localDatabaseChanged, this, …Liste neu laden, wenn docDir die aktuelle ist…);
//   connect(m_sync, &jv::SyncManager::statusMessage, this, …anzeigen…);
//   m_sync->start();
//   …Knopf "Sync" -> m_sync->openSyncDialog();
#pragma once

#include <QObject>
#include <QString>

#include <functional>

class QTimer;
class QWidget;

namespace jv {

namespace sync {
class Discovery;
class SyncServer;
} // namespace sync

class SyncManager : public QObject
{
    Q_OBJECT
public:
    SyncManager(QWidget *dialogParent, std::function<QString()> currentDocDir, QObject *parent = nullptr);
    ~SyncManager() override;

    // Beginnt zu lauschen, sofern der Abgleich eingerichtet ist (sonst geschieht nichts).
    void start();
    // Einrichtung (falls nötig), danach der Abgleich-Dialog.
    void openSyncDialog();

signals:
    // Ein Abgleich hat Dateien in diesem Datenbankordner geändert – als aktive Seite (eigener Dialog)
    // oder als passive (die Gegenstelle hat abgeglichen).
    void localDatabaseChanged(const QString &docDir);
    void statusMessage(const QString &text);

private:
    void restart(bool announceProblems);
    void refreshDatabases();

    QWidget *m_dialogParent;
    std::function<QString()> m_currentDocDir;
    sync::SyncServer *m_server;
    sync::Discovery *m_discovery = nullptr;
    QTimer *m_refreshTimer;
    bool m_dialogOpen = false;
};

} // namespace jv
