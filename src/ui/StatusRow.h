// Statuszeile unter der Liste: Undo-Knopf mit Verlaufsmenü, Auto-Scan-Schalter,
// Fortschrittsanzeige und die Zähler "Selected / Filtered / Total".
#pragma once

#include <QList>
#include <QPointer>
#include <QWidget>

class QAbstractButton;
class QLabel;
class QMenu;
class QProgressBar;
class QPushButton;
class QTimer;
class QToolButton;

namespace jv {

class UndoStack;

class StatusRow : public QWidget
{
    Q_OBJECT
public:
    StatusRow(UndoStack *stack, bool autoScanEnabled, QWidget *parent = nullptr);

    void showStatus(const QString &message, int value = 0, bool indeterminate = false, bool error = false);
    void hideStatus();
    void scheduleHide(int delayMs);          // gilt nur, wenn bis dahin keine neuere Meldung kam
    void setCounts(int selected, int filtered, int total);
    bool autoScanEnabled() const;
    QList<QWidget *> navigationWidgets() const;   // Undo-Knopf, Undo-Menüknopf

signals:
    void undoRequested();
    // Eintrag im Verlauf angeklickt: alles ab diesem Eintrag (1 = ältester) bis zum neuesten zurücknehmen.
    void undoToIndexRequested(int index1Based);
    void autoScanToggled(bool enabled);

private:
    void refreshUndoState();
    void showHistoryMenu();

    UndoStack *m_stack;
    QPushButton *m_undoMain = nullptr;
    QToolButton *m_undoMenu = nullptr;
    QAbstractButton *m_autoScan = nullptr;
    QWidget *m_progressArea = nullptr;
    QProgressBar *m_bar = nullptr;
    QLabel *m_message = nullptr;
    QLabel *m_selected = nullptr, *m_filtered = nullptr, *m_total = nullptr;
    QPointer<QMenu> m_historyMenu;
    bool m_errorShown = false;
    quint64 m_token = 0;
    bool m_autoScanOn = true;
};

} // namespace jv
