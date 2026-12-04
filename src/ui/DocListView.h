// Ansicht der Dokumentenliste: eigene Kopfzeile mit Sortierdreieck, selbst gezeichnete
// Zellen, Tastatur (Tippsuche, Seitenweise), Herausziehen von Dateien.
#pragma once

#include <QList>
#include <QStringList>
#include <QTableView>

namespace jv {

class DocListModel;
class DocListHeader;      // in DocListView.cpp
class DocListDelegate;    // in DocListView.cpp

class DocListView : public QTableView
{
    Q_OBJECT
public:
    explicit DocListView(DocListModel *model, QWidget *parent = nullptr);

    DocListModel *docModel() const { return m_model; }

    QStringList selectedPaths() const;            // in Zeilenreihenfolge
    QString topSelectedPath() const;
    QString currentPath() const;
    // Programmgesteuerte Auswahl: löst userCurrentChanged NICHT aus.
    // Nicht (mehr) sichtbare Pfade werden übergangen; Rückgabe false, wenn nichts ausgewählt werden konnte.
    bool selectPaths(const QStringList &paths, const QString &currentPath = QString(),
                     bool scrollTo = true, bool center = true);
    bool selectSingle(const QString &path, bool center = true) { return selectPaths({path}, path, true, center); }
    void clearSelectionQuietly();
    // Nachbar, der nach dem Entfernen dieser Zeilen den Fokus bekommt (erst darunter, sonst darüber).
    QString neighbourAfterRemoval(const QStringList &paths) const;

    void setColumnShown(int column, bool shown);  // setzt auch die feste Breite
    bool isColumnShown(int column) const;
    void setSortIndicator(int column, Qt::SortOrder order);   // nur Anzeige + Modell, kein Signal

signals:
    // Der Benutzer hat die aktuelle Zeile gewechselt (Maus, Tastatur, Tippsuche).
    void userCurrentChanged(const QString &path);
    void rowClicked(const QString &path);
    void rowDoubleClicked(const QString &path);
    void selectionPathsChanged();
    void enterPressed();
    void renameRequested(const QString &path);
    void deleteRequested();
    void setDateRequested(const QString &path);
    void rowContextMenuRequested(const QPoint &globalPos);    // Auswahl ist bereits angepasst
    void headerContextMenuRequested(const QPoint &globalPos);
    void sortChangedByUser(int column, Qt::SortOrder order);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void startDrag(Qt::DropActions supportedActions) override;
    void currentChanged(const QModelIndex &current, const QModelIndex &previous) override;
    void selectionChanged(const QItemSelection &selected, const QItemSelection &deselected) override;

private:
    struct Snapshot {
        QStringList selected;
        QString current;
        int scroll = 0;
    };
    bool handleTypeahead(QKeyEvent *event);
    int findTypeaheadRow(int startRow) const;
    void moveToRow(int row);         // Einzelauswahl durch den Benutzer, zentriert
    void syncColumns();
    void onAboutToRebuild();
    void onRebuilt();
    void onHeaderClicked(int section);
    QList<int> selectedRowNumbers() const;                       // aufsteigend
    // Setzt Auswahl und aktuelle Zeile still und in einem Zug (ein selectionPathsChanged).
    void applySelection(const QList<int> &rows, int currentRow);
    void updateRow(int row);
    QModelIndex setDateButtonAt(const QPoint &viewportPos) const;
    void setHoveredSetDate(const QModelIndex &index);
    void pressSetDate(const QModelIndex &index);
    void setHoverRow(int row);       // Zeile unter dem Mauszeiger (dezente Hervorhebung)
    void refreshHoverRow();

    DocListModel *m_model;
    DocListHeader *m_header = nullptr;
    DocListDelegate *m_delegate = nullptr;   // hält auch den Zustand des "Set"-Knopfs
    Snapshot m_snapshot;
    int m_quiet = 0;                 // >0: programmgesteuerte Änderung, keine Benutzersignale
    int m_batch = 0;                 // >0: selectionPathsChanged wird gesammelt
    bool m_batchDirty = false;
    QString m_typeahead;
    class QTimer *m_typeaheadTimer = nullptr;
    bool m_leftDown = false;         // linke Taste gehalten (mögliches Herausziehen)
    bool m_pressedOnRow = false;
    bool m_currentChangedWhileDown = false;
    bool m_afterDoubleClick = false;
};

} // namespace jv
