#include "ProcessLists.h"

#include "Theme.h"

#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QScrollBar>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace jv {

namespace {

constexpr int kRowHeight = 22;
constexpr int kEdgeScrollMargin = 35;
constexpr int kEdgeScrollIntervalMs = 50;
constexpr int kEdgeScrollStep = 2;

QRect removeRect(const QRect &itemRect)
{
    const int size = 16, marginRight = 4;
    const int x = itemRect.right() - marginRight - size + 1;
    const int y = itemRect.y() + qMax(0, (itemRect.height() - size) / 2);
    return QRect(x, y, size, size);
}

QRect statusRect(const QRect &itemRect)
{
    const int width = 60, spacing = 6;
    return QRect(removeRect(itemRect).x() - spacing - width, itemRect.y(), width, itemRect.height());
}

QRect indexRect(const QRect &itemRect)
{
    return QRect(itemRect.x() + 2, itemRect.y(), 25, itemRect.height());
}

QRect textRect(const QRect &itemRect, bool hasIndex, bool hasStatus)
{
    const int left = hasIndex ? indexRect(itemRect).right() + 7 : itemRect.x() + 4;
    const int right = (hasStatus ? statusRect(itemRect).x() : removeRect(itemRect).x()) - 6;
    return QRect(left, itemRect.y(), qMax(10, right - left), itemRect.height());
}

QColor statusColor(const QString &status)
{
    if (status == QLatin1String("Queued"))
        return QColor(theme::kMuted);
    if (status == QLatin1String("Printing"))
        return theme::isLight() ? QColor(theme::kAccent).darker(112) : QColor(0x34, 0x98, 0xdb);
    if (status == QLatin1String("Done"))
        return QColor(theme::kGreen);
    return QColor(theme::kText);
}

class ProcessListItemDelegate : public QStyledItemDelegate
{
public:
    explicit ProcessListItemDelegate(BaseProcessList *list) : QStyledItemDelegate(list), m_list(list) {}

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return QSize(option.rect.width(), kRowHeight);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);

        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        const QString text = opt.text;
        opt.text.clear();
        QStyle *style = option.widget ? option.widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, painter, option.widget);

        const bool hasIndex = m_list->rowParts().testFlag(BaseProcessList::IndexPart);
        const bool hasStatus = m_list->rowParts().testFlag(BaseProcessList::StatusPart);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const QColor textColor = selected ? QColor(theme::kSelectionText) : QColor(theme::kText);

        painter->setFont(opt.font);
        painter->setPen(textColor);
        const QRect nameRect = textRect(option.rect, hasIndex, hasStatus);
        painter->drawText(nameRect, Qt::AlignVCenter | Qt::AlignLeft,
                          opt.fontMetrics.elidedText(text, Qt::ElideRight, nameRect.width()));

        // Die Nummer folgt der Zeile, muss also nach dem Umsortieren nicht nachgeführt werden.
        if (hasIndex) {
            painter->drawText(indexRect(option.rect), Qt::AlignVCenter | Qt::AlignLeft,
                              QStringLiteral("%1.").arg(index.row() + 1));
        }

        if (hasStatus) {
            const QString status = index.data(ProcessStatusRole).toString();
            painter->setPen(selected ? QColor(theme::kSelectionText) : statusColor(status));
            painter->drawText(statusRect(option.rect), Qt::AlignCenter, status);
        }

        theme::paintRemoveButton(painter, removeRect(option.rect), m_list->hoveredRemoveRow() == index.row());
        painter->restore();
    }

private:
    BaseProcessList *m_list;
};

QPixmap dragPixmap(const QWidget *widget)
{
    const QString text = QStringLiteral("place");
    const QSize size(QFontMetrics(widget->font()).horizontalAdvance(text) + 20, 30);
    const qreal dpr = widget->devicePixelRatioF();
    QPixmap pixmap(size * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(QColor(52, 152, 219, 200));
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setFont(widget->font());
    painter.setPen(Qt::white);
    painter.drawText(QRect(QPoint(0, 0), size), Qt::AlignCenter, text);
    return pixmap;
}

} // namespace

// ---------------------------------------------------------------- BaseProcessList

