// Ablauf eines Abgleichs auf der aktiven Seite: verbinden, beide Bestandslisten bilden und
// vergleichen, die gewählten Aktionen ausführen, den neuen Stand auf beiden Seiten sichern.
// Die Methoden blockieren und laufen in einem Arbeitsfaden; Ergebnisse kommen als Signale.
#pragma once

#include "SyncClient.h"
#include "SyncCompare.h"

#include <QMetaType>
#include <QObject>
#include <QStringList>

#include <atomic>

class QTimer;

namespace jv::sync {

struct ExecResult {
    int copiedToRemote = 0, copiedToLocal = 0, trashedLocal = 0, trashedRemote = 0, renamed = 0, textUpdates = 0,
        keptBoth = 0, skipped = 0;
    QStringList errors;          // je fehlgeschlagenem Eintrag eine Zeile
    bool localChanged = false, remoteChanged = false;
    bool aborted = false;        // Verbindung verloren oder abgebrochen
    bool snapshotSaved = false;
    int remaining = 0;           // Unterschiede, die danach noch bestehen (übersprungen oder fehlgeschlagen)

    int done() const
    {
        return copiedToRemote + copiedToLocal + trashedLocal + trashedRemote + renamed + textUpdates + keptBoth;
    }
    QString summary() const;
};

class SyncWorker : public QObject
{
    Q_OBJECT
public:
    enum PrepareError { NoDatabase = 1, OtherError = 2 };

    explicit SyncWorker(QObject *parent = nullptr);

    // key leer: der gespeicherte Schlüssel.
    void connectPeer(const QString &host, quint16 port, const QByteArray &key = QByteArray());
    void prepare(const QString &localDir);
    void execute(const QList<jv::sync::Item> &items);
    void disconnectPeer();
    // Aus jedem Faden aufrufbar: bricht die laufende Arbeit ab.
    void cancel() { m_cancel.store(true); }

    SyncClient *client() { return &m_client; }
    const Comparison &comparison() const { return m_comparison; }
    QString peerHost() const { return m_client.peer().host; }

signals:
    void connected(const QString &peerHost, const QString &peerDevice);
    void connectFailed(int failure, const QString &message);   // SyncClient::Failure
    void progress(const QString &text, int done, int total);
    void compared(const jv::sync::Comparison &comparison);
    void prepareFailed(int error, const QString &message);     // PrepareError
    void executed(const jv::sync::ExecResult &result);

private:
    bool refreshInventories(const QString &hereText, const QString &thereText, QString *error);
    bool finishSync(ExecResult *result);

    SyncClient m_client;
    QTimer *m_keepAlive;
    std::atomic_bool m_cancel{false};
    QString m_dir, m_dbName;
    Inventory m_local, m_remote;
    Snapshot m_snapshot;
    Comparison m_comparison;
};

} // namespace jv::sync

Q_DECLARE_METATYPE(jv::sync::ExecResult)
