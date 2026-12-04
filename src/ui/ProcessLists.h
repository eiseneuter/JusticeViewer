// Dateilisten der unteren Reiter (Drucker, Sammler, PDF-Werkzeuge) mit
// Drag & Drop, Entfernen-Knopf je Zeile und Platzhaltertext.
#pragma once

#include <QHash>
#include <QListWidget>
#include <QStringList>

#include <functional>

class QDropEvent;
class QMimeData;
class QTimer;

namespace jv {

// Datenrollen der Einträge; der Anzeigename steht in Qt::DisplayRole.
enum ProcessListRole {
    ProcessPathRole = Qt::UserRole,
    ProcessStatusRole = Qt::UserRole + 1,
};

class BaseProcessList : public QListWidget
{
    Q_OBJECT
public:
    using PathFilter = std::function<bool(const QString &)>;

    enum RowPart { NoParts = 0x0, IndexPart = 0x1, StatusPart = 0x2 };
    Q_DECLARE_FLAGS(RowParts, RowPart)

    explicit BaseProcessList(RowParts parts = NoParts, QWidget *parent = nullptr);

    RowParts rowParts() const { return m_parts; }
    int hoveredRemoveRow() const { return m_hoveredRemoveRow; }

    void setPathFilter(PathFilter filter);
    void setPlaceholderText(const QString &text);
    QString placeholderText() const { return m_placeholderText; }

    QStringList paths() const;
    bool containsPath(const QString &path) const;

    // Fügt neue, zulässige Pfade ein (insertRow < 0: ans Ende) und liefert die
    // tatsächlich aufgenommenen zurück.
    virtual QStringList addFileItems(const QStringList &paths, int insertRow = -1);
    void addFileItem(const QString &path);
    virtual void removeItem(QListWidgetItem *item);
    void removePaths(const QStringList &paths);

signals:
    void selectionColorsDirty();

protected:
    virtual bool acceptsPath(const QString &path) const;
    virtual void contentsChanged();
    virtual void deletePressed();
    virtual void handleDroppedFiles(const QStringList &files, int dropRow);

    const PathFilter &pathFilter() const { return m_pathFilter; }
    QListWidgetItem *itemForPath(const QString &path) const { return m_itemsByPath.value(path); }
    QListWidgetItem *makeItem(const QString &path) const;
    int dropRowAt(const QPoint &pos) const;
    void setDropHoverActive(bool active);
    bool acceptUrlDrag(QDropEvent *event, Qt::DropAction action = Qt::CopyAction);
    void notifySelectionColorsLater(int delayMs = 0);
    static QStringList localFiles(const QMimeData *mime);

    void selectionChanged(const QItemSelection &selected, const QItemSelection &deselected) override;
    bool viewportEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    int removeRowAt(const QPoint &pos) const;
    void setHoveredRemoveRow(int row);
    void scheduleRemoval(int row);

    RowParts m_parts;
    PathFilter m_pathFilter;
    QString m_placeholderText;
    QHash<QString, QListWidgetItem *> m_itemsByPath;
    int m_hoveredRemoveRow = -1;
    bool m_dropHoverActive = false;
    // Kontext der Modellverbindungen; als letztes Mitglied stirbt er zuerst, sodass das
    // Modell beim Abbau der Liste keine halb zerstörten Mitglieder mehr erreicht.
    QObject m_modelContext;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(BaseProcessList::RowParts)

// Gemeinsame Basis der nummerierten Listen: Umsortieren per Ziehen, sanftes
// Rollen am Rand und Herausziehen der Dateien als URLs.
class ReorderableProcessList : public BaseProcessList
{
    Q_OBJECT
public:
    explicit ReorderableProcessList(RowParts parts, QWidget *parent = nullptr);

    void refreshIndices();

protected:
    bool acceptsPath(const QString &path) const override;
    void contentsChanged() override;

    void startDrag(Qt::DropActions supportedActions) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void doEdgeScroll();
    void stopEdgeScroll();
    void moveSelectedRowsTo(int dropRow);

    QTimer *m_scrollTimer;
    int m_scrollDir = 0;
};

class PrinterQueueList : public ReorderableProcessList
{
    Q_OBJECT
public:
    explicit PrinterQueueList(QWidget *parent = nullptr);

    // Übliche Werte: "Queued", "Printing", "Done".
    void setItemStatus(const QString &path, const QString &status);
    void resetAllStatuses();
};

class CollectorList : public BaseProcessList
{
    Q_OBJECT
public:
    explicit CollectorList(QWidget *parent = nullptr);
};

// Nimmt nur Pfade auf, die der Pfadfilter zulässt; ohne Filter also keine.
class PdfConverterList : public CollectorList
{
    Q_OBJECT
public:
    explicit PdfConverterList(QWidget *parent = nullptr);

protected:
    bool acceptsPath(const QString &path) const override;
};

// Nimmt PDFs immer auf, andere Dateien nur, wenn der Pfadfilter zustimmt.
class PdfMergerList : public ReorderableProcessList
{
    Q_OBJECT
public:
    explicit PdfMergerList(QWidget *parent = nullptr);

protected:
    bool acceptsPath(const QString &path) const override;
};

// Hält höchstens eine Datei; jede neue ersetzt die vorige.
class PdfSplitterList : public BaseProcessList
{
    Q_OBJECT
public:
    explicit PdfSplitterList(QWidget *parent = nullptr);

    QStringList addFileItems(const QStringList &paths, int insertRow = -1) override;
    void removeItem(QListWidgetItem *item) override;

signals:
    void itemAdded(const QString &path);

protected:
    void deletePressed() override;
    void handleDroppedFiles(const QStringList &files, int dropRow) override;
};

} // namespace jv