BaseProcessList::BaseProcessList(RowParts parts, QWidget *parent)
    : QListWidget(parent),
      m_parts(parts),
      m_placeholderText(QStringLiteral("Drag & drop documents\nfrom the file list here"))
{
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setUniformItemSizes(true);
    setLayoutMode(QListView::SinglePass);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setItemDelegate(new ProcessListItemDelegate(this));
    // Beides reicht QAbstractScrollArea an den Viewport weiter; dessen Drag-Ereignisse
    // landen von selbst in den virtuellen Handlern dieser Klasse.
    setMouseTracking(true);
    setAcceptDrops(true);
    setStyleSheet(theme::processListStyle(false));

    // Die Pfadbuchführung hängt am Modell, damit auch clear()/takeItem() von außen sie nicht umgehen.
    connect(model(), &QAbstractItemModel::rowsInserted, &m_modelContext, [this](const QModelIndex &, int first, int last) {
        for (int row = first; row <= last; ++row) {
            QListWidgetItem *entry = item(row);
            const QString path = entry ? entry->data(ProcessPathRole).toString() : QString();
            if (!path.isEmpty())
                m_itemsByPath.insert(path, entry);
        }
    });
    connect(model(), &QAbstractItemModel::rowsAboutToBeRemoved, &m_modelContext,
            [this](const QModelIndex &, int first, int last) {
                for (int row = first; row <= last; ++row) {
                    QListWidgetItem *entry = item(row);
                    if (!entry)
                        continue;
                    const auto it = m_itemsByPath.constFind(entry->data(ProcessPathRole).toString());
                    if (it != m_itemsByPath.cend() && it.value() == entry)
                        m_itemsByPath.erase(it);
                }
            });
    connect(model(), &QAbstractItemModel::modelReset, &m_modelContext, [this] {
        m_itemsByPath.clear();
        setHoveredRemoveRow(-1);
    });
}

void BaseProcessList::setPathFilter(PathFilter filter)
{
    m_pathFilter = std::move(filter);
}

void BaseProcessList::setPlaceholderText(const QString &text)
{
    if (m_placeholderText == text)
        return;
    m_placeholderText = text;
    viewport()->update();
}

QStringList BaseProcessList::paths() const
{
    QStringList result;
    result.reserve(count());
    for (int row = 0; row < count(); ++row)
        result << item(row)->data(ProcessPathRole).toString();
    return result;
}

bool BaseProcessList::containsPath(const QString &path) const
{
    return m_itemsByPath.contains(path);
}

QStringList BaseProcessList::addFileItems(const QStringList &paths, int insertRow)
{
    QStringList pending;
    QSet<QString> seen;
    for (const QString &path : paths) {
        if (path.isEmpty() || containsPath(path) || seen.contains(path) || !acceptsPath(path))
            continue;
        pending << path;
        seen.insert(path);
    }
    if (pending.isEmpty())
        return {};

    setUpdatesEnabled(false);
    int row = insertRow < 0 ? count() : qMin(insertRow, count());
    for (const QString &path : std::as_const(pending))
        insertItem(row++, makeItem(path));
    setUpdatesEnabled(true);
    contentsChanged();
    return pending;
}

void BaseProcessList::addFileItem(const QString &path)
{
    addFileItems({path});
}

void BaseProcessList::removeItem(QListWidgetItem *item)
{
    if (!item || row(item) < 0)
        return;
    delete item;
    contentsChanged();
}

void BaseProcessList::removePaths(const QStringList &paths)
{
    bool removed = false;
    for (const QString &path : paths) {
        if (QListWidgetItem *entry = path.isEmpty() ? nullptr : itemForPath(path)) {
            delete entry;
            removed = true;
        }
    }
    if (removed)
        viewport()->update();
}

bool BaseProcessList::acceptsPath(const QString &) const
{
    return true;
}

void BaseProcessList::contentsChanged()
{
    viewport()->update();
}

void BaseProcessList::deletePressed()
{
    const QList<QListWidgetItem *> selected = selectedItems();
    if (selected.isEmpty())
        return;
    qDeleteAll(selected);
    contentsChanged();
}

void BaseProcessList::handleDroppedFiles(const QStringList &files, int dropRow)
{
    addFileItems(files, dropRow);
}

QListWidgetItem *BaseProcessList::makeItem(const QString &path) const
{
    auto *entry = new QListWidgetItem(QFileInfo(path).fileName());
    entry->setData(ProcessPathRole, path);
    if (m_parts.testFlag(StatusPart))
        entry->setData(ProcessStatusRole, QStringLiteral("Queued"));
    // Ohne „Ablegen auf dem Eintrag“ zeigt Qts Einfügemarke stets ober- oder unterhalb,
    // genau wie dropRowAt() rechnet.
    entry->setFlags(entry->flags() & ~Qt::ItemIsDropEnabled);
    return entry;
}

