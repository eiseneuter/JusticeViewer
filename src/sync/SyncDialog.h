// Der Abgleich-Dialog: Gegenstelle finden, Bestandslisten bilden, Unterschiede zeigen und je
// Eintrag (oder gruppenweise) die Aktion wählen, ausführen, Ergebnis zeigen.
#pragma once

#include "SyncCompare.h"
#include "SyncDiscovery.h"
#include "SyncWorker.h"

#include <QDialog>
#include <QHash>
#include <QList>

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QThread;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace jv::sync {

class SyncDialog : public QDialog
{
    Q_OBJECT
public:
    // discovery darf nullptr sein (dann nur Handeingabe).
    SyncDialog(QWidget *parent, const QString &docDir, Discovery *discovery);
    ~SyncDialog() override;

    bool localChanged() const { return m_localChanged; }
    QString resultSummary() const { return m_resultSummary; }

    // Für Bildschirmfotos und Tests: Seiten direkt füllen, ohne Netz.
    void showComparison(const Comparison &comparison, const QString &remoteHost);
    void showPeersForTest(const QList<PeerInfo> &peers, const QString &stateText = QString(), bool error = false);
    void showResultForTest(const ExecResult &result) { onExecuted(result); }
    const QList<Item> &items() const { return m_items; }

signals:
    // Passwort oder Firewall wurden geändert: der eigene Server muss neu starten.
    void settingsChanged();

protected:
    void reject() override;

private:
    enum Page { PeersPage, ProgressPage, ComparePage, ResultPage };

    QWidget *buildPeersPage();
    QWidget *buildProgressPage();
    QWidget *buildComparePage();
    QWidget *buildResultPage();

    void startSearch();
    void addPeer(const PeerInfo &peer);
    void finishSearch();
    void setPeerState(const QString &text, bool error = false, bool offerPassword = false);
    void connectToSelection();
    void connectTo(const QString &host, quint16 port, const QString &label);
    void updateConnectButton();
    void openSettings(bool passwordOnly);

    void onProgress(const QString &text, int done, int total);
    void onCompared(const Comparison &comparison);
    void onExecuted(const ExecResult &result);
    void showResult(const QString &headline, const QString &body, const QStringList &errors, bool good);

    void fillTree();
    void setItemAction(int index, Action action);
    void setGroupAction(Category category, Action action);
    void updateSummary();
    void chooseAction(QTreeWidgetItem *row, const QPoint &globalPos);
    void synchronize();

    QString m_docDir, m_dbName;
    Discovery *m_discovery;
    QThread *m_thread;
    SyncWorker *m_worker;

    QStackedWidget *m_stack = nullptr;
    QLabel *m_subtitle = nullptr;
    // Gegenstelle
    QListWidget *m_peerList = nullptr;
    QLabel *m_peerState = nullptr;
    QLineEdit *m_manual = nullptr;
    QPushButton *m_refresh = nullptr, *m_connect = nullptr, *m_passwordButton = nullptr;
    QTimer *m_searchTimer = nullptr;
    QList<PeerInfo> m_peers;
    QString m_lastHost;
    quint16 m_lastPort = 0;
    QString m_lastLabel;
    // Fortschritt
    QLabel *m_progressText = nullptr;
    QProgressBar *m_progressBar = nullptr;
    bool m_executing = false;
    // Vergleich
    QLabel *m_compareInfo = nullptr, *m_summary = nullptr;
    QTreeWidget *m_tree = nullptr;
    QPushButton *m_syncButton = nullptr;
    QList<Item> m_items;
    int m_identical = 0;
    QString m_remoteHost;
    QHash<int, QPushButton *> m_groupButtons;
    QHash<int, QTreeWidgetItem *> m_rows;
    // Ergebnis
    QLabel *m_resultHead = nullptr, *m_resultBody = nullptr;
    QPlainTextEdit *m_resultErrors = nullptr;
    bool m_localChanged = false;
    QString m_resultSummary;
};

} // namespace jv::sync