int BaseProcessList::dropRowAt(const QPoint &pos) const
{
    const QListWidgetItem *entry = itemAt(pos);
    if (!entry)
        return count();
    return row(entry) + (pos.y() >= visualItemRect(entry).center().y() ? 1 : 0);
}

void BaseProcessList::setDropHoverActive(bool active)
{
    if (m_dropHoverActive == active)
        return;
    m_dropHoverActive = active;
    setStyleSheet(theme::processListStyle(active));
    viewport()->update();
}

bool BaseProcessList::acceptUrlDrag(QDropEvent *event, Qt::DropAction action)
{
    const bool usable = event->mimeData()->hasUrls();
    setDropHoverActive(usable);
    if (usable) {
        event->setDropAction(action);
        event->accept();
    } else {
        event->ignore();
    }
    return usable;
}

void BaseProcessList::notifySelectionColorsLater(int delayMs)
{
    QTimer::singleShot(delayMs, this, [this] { emit selectionColorsDirty(); });
}

QStringList BaseProcessList::localFiles(const QMimeData *mime)
{
    QStringList files;
    const QList<QUrl> urls = mime->urls();
    for (const QUrl &url : urls) {
        if (!url.isLocalFile())
            continue;
        const QString path = url.toLocalFile();
        if (QFileInfo(path).isFile())
            files << path;
    }
    return files;
}

void BaseProcessList::selectionChanged(const QItemSelection &selected, const QItemSelection &deselected)
{
    QListWidget::selectionChanged(selected, deselected);
    notifySelectionColorsLater();
}

bool BaseProcessList::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::Leave)
        setHoveredRemoveRow(-1);
    return QListWidget::viewportEvent(event);
}

void BaseProcessList::mousePressEvent(QMouseEvent *event)
{
    const int removeRow = removeRowAt(event->position().toPoint());
    if (removeRow >= 0) {
        scheduleRemoval(removeRow);
        event->accept();
        return;
    }
    QListWidget::mousePressEvent(event);
    notifySelectionColorsLater();
}

void BaseProcessList::mouseMoveEvent(QMouseEvent *event)
{
    setHoveredRemoveRow(removeRowAt(event->position().toPoint()));
    QListWidget::mouseMoveEvent(event);
}

void BaseProcessList::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Delete)
        deletePressed();
    else
        QListWidget::keyPressEvent(event);
}

void BaseProcessList::paintEvent(QPaintEvent *event)
{
    QListWidget::paintEvent(event);
    if (m_placeholderText.isEmpty())
        return;

    // Der Hinweis erscheint nur, solange ihn keine Zeile überdeckt.
    const QRect area = viewport()->rect();
    QFont italic = font();
    italic.setItalic(true);
    const QRect needed = QFontMetrics(italic).boundingRect(area, Qt::AlignCenter | Qt::TextWordWrap, m_placeholderText);
    for (int row = 0; row < count(); ++row) {
        const QRect rowRect = visualItemRect(item(row));
        if (rowRect.top() > needed.bottom())
            break;
        if (rowRect.intersects(needed))
            return;
    }
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::TextAntialiasing);
    theme::paintPlaceholder(&painter, area, m_placeholderText);
}

void BaseProcessList::dragEnterEvent(QDragEnterEvent *event)
{
    acceptUrlDrag(event);
}

void BaseProcessList::dragMoveEvent(QDragMoveEvent *event)
{
    acceptUrlDrag(event);
}

void BaseProcessList::dragLeaveEvent(QDragLeaveEvent *event)
{
    setDropHoverActive(false);
    QListWidget::dragLeaveEvent(event);
}

void BaseProcessList::dropEvent(QDropEvent *event)
{
    setDropHoverActive(false);
    if (!event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    handleDroppedFiles(localFiles(event->mimeData()), -1);
    event->accept();
}

int BaseProcessList::removeRowAt(const QPoint &pos) const
{
    const QListWidgetItem *entry = itemAt(pos);
    return entry && removeRect(visualItemRect(entry)).contains(pos) ? row(entry) : -1;
}

void BaseProcessList::setHoveredRemoveRow(int row)
{
    if (row >= 0)
        viewport()->setCursor(Qt::PointingHandCursor);
    else
        viewport()->unsetCursor();
    if (m_hoveredRemoveRow == row)
        return;
    m_hoveredRemoveRow = row;
    viewport()->update();
}

void BaseProcessList::scheduleRemoval(int row)
{
    const QListWidgetItem *entry = item(row);
    const QString path = entry ? entry->data(ProcessPathRole).toString() : QString();
    setHoveredRemoveRow(-1);
    // Erst nach dem Mausereignis löschen; bis dahin kann sich die Zeile verschoben haben,
    // deshalb zählt der Pfad und nicht die Zeilennummer.
    QTimer::singleShot(0, this, [this, row, path] {
        if (QListWidgetItem *target = path.isEmpty() ? item(row) : itemForPath(path))
            removeItem(target);
    });
}

// ---------------------------------------------------------------- ReorderableProcessList

ReorderableProcessList::ReorderableProcessList(RowParts parts, QWidget *parent)
    : BaseProcessList(parts, parent), m_scrollTimer(new QTimer(this))
{
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::InternalMove);
    setDropIndicatorShown(true);
    setDefaultDropAction(Qt::MoveAction);
    m_scrollTimer->setInterval(kEdgeScrollIntervalMs);
    connect(m_scrollTimer, &QTimer::timeout, this, &ReorderableProcessList::doEdgeScroll);
}

void ReorderableProcessList::refreshIndices()
{
    viewport()->update();
    notifySelectionColorsLater(10);
}

bool ReorderableProcessList::acceptsPath(const QString &path) const
{
    return QFileInfo(path).isFile() && (!pathFilter() || pathFilter()(path));
}

void ReorderableProcessList::contentsChanged()
{
    refreshIndices();
}

void ReorderableProcessList::startDrag(Qt::DropActions)
{
    QModelIndexList indexes = selectionModel()->selectedIndexes();
    if (indexes.isEmpty())
        return;
    std::sort(indexes.begin(), indexes.end());

    QMimeData *mime = model()->mimeData(indexes);
    if (!mime)
        mime = new QMimeData;
    QList<QUrl> urls;
    for (const QModelIndex &index : std::as_const(indexes))
        urls << QUrl::fromLocalFile(index.data(ProcessPathRole).toString());
    mime->setUrls(urls);

    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(dragPixmap(this));
    drag->setHotSpot(QPoint(0, 15));
    emit selectionColorsDirty();
    // Fremde Ziele (Dateimanager, Desktop) sollen kopieren; das Umsortieren erledigt dropEvent() selbst.
    const QPointer<ReorderableProcessList> guard(this);
    drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::CopyAction);
    if (guard)
        notifySelectionColorsLater();
}

void ReorderableProcessList::dragEnterEvent(QDragEnterEvent *event)
{
    const bool internal = event->source() == this;
    // Qts eigene Behandlung zeichnet bei internen Zügen die Einfügemarke.
    if (internal && event->mimeData()->hasUrls())
        QListWidget::dragEnterEvent(event);
    acceptUrlDrag(event, internal ? Qt::MoveAction : Qt::CopyAction);
}

void ReorderableProcessList::dragMoveEvent(QDragMoveEvent *event)
{
    const bool internal = event->source() == this;
    if (internal && event->mimeData()->hasUrls())
        QListWidget::dragMoveEvent(event);
    if (!acceptUrlDrag(event, internal ? Qt::MoveAction : Qt::CopyAction)) {
        stopEdgeScroll();
        return;
    }

    const qreal y = event->position().y();
    if (y < kEdgeScrollMargin)
        m_scrollDir = -1;
    else if (y > viewport()->height() - kEdgeScrollMargin)
        m_scrollDir = 1;
    else
        m_scrollDir = 0;
    if (m_scrollDir == 0)
        m_scrollTimer->stop();
    else if (!m_scrollTimer->isActive())
        m_scrollTimer->start();
}

void ReorderableProcessList::dragLeaveEvent(QDragLeaveEvent *event)
{
    stopEdgeScroll();
    BaseProcessList::dragLeaveEvent(event);
}

void ReorderableProcessList::dropEvent(QDropEvent *event)
{
    setDropHoverActive(false);
    stopEdgeScroll();
    if (!event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }

    const int dropRow = dropRowAt(event->position().toPoint());
    if (event->source() == this) {
        // Selbst verschieben statt QListView::dropEvent(): ein Weg, ein Ergebnis, keine Kopien.
        stopAutoScroll();
        setState(NoState);
        moveSelectedRowsTo(dropRow);
        event->setDropAction(Qt::MoveAction);
        refreshIndices();
    } else {
        handleDroppedFiles(localFiles(event->mimeData()), dropRow);
    }
    event->accept();
}

void ReorderableProcessList::doEdgeScroll()
{
    // Ohne gedrückte linke Taste ist der Zug vorbei, auch wenn kein Leave/Drop ankam.
    if (QApplication::mouseButtons() != Qt::LeftButton) {
        stopEdgeScroll();
        return;
    }
    if (m_scrollDir == 0)
        return;
    QScrollBar *bar = verticalScrollBar();
    bar->setValue(bar->value() + m_scrollDir * kEdgeScrollStep);
}

void ReorderableProcessList::stopEdgeScroll()
{
    m_scrollDir = 0;
    m_scrollTimer->stop();
}

void ReorderableProcessList::moveSelectedRowsTo(int dropRow)
{
    QList<int> rows;
    const QModelIndexList selected = selectionModel()->selectedIndexes();
    for (const QModelIndex &index : selected)
        rows << index.row();
    if (rows.isEmpty())
        return;
    std::sort(rows.begin(), rows.end());

    // Zielzeile nach dem Herausnehmen der Auswahl
    int target = dropRow;
    for (int row : std::as_const(rows)) {
        if (row < dropRow)
            --target;
    }
    bool alreadyThere = true;
    for (int i = 0; i < rows.size(); ++i)
        alreadyThere = alreadyThere && rows.at(i) == target + i;
    if (alreadyThere)
        return;

    QList<QListWidgetItem *> moved;
    for (auto it = rows.crbegin(); it != rows.crend(); ++it)
        moved.prepend(takeItem(*it));
    for (int i = 0; i < moved.size(); ++i)
        insertItem(target + i, moved.at(i));
    for (QListWidgetItem *entry : std::as_const(moved))
        entry->setSelected(true);
    setCurrentItem(moved.constFirst(), QItemSelectionModel::NoUpdate);
}

// ---------------------------------------------------------------- PrinterQueueList

PrinterQueueList::PrinterQueueList(QWidget *parent)
    : ReorderableProcessList(RowParts(IndexPart) | StatusPart, parent)
{
}

void PrinterQueueList::setItemStatus(const QString &path, const QString &status)
{
    if (QListWidgetItem *entry = itemForPath(path))
        entry->setData(ProcessStatusRole, status);
    refreshIndices();
}

void PrinterQueueList::resetAllStatuses()
{
    for (int row = 0; row < count(); ++row)
        item(row)->setData(ProcessStatusRole, QStringLiteral("Queued"));
    refreshIndices();
}

// ---------------------------------------------------------------- CollectorList / PdfConverterList

CollectorList::CollectorList(QWidget *parent) : BaseProcessList(NoParts, parent)
{
    setDefaultDropAction(Qt::CopyAction);
}

PdfConverterList::PdfConverterList(QWidget *parent) : CollectorList(parent) {}

bool PdfConverterList::acceptsPath(const QString &path) const
{
    return pathFilter() && pathFilter()(path);
}

// ---------------------------------------------------------------- PdfMergerList

PdfMergerList::PdfMergerList(QWidget *parent) : ReorderableProcessList(IndexPart, parent) {}

bool PdfMergerList::acceptsPath(const QString &path) const
{
    if (!QFileInfo(path).isFile())
        return false;
    return path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive) || (pathFilter() && pathFilter()(path));
}

// ---------------------------------------------------------------- PdfSplitterList

PdfSplitterList::PdfSplitterList(QWidget *parent) : BaseProcessList(NoParts, parent)
{
    setDefaultDropAction(Qt::CopyAction);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
}

QStringList PdfSplitterList::addFileItems(const QStringList &paths, int)
{
    for (const QString &path : paths) {
        if (path.isEmpty())
            continue;
        clear();
        addItem(makeItem(path));
        viewport()->update();
        emit itemAdded(path);
        return {path};
    }
    return {};
}

void PdfSplitterList::removeItem(QListWidgetItem *item)
{
    if (item)
        clear();
}

void PdfSplitterList::deletePressed()
{
    clear();
}

void PdfSplitterList::handleDroppedFiles(const QStringList &files, int)
{
    for (const QString &file : files) {
        if (file.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
            addFileItem(file);
            return;
        }
    }
}

} // namespace jv
