#include "DocListView.h"

#include "DocListModel.h"
#include "Theme.h"

#include <QContextMenuEvent>
#include <QCursor>
#include <QDir>
#include <QDrag>
#include <QFileInfo>
#include <QHeaderView>
#include <QHelpEvent>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPersistentModelIndex>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolTip>
#include <QUrl>

#include <algorithm>

namespace jv {

namespace {

constexpr int kRowHeight = 28;
constexpr int kHeaderHeight = 30;
constexpr int kFilenameMinWidth = 72;
constexpr int kTypeaheadResetMs = 1250;
constexpr int kWarnSize = 16;
constexpr qreal kHeaderFontPx = 11.5;
constexpr qreal kBadgeFontPx = 10.5;

// Mischt zwei Farben: t = 0 ergibt a, t = 1 ergibt b.
QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor(qRound(a.red() + (b.red() - a.red()) * t), qRound(a.green() + (b.green() - a.green()) * t),
                  qRound(a.blue() + (b.blue() - a.blue()) * t));
}

// Schrift mit gebrochener Pixelgröße (QFont::setPixelSize kennt nur ganze Zahlen).
QFont fontWithPx(QFont font, qreal px, const QPaintDevice *device)
{
    const int dpi = device ? device->logicalDpiY() : 96;
    font.setPointSizeF(px * 72.0 / qMax(1, dpi));
    return font;
}

// Farben der Liste. Bei jedem Zeichnen frisch aus dem Farbschema gebildet – nie zwischenspeichern.
struct Colors {
    QColor base{theme::kSurface};
    QColor grid{theme::kGrid};
    QColor text{theme::kText};
    QColor muted{theme::kMuted};
    QColor selected{theme::kSelection};
    QColor selectedText{theme::kSelectionText};
    QColor hover{theme::kRowHover};
    // aktuelle, aber nicht ausgewählte Zeile: ein Hauch der Auswahlfarbe
    QColor currentRow{mix(QColor(theme::kSurface), QColor(theme::kSelection), theme::isLight() ? 0.45 : 0.28)};
    QColor selectedGrid{mix(QColor(theme::kSelection), QColor(theme::kSelectionText), 0.12)};
    QColor highlight{theme::isLight() ? QColor(0xff, 0xdd, 0x55) : QColor(theme::kYellow)};
    QColor highlightText{0x1c, 0x1c, 0x1c};
    QColor button{theme::kRaised};
    QColor buttonHover{theme::kRaisedHover};
    QColor buttonPressed{theme::kRaisedPressed};
    QColor buttonBorder{theme::kBorder};
    QColor warning{theme::isLight() ? QColor(0xe0, 0x8a, 0x00) : QColor(0xf5, 0xb0, 0x41)};
    QColor warningMark{theme::isLight() ? QColor(0xff, 0xff, 0xff) : QColor(0x2a, 0x21, 0x0a)};
};

// Grundton der Typ-Plakette nach Dateiart.
QColor typeHue(const QString &type)
{
    static const QStringList images = {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
                                       QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("tif"),
                                       QStringLiteral("tiff"), QStringLiteral("webp"), QStringLiteral("heic"),
                                       QStringLiteral("svg")};
    static const QStringList texts = {QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("log"),
                                      QStringLiteral("rtf")};
    static const QStringList office = {QStringLiteral("doc"), QStringLiteral("docx"), QStringLiteral("odt"),
                                       QStringLiteral("xls"), QStringLiteral("xlsx"), QStringLiteral("ods"),
                                       QStringLiteral("csv"), QStringLiteral("ppt"), QStringLiteral("pptx"),
                                       QStringLiteral("odp")};
    if (type == QLatin1String("pdf"))
        return QColor(0xe5, 0x53, 0x4b);      // rot
    if (images.contains(type))
        return QColor(0x17, 0xa5, 0x8c);      // blaugrün
    if (texts.contains(type))
        return QColor(0x6f, 0x8c, 0xad);      // schiefergrau-blau
    if (office.contains(type))
        return QColor(0x3b, 0x82, 0xd6);      // blau
    return QColor(0x8a, 0x94, 0x9e);          // neutral
}

// Fläche des "Set"-Knopfs in einer Issued-Zelle.
QRect setDateButtonRect(const QRect &cell)
{
    const int w = qMin(52, cell.width() - 9);
    const int h = qMin(20, cell.height() - 3);
    if (w < 12 || h < 8)
        return {};
    return QRect(cell.x() + (cell.width() - 1 - w) / 2, cell.y() + (cell.height() - 1 - h) / 2, w, h);
}

bool needsSetDateButton(const QModelIndex &index)
{
    return index.isValid() && index.column() == DocListModel::IssuedColumn
           && index.data(DocListModel::NeedsDateRole).toBool();
}

// Fläche des Warndreiecks "kein Text" am rechten Rand einer Filename-Zelle.
QRect missingTextIconRect(const QRect &cell)
{
    if (cell.width() < kWarnSize + 30)
        return {};
    return QRect(cell.right() - 7 - kWarnSize, cell.y() + (cell.height() - kWarnSize) / 2, kWarnSize, kWarnSize);
}

bool hasMissingTextIcon(const QModelIndex &index)
{
    return index.isValid() && index.column() == DocListModel::FilenameColumn
           && index.data(DocListModel::MissingTextRole).toBool();
}

QString missingTextToolTip()
{
    return QStringLiteral("No text available – this document is not searchable. Use Scan.");
}

} // namespace

// ---------------------------------------------------------------------------
// Kopfzeile: feste Höhe, vollständig selbst gezeichnet (Fläche, Beschriftung, Sortierdreieck).
// ---------------------------------------------------------------------------
class DocListHeader : public QHeaderView
{
public:
    DocListHeader(DocListModel *model, QWidget *parent) : QHeaderView(Qt::Horizontal, parent), m_model(model)
    {
        setSectionsClickable(true);
        setSectionsMovable(false);
        setStretchLastSection(false);
        setCascadingSectionResizes(false);
        setHighlightSections(false);
        setSortIndicatorShown(false);
        setMinimumSectionSize(15);
        setDefaultAlignment(Qt::AlignCenter);
        setFixedHeight(kHeaderHeight);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setStyleSheet(QStringLiteral("QHeaderView { background-color: %1; border: none; }").arg(theme::kHeaderBg));
    }

    QFont labelFont() const
    {
        QFont f = fontWithPx(font(), kHeaderFontPx, this);
        f.setWeight(QFont::Medium);
        return f;
    }

protected:
    void paintSection(QPainter *painter, const QRect &rect, int logicalIndex) const override
    {
        if (!rect.isValid())
            return;
        const bool sorted = logicalIndex == m_model->sortColumn();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setClipRect(rect);
        painter->fillRect(rect, QColor(theme::kHeaderBg));
        painter->setPen(QColor(theme::kGrid));
        painter->drawLine(rect.bottomLeft(), rect.bottomRight());
        // zarter senkrechter Trenner, nicht über die volle Höhe
        if (visualIndex(logicalIndex) < count() - 1)
            painter->drawLine(rect.right(), rect.top() + 8, rect.right(), rect.bottom() - 8);

        constexpr int triW = 8, triH = 5, triGap = 5;
        const bool left = logicalIndex == DocListModel::FilenameColumn;
        const bool showTriangle = sorted && rect.width() >= 16;
        QRect textRect = rect.adjusted(left ? 6 : 3, 0, -3, -1);
        if (showTriangle && left)
            textRect.setRight(rect.right() - 6 - triW - triGap);
        painter->setFont(labelFont());
        const QFontMetrics fm(painter->font());
        QString label = m_model->headerData(logicalIndex, Qt::Horizontal, Qt::DisplayRole).toString();
        // In zentrierten Spalten steht das Dreieck direkt hinter der Beschriftung.
        const int labelWidth = fm.horizontalAdvance(label);
        int triX = rect.right() - 5 - triW;
        if (showTriangle && !left) {
            const int total = labelWidth + triGap + triW;
            if (total <= textRect.width()) {
                const int start = textRect.x() + (textRect.width() - total) / 2;
                textRect = QRect(start, textRect.y(), labelWidth + 1, textRect.height());
                triX = start + labelWidth + triGap;
            } else {
                textRect.setRight(triX - 2);
            }
        } else if (showTriangle) {
            triX = qMin(textRect.x() + labelWidth + triGap, rect.right() - 6 - triW);
        }
        label = fm.elidedText(label, Qt::ElideRight, qMax(0, textRect.width()));
        painter->setPen(QColor(sorted ? theme::kText : theme::kHeaderText));
        painter->drawText(textRect, (left ? Qt::AlignLeft : Qt::AlignHCenter) | Qt::AlignVCenter | Qt::TextSingleLine, label);

        if (showTriangle) {
            const qreal x = triX, w = triW, h = triH;
            const qreal y = rect.top() + (rect.height() - 1 - h) / 2.0;
            QPolygonF triangle;
            if (m_model->sortOrder() == Qt::AscendingOrder)
                triangle << QPointF(x + w / 2, y) << QPointF(x, y + h) << QPointF(x + w, y + h);
            else
                triangle << QPointF(x, y) << QPointF(x + w, y) << QPointF(x + w / 2, y + h);
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(theme::kYellow));
            painter->drawPolygon(triangle);
        }
        painter->restore();
    }

private:
    DocListModel *m_model;
};

// ---------------------------------------------------------------------------
// Zellen: alles selbst gezeichnet. Hält auch den Zustand des "Set"-Knopfs.
// ---------------------------------------------------------------------------
class DocListDelegate : public QStyledItemDelegate
{
public:
    explicit DocListDelegate(QAbstractItemView *view) : QStyledItemDelegate(view), m_view(view) {}

    QPersistentModelIndex hovered;   // "Set"-Knopf unter dem Mauszeiger
    QPersistentModelIndex pressed;   // "Set"-Knopf, auf dem die Maustaste gedrückt wurde
    int hoverRow = -1;               // Zeile unter dem Mauszeiger

    static QString setDateToolTip() { return theme::withShortcut(QStringLiteral("F7"), QStringLiteral("Set issue date of the document")); }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const Colors c;
        const bool selected = option.state & QStyle::State_Selected;
        const QModelIndex cur = m_view->currentIndex();
        const bool currentRow = !selected && cur.isValid() && cur.row() == index.row();
        const int column = index.column();

        QColor background = c.base;
        if (selected)
            background = c.selected;
        else if (currentRow)
            background = c.currentRow;
        else if (index.row() == hoverRow)
            background = c.hover;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setClipRect(option.rect);
        painter->fillRect(option.rect, background);
        painter->setPen(selected ? c.selectedGrid : c.grid);          // nur waagerechte Linien
        painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
        painter->setFont(option.font);

        const QRect cell = option.rect.adjusted(0, 0, 0, -1);
        const QColor textColor = selected ? c.selectedText : c.text;
        if (column == DocListModel::FilenameColumn) {
            paintFilename(painter, option, index, cell, selected, c);
        } else if (column == DocListModel::TypeColumn) {
            paintTypeBadge(painter, option, index, cell, selected, background, c);
        } else if (needsSetDateButton(index)) {
            paintSetButton(painter, option, index, c);
        } else {
            const QRect textRect = cell.adjusted(4, 0, -4, 0);
            const QString text = option.fontMetrics.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight,
                                                               qMax(0, textRect.width()));
            painter->setPen(textColor);
            painter->drawText(textRect, Qt::AlignCenter | Qt::TextSingleLine, text);
        }
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(40, kRowHeight); }

    bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &option,
                   const QModelIndex &index) override
    {
        if (event->type() == QEvent::ToolTip && needsSetDateButton(index)) {
            if (setDateButtonRect(option.rect).contains(event->pos()))
                QToolTip::showText(event->globalPos(), setDateToolTip(), view->viewport(), setDateButtonRect(option.rect));
            else
                QToolTip::hideText();
            return true;
        }
        // Warndreieck "kein Text": eigener Hinweis; im übrigen Feld bleibt der Hinweis des Modells.
        if (event->type() == QEvent::ToolTip && hasMissingTextIcon(index)) {
            const QRect icon = missingTextIconRect(option.rect.adjusted(0, 0, 0, -1));
            if (icon.adjusted(-3, -3, 3, 3).contains(event->pos())) {
                QToolTip::showText(event->globalPos(), missingTextToolTip(), view->viewport(), icon.adjusted(-3, -3, 3, 3));
                return true;
            }
        }
        return QStyledItemDelegate::helpEvent(event, view, option, index);
    }

private:
    void paintFilename(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index,
                       const QRect &cell, bool selected, const Colors &c) const
    {
        QRect textRect = cell.adjusted(6, 0, -6, 0);
        if (textRect.width() <= 0)
            return;

        // Markierung "steht in einer Tab-Liste": abgerundeter Farbbalken, dann 6 px Abstand.
        const QColor marker = index.data(DocListModel::MarkerColorRole).value<QColor>();
        if (marker.isValid()) {
            const QRectF bar(textRect.x(), textRect.y() + qMax(0, (textRect.height() - 16) / 2), 5, 16);
            painter->setRenderHint(QPainter::Antialiasing, true);
            // Auf der Auswahlfarbe trennt ein Ring in der Listenfarbe den Balken ab (Blau auf Blau),
            // sonst genügt ein dünner dunkler Rand.
            if (selected) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(c.base);
                painter->drawRoundedRect(bar.adjusted(-1.5, -1.5, 1.5, 1.5), 3.5, 3.5);
            }
            painter->setPen(QPen(QColor(0, 0, 0, 60), 1));
            painter->setBrush(marker);
            painter->drawRoundedRect(bar.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            painter->setBrush(Qt::NoBrush);
            painter->setRenderHint(QPainter::Antialiasing, false);
            textRect.adjust(int(bar.width()) + 6, 0, 0, 0);
            if (textRect.width() <= 0)
                return;
        }

        // Warndreieck "kein Text" am rechten Rand; der Name endet davor.
        if (index.data(DocListModel::MissingTextRole).toBool()) {
            const QRect icon = missingTextIconRect(cell);
            if (icon.isValid() && icon.left() - 6 > textRect.left()) {
                paintWarning(painter, icon, selected, c);
                textRect.setRight(icon.left() - 6);
            }
        }

        const QFontMetrics &fm = option.fontMetrics;
        const QString text = fm.elidedText(index.data(DocListModel::DisplayNameRole).toString(), Qt::ElideRight, textRect.width());
        const QColor baseColor = selected ? c.selectedText : c.text;
        const int flags = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine;

        const QString term = index.data(DocListModel::HighlightTermRole).toString();
        const qsizetype pos = term.isEmpty() ? -1 : text.indexOf(term, 0, Qt::CaseInsensitive);
        painter->setClipRect(textRect, Qt::IntersectClip);
        if (pos < 0) {
            painter->setPen(baseColor);
            painter->drawText(textRect, flags, text);
            return;
        }

        const QString before = text.left(pos), match = text.mid(pos, term.size()), after = text.mid(pos + term.size());
        int x = textRect.x();
        painter->setPen(baseColor);
        painter->drawText(QRect(x, textRect.y(), textRect.right() - x + 1, textRect.height()), flags, before);
        x += fm.horizontalAdvance(before);

        const int matchWidth = qMax(1, fm.horizontalAdvance(match));
        const int markHeight = qMin(textRect.height() - 7, fm.height());
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        painter->setBrush(c.highlight);
        painter->drawRoundedRect(QRectF(x - 0.5, textRect.y() + (textRect.height() - markHeight) / 2.0, matchWidth + 1,
                                        qMax(1, markHeight)), 3, 3);
        painter->setBrush(Qt::NoBrush);
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setPen(c.highlightText);
        painter->drawText(QRect(x, textRect.y(), matchWidth + 2, textRect.height()), flags, match);
        x += matchWidth;

        painter->setPen(baseColor);
        painter->drawText(QRect(x, textRect.y(), qMax(0, textRect.right() - x + 1), textRect.height()), flags, after);
    }

    // Bernsteinfarbenes Warndreieck mit Ausrufezeichen.
    void paintWarning(QPainter *painter, const QRect &r, bool selected, const Colors &c) const
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const QRectF b = QRectF(r).adjusted(1, 1.5, -1, -1.5);
        QPolygonF triangle;
        triangle << QPointF(b.center().x(), b.top()) << QPointF(b.right(), b.bottom()) << QPointF(b.left(), b.bottom());
        // Auf der Auswahlfarbe hält ein dunkler Rand das Dreieck zusammen.
        QPen outline(selected ? mix(c.warning, QColor(Qt::black), 0.45) : c.warning, selected ? 1.6 : 1.4);
        outline.setJoinStyle(Qt::RoundJoin);
        painter->setPen(outline);
        painter->setBrush(c.warning);
        painter->drawPolygon(triangle);
        QPen mark(c.warningMark, 1.6);
        mark.setCapStyle(Qt::RoundCap);
        painter->setPen(mark);
        const qreal cx = b.center().x();
        painter->drawLine(QPointF(cx, b.top() + 5.0), QPointF(cx, b.bottom() - 4.6));
        painter->drawPoint(QPointF(cx, b.bottom() - 2.0));
        painter->restore();
    }

    // Dateityp als kleine farbige Plakette.
    void paintTypeBadge(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index,
                        const QRect &cell, bool selected, const QColor &rowBackground, const Colors &c) const
    {
        const QString type = index.data(Qt::DisplayRole).toString();
        if (type.isEmpty() || cell.width() < 14)
            return;
        const bool light = theme::isLight();
        const QColor hue = typeHue(type.toLower());
        // TypeShadedRole (alles außer PDF): die Plakette ist nur umrandet statt gefüllt – so heben sich
        // Nicht-PDFs wie früher durch die abgesetzte Zelle auf einen Blick ab.
        const bool outlined = index.data(DocListModel::TypeShadedRole).toBool();
        const QColor plate = light ? QColor(Qt::white) : mix(c.base, QColor(Qt::black), 0.25);
        QColor fill, border, text;
        if (outlined) {
            fill = selected ? mix(plate, hue, light ? 0.06 : 0.12) : rowBackground;
            border = light ? mix(hue, QColor(Qt::white), 0.25) : mix(hue, QColor(Qt::white), 0.15);
        } else {
            fill = mix(plate, hue, light ? 0.16 : 0.38);
            border = fill;
        }
        text = light ? mix(hue, QColor(Qt::black), 0.38) : mix(hue, QColor(Qt::white), 0.62);

        QFont f = fontWithPx(option.font, kBadgeFontPx, painter->device());
        f.setBold(true);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
        const QFontMetrics fm(f);
        const int maxWidth = cell.width() - 8;
        const QString label = fm.elidedText(type.toUpper(), Qt::ElideRight, qMax(0, maxWidth - 12));
        const int w = qMin(maxWidth, qMax(34, fm.horizontalAdvance(label) + 14));
        const int h = qMin(18, cell.height() - 4);
        if (w < 12 || h < 8)
            return;
        const QRectF pill(cell.x() + (cell.width() - w) / 2, cell.y() + (cell.height() - h) / 2, w, h);
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(QPen(border, 1));
        painter->setBrush(fill);
        painter->drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 4.5, 4.5);
        painter->setBrush(Qt::NoBrush);
        painter->setFont(f);
        painter->setPen(text);
        painter->drawText(pill.toRect(), Qt::AlignCenter | Qt::TextSingleLine, label);
    }

    void paintSetButton(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index,
                        const Colors &c) const
    {
        const QRect r = setDateButtonRect(option.rect);
        if (!r.isValid())
            return;
        const bool isPressed = pressed == index;
        const bool isHovered = hovered == index;
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(QPen(isHovered ? mix(c.buttonBorder, c.text, 0.25) : c.buttonBorder, 1));
        painter->setBrush(isPressed ? c.buttonPressed : (isHovered ? c.buttonHover : c.button));
        painter->drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        QFont f = option.font;
        f.setPixelSize(11);
        f.setWeight(QFont::Medium);
        painter->setFont(f);
        painter->setPen(c.text);
        painter->drawText(r, Qt::AlignCenter | Qt::TextSingleLine, QStringLiteral("Set"));
    }

    QAbstractItemView *m_view;
};

// ---------------------------------------------------------------------------
// Ansicht
// ---------------------------------------------------------------------------
DocListView::DocListView(DocListModel *model, QWidget *parent) : QTableView(parent), m_model(model)
{
    m_header = new DocListHeader(model, this);
    setHorizontalHeader(m_header);
    setModel(model);
    m_delegate = new DocListDelegate(this);
    setItemDelegate(m_delegate);

    setSelectionBehavior(QAbstractItemView::SelectRows);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    setAcceptDrops(false);                      // Importe nimmt die umgebende Ablagefläche an
    viewport()->setAcceptDrops(false);
    setDropIndicatorShown(false);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    verticalScrollBar()->setSingleStep(16);
    setShowGrid(false);                         // die Gitterlinien zeichnet der Delegate
    setWordWrap(false);
    setTabKeyNavigation(false);
    setCornerButtonEnabled(false);
    setMouseTracking(true);                     // Hover des "Set"-Knopfs
    setFrameShape(QFrame::NoFrame);
    setStyleSheet(QStringLiteral("QTableView { background-color: %1; border: none; }").arg(theme::kSurface));

    QHeaderView *rows = verticalHeader();
    rows->hide();
    rows->setMinimumSectionSize(kRowHeight);
    rows->setDefaultSectionSize(kRowHeight);
    rows->setSectionResizeMode(QHeaderView::Fixed);

    for (int column = 0; column < DocListModel::ColumnCount; ++column)
        m_header->setSectionResizeMode(column, column == DocListModel::FilenameColumn ? QHeaderView::Stretch : QHeaderView::Fixed);
    for (int column : {DocListModel::IndexColumn, DocListModel::AddedColumn, DocListModel::CreatedColumn, DocListModel::PagesColumn})
        setColumnHidden(column, true);
    syncColumns();

    m_typeaheadTimer = new QTimer(this);
    m_typeaheadTimer->setSingleShot(true);
    m_typeaheadTimer->setInterval(kTypeaheadResetMs);
    connect(m_typeaheadTimer, &QTimer::timeout, this, [this] { m_typeahead.clear(); });

    connect(m_model, &DocListModel::aboutToRebuild, this, &DocListView::onAboutToRebuild);
    connect(m_model, &DocListModel::rebuilt, this, &DocListView::onRebuilt);
    connect(verticalScrollBar(), &QAbstractSlider::valueChanged, this, [this] { refreshHoverRow(); });
    connect(m_header, &QHeaderView::sectionClicked, this, &DocListView::onHeaderClicked);
    connect(m_header, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        emit headerContextMenuRequested(m_header->viewport()->mapToGlobal(pos));
    });
}

// --- Abfragen ---------------------------------------------------------------

QList<int> DocListView::selectedRowNumbers() const
{
    QList<int> rows;
    if (!selectionModel())
        return rows;
    const QItemSelection selection = selectionModel()->selection();
    for (const QItemSelectionRange &range : selection) {
        for (int row = range.top(); row <= range.bottom(); ++row)
            rows << row;
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

QStringList DocListView::selectedPaths() const
{
    QStringList paths;
    const QList<int> rows = selectedRowNumbers();
    paths.reserve(rows.size());
    for (int row : rows)
        paths << m_model->pathAt(row);
    return paths;
}

QString DocListView::topSelectedPath() const
{
    const QList<int> rows = selectedRowNumbers();
    return rows.isEmpty() ? QString() : m_model->pathAt(rows.first());
}

QString DocListView::currentPath() const
{
    const QModelIndex index = currentIndex();
    return index.isValid() ? m_model->pathAt(index.row()) : QString();
}

QString DocListView::neighbourAfterRemoval(const QStringList &paths) const
{
    int lowest = -1, highest = -1;      // unterste / oberste entfernte Zeile
    for (const QString &path : paths) {
        const int row = m_model->rowForPath(path);
        if (row < 0)
            continue;
        lowest = qMax(lowest, row);
        highest = highest < 0 ? row : qMin(highest, row);
    }
    if (lowest < 0)
        return currentPath();           // nichts Sichtbares wird entfernt
    if (lowest + 1 < m_model->rowCount())
        return m_model->pathAt(lowest + 1);
    return highest > 0 ? m_model->pathAt(highest - 1) : QString();
}

// --- Programmgesteuerte Auswahl ---------------------------------------------

void DocListView::applySelection(const QList<int> &rows, int currentRow)
{
    QItemSelectionModel *sm = selectionModel();
    if (!sm)
        return;
    QItemSelection selection;
    const int lastColumn = DocListModel::ColumnCount - 1;
    for (qsizetype i = 0; i < rows.size();) {
        qsizetype j = i;
        while (j + 1 < rows.size() && rows[j + 1] == rows[j] + 1)
            ++j;
        selection.select(m_model->index(rows[i], 0), m_model->index(rows[j], lastColumn));
        i = j + 1;
    }

    ++m_quiet;
    ++m_batch;
    if (currentRow >= 0 && currentRow < m_model->rowCount())
        setCurrentIndex(m_model->index(currentRow, DocListModel::FilenameColumn));   // setzt auch den Umschalt-Anker
    else
        sm->setCurrentIndex(QModelIndex(), QItemSelectionModel::NoUpdate);
    sm->select(selection, QItemSelectionModel::ClearAndSelect);
    --m_batch;
    --m_quiet;
    if (m_batch == 0 && m_batchDirty) {
        m_batchDirty = false;
        emit selectionPathsChanged();
    }
}

bool DocListView::selectPaths(const QStringList &paths, const QString &currentPath, bool scrollTo, bool center)
{
    QList<int> rows;
    for (const QString &path : paths) {
        const int row = m_model->rowForPath(path);
        if (row >= 0)
            rows << row;
    }
    if (rows.isEmpty())
        return false;
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    int currentRow = currentPath.isEmpty() ? -1 : m_model->rowForPath(currentPath);
    if (currentRow < 0 || !rows.contains(currentRow))
        currentRow = rows.first();

    const int vertical = verticalScrollBar()->value(), horizontal = horizontalScrollBar()->value();
    applySelection(rows, currentRow);
    // Das Setzen der aktuellen Zeile rollt von sich aus; hier gilt allein der Wunsch des Aufrufers.
    horizontalScrollBar()->setValue(horizontal);
    if (scrollTo) {
        QTableView::scrollTo(m_model->index(currentRow, DocListModel::FilenameColumn),
                             center ? QAbstractItemView::PositionAtCenter : QAbstractItemView::EnsureVisible);
        horizontalScrollBar()->setValue(horizontal);
    } else {
        verticalScrollBar()->setValue(vertical);
    }
    return true;
}

void DocListView::clearSelectionQuietly()
{
    applySelection({}, -1);
}

void DocListView::moveToRow(int row)
{
    if (row < 0 || row >= m_model->rowCount())
        return;
    const QModelIndex previous = currentIndex();
    applySelection({row}, row);
    QTableView::scrollTo(m_model->index(row, DocListModel::FilenameColumn), QAbstractItemView::PositionAtCenter);
    if (!previous.isValid() || previous.row() != row)
        emit userCurrentChanged(m_model->pathAt(row));
}

// --- Neuaufbau des Modells ---------------------------------------------------

void DocListView::onAboutToRebuild()
{
    m_snapshot.selected = selectedPaths();
    m_snapshot.current = currentPath();
    m_snapshot.scroll = verticalScrollBar()->value();
    ++m_quiet;
    ++m_batch;
}

void DocListView::onRebuilt()
{
    m_delegate->hovered = QPersistentModelIndex();
    m_delegate->pressed = QPersistentModelIndex();
    refreshHoverRow();

    QList<int> rows;
    for (const QString &path : std::as_const(m_snapshot.selected)) {
        const int row = m_model->rowForPath(path);
        if (row >= 0)
            rows << row;
    }
    std::sort(rows.begin(), rows.end());
    const int currentRow = m_snapshot.current.isEmpty() ? -1 : m_model->rowForPath(m_snapshot.current);

    applySelection(rows, currentRow);
    updateGeometries();                                   // Rollbereich gilt sonst erst nach dem nächsten Layout
    verticalScrollBar()->setValue(m_snapshot.scroll);
    m_snapshot = Snapshot();
    m_header->viewport()->update();                       // Sortierdreieck

    --m_batch;
    --m_quiet;
    m_batchDirty = false;
    emit selectionPathsChanged();
}

// --- Spalten und Sortierung --------------------------------------------------

void DocListView::syncColumns()
{
    m_header->ensurePolished();
    // "Pages": Textbreite + 12 wie im Original, dazu beidseitig Platz für das Sortierdreieck,
    // das sonst in der zentrierten Beschriftung läge.
    const int pagesWidth = qMax(24, QFontMetrics(m_header->labelFont()).horizontalAdvance(QStringLiteral("Pages")) + 12 + 14);
    const int widths[DocListModel::ColumnCount] = {42, 74, 74, 74, 0, pagesWidth, 58};
    int fixedTotal = 0;
    for (int column = 0; column < DocListModel::ColumnCount; ++column) {
        if (column == DocListModel::FilenameColumn || isColumnHidden(column))
            continue;
        if (m_header->sectionSize(column) != widths[column])
            m_header->resizeSection(column, widths[column]);
        fixedTotal += widths[column];
    }
    // Der Dateiname füllt den Rest, wird aber nie schmaler als 72 px (dann wird waagerecht gerollt).
    const bool stretch = viewport()->width() - fixedTotal >= kFilenameMinWidth;
    const QHeaderView::ResizeMode mode = stretch ? QHeaderView::Stretch : QHeaderView::Fixed;
    if (m_header->sectionResizeMode(DocListModel::FilenameColumn) != mode)
        m_header->setSectionResizeMode(DocListModel::FilenameColumn, mode);
    if (!stretch && m_header->sectionSize(DocListModel::FilenameColumn) != kFilenameMinWidth)
        m_header->resizeSection(DocListModel::FilenameColumn, kFilenameMinWidth);
}

void DocListView::setColumnShown(int column, bool shown)
{
    if (column < 0 || column >= DocListModel::ColumnCount || column == DocListModel::FilenameColumn)
        return;
    setColumnHidden(column, !shown);
    horizontalScrollBar()->setValue(0);
    syncColumns();
    m_header->viewport()->update();
}

bool DocListView::isColumnShown(int column) const
{
    return column >= 0 && column < DocListModel::ColumnCount && !isColumnHidden(column);
}

void DocListView::setSortIndicator(int column, Qt::SortOrder order)
{
    m_model->setSort(column, order);
    m_header->viewport()->update();
}

void DocListView::onHeaderClicked(int section)
{
    if (section <= DocListModel::IndexColumn || section >= DocListModel::ColumnCount)
        return;                                           // nach "Index" wird nicht sortiert
    const Qt::SortOrder order = (section == m_model->sortColumn() && m_model->sortOrder() == Qt::AscendingOrder)
                                    ? Qt::DescendingOrder : Qt::AscendingOrder;
    setSortIndicator(section, order);
    emit sortChangedByUser(m_model->sortColumn(), m_model->sortOrder());
}

// --- Tastatur ---------------------------------------------------------------

int DocListView::findTypeaheadRow(int startRow) const
{
    const int count = m_model->rowCount();
    const QString needle = m_typeahead.trimmed().toLower();
    if (count <= 0)
        return -1;
    const int first = qBound(0, startRow, count - 1);
    for (int step = 0; step < count; ++step) {
        const int row = (first + step) % count;
        const QString name = m_model->index(row, DocListModel::FilenameColumn)
                                 .data(DocListModel::DisplayNameRole).toString().trimmed().toLower();
        if (name.startsWith(needle))
            return row;
    }
    return -1;
}

bool DocListView::handleTypeahead(QKeyEvent *event)
{
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    if (event->key() == Qt::Key_Backspace) {
        if (m_typeahead.isEmpty())
            return false;
        m_typeahead.chop(1);
        if (!m_typeahead.isEmpty())
            moveToRow(findTypeaheadRow(0));
        m_typeaheadTimer->start();
        return true;
    }
    const QString text = event->text();
    if (text.isEmpty() || !std::all_of(text.begin(), text.end(), [](QChar ch) { return ch.isPrint(); }))
        return false;
    m_typeahead += text;
    moveToRow(findTypeaheadRow(qMax(0, currentIndex().row())));   // -1 (kein Treffer) wird übergangen
    m_typeaheadTimer->start();
    return true;
}

void DocListView::keyPressEvent(QKeyEvent *event)
{
    if (handleTypeahead(event)) {
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
        event->accept();
        return;
    }
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool plain = modifiers == Qt::NoModifier || modifiers == Qt::KeypadModifier;
    const int count = m_model->rowCount();

    switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (plain) {
            emit enterPressed();
            event->accept();
            return;
        }
        break;
    case Qt::Key_Home:
    case Qt::Key_End:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
        if (plain) {
            if (count > 0) {
                int reference = currentIndex().row();
                if (reference < 0) {
                    const QList<int> rows = selectedRowNumbers();
                    reference = rows.isEmpty() ? 0 : rows.first();
                }
                const int page = qMax(1, viewport()->height() / kRowHeight);
                int target = reference;
                switch (event->key()) {
                case Qt::Key_Home: target = 0; break;
                case Qt::Key_End: target = count - 1; break;
                case Qt::Key_PageUp: target = qMax(0, reference - page); break;
                default: target = qMin(count - 1, reference + page); break;
                }
                moveToRow(target);
            }
            event->accept();
            return;
        }
        break;
    case Qt::Key_F2:
        emit renameRequested(currentPath());
        event->accept();
        return;
    case Qt::Key_Delete:
        emit deleteRequested();
        event->accept();
        return;
    default:
        break;
    }
    QTableView::keyPressEvent(event);
}

// --- Maus --------------------------------------------------------------------

QModelIndex DocListView::setDateButtonAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    if (needsSetDateButton(index) && setDateButtonRect(visualRect(index)).contains(viewportPos))
        return index;
    return {};
}

void DocListView::setHoveredSetDate(const QModelIndex &index)
{
    if (m_delegate->hovered == index)
        return;
    const QModelIndex old = m_delegate->hovered;
    m_delegate->hovered = index;
    if (old.isValid())
        update(old);
    if (index.isValid())
        update(index);
}

void DocListView::setHoverRow(int row)
{
    if (m_delegate->hoverRow == row)
        return;
    const int old = m_delegate->hoverRow;
    m_delegate->hoverRow = row;
    updateRow(old);
    updateRow(row);
}

// Nach Rollen oder Neuaufbau liegt unter dem ruhenden Mauszeiger eine andere Zeile.
void DocListView::refreshHoverRow()
{
    if (!viewport()->underMouse()) {
        setHoverRow(-1);
        return;
    }
    setHoverRow(indexAt(viewport()->mapFromGlobal(QCursor::pos())).row());
}

void DocListView::pressSetDate(const QModelIndex &index)
{
    m_delegate->pressed = index;
    update(index);
}

void DocListView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {              // rechts: contextMenuEvent regelt die Auswahl
        event->accept();
        return;
    }
    const QPoint pos = event->position().toPoint();
    const QModelIndex button = setDateButtonAt(pos);
    if (button.isValid()) {                               // weder Auswahl noch Herausziehen
        pressSetDate(button);
        event->accept();
        return;
    }
    m_leftDown = true;
    m_afterDoubleClick = false;
    m_currentChangedWhileDown = false;
    m_pressedOnRow = indexAt(pos).isValid();
    QTableView::mousePressEvent(event);
}

void DocListView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_delegate->pressed.isValid()) {
        event->accept();
        return;
    }
    setHoveredSetDate(event->buttons() == Qt::NoButton ? setDateButtonAt(event->position().toPoint()) : QModelIndex());
    setHoverRow(indexAt(event->position().toPoint()).row());
    QTableView::mouseMoveEvent(event);
}

void DocListView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }
    const QPoint pos = event->position().toPoint();
    if (m_delegate->pressed.isValid()) {
        const QModelIndex button = m_delegate->pressed;
        m_delegate->pressed = QPersistentModelIndex();
        update(button);
        setHoveredSetDate(setDateButtonAt(pos));
        event->accept();
        if (setDateButtonAt(pos) == button)
            emit setDateRequested(m_model->pathAt(button.row()));
        return;
    }
    const bool wasDown = m_leftDown;
    const bool report = wasDown && !m_afterDoubleClick && (m_pressedOnRow || m_currentChangedWhileDown);
    m_leftDown = false;
    m_afterDoubleClick = false;
    m_currentChangedWhileDown = false;
    QTableView::mouseReleaseEvent(event);
    if (report) {
        const QString path = currentPath();
        if (!path.isEmpty())
            emit rowClicked(path);
    }
}

void DocListView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }
    const QPoint pos = event->position().toPoint();
    const QModelIndex button = setDateButtonAt(pos);
    if (button.isValid()) {                               // schneller zweiter Klick auf den Knopf
        pressSetDate(button);
        event->accept();
        return;
    }
    m_leftDown = true;
    m_currentChangedWhileDown = false;
    QTableView::mouseDoubleClickEvent(event);
    m_afterDoubleClick = true;                            // das folgende Loslassen ist kein weiterer Klick
    const QModelIndex index = indexAt(pos);
    if (index.isValid())
        emit rowDoubleClicked(m_model->pathAt(index.row()));
}

void DocListView::contextMenuEvent(QContextMenuEvent *event)
{
    QModelIndex index;
    QPoint globalPos = event->globalPos();
    if (event->reason() == QContextMenuEvent::Mouse) {
        index = indexAt(event->pos());
    } else {                                              // Menütaste: an der aktuellen Zeile
        index = currentIndex();
        if (index.isValid())
            globalPos = viewport()->mapToGlobal(visualRect(index.siblingAtColumn(DocListModel::FilenameColumn)).center());
    }
    if (!index.isValid())
        return;                                           // leere Fläche: kein Menü
    event->accept();

    const QModelIndex target = m_model->index(index.row(), DocListModel::FilenameColumn);
    QItemSelectionModel *sm = selectionModel();
    ++m_batch;
    if (!sm->isSelected(target))
        sm->select(target, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    sm->setCurrentIndex(target, QItemSelectionModel::NoUpdate);   // löst userCurrentChanged aus, wenn die Zeile wechselt
    --m_batch;
    if (m_batch == 0 && m_batchDirty) {
        m_batchDirty = false;
        emit selectionPathsChanged();
    }
    QTableView::scrollTo(target, QAbstractItemView::EnsureVisible);
    emit rowContextMenuRequested(globalPos);
}

bool DocListView::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::Leave) {
        setHoveredSetDate(QModelIndex());
        setHoverRow(-1);
    }
    return QTableView::viewportEvent(event);
}

// --- Herausziehen ------------------------------------------------------------

void DocListView::startDrag(Qt::DropActions supportedActions)
{
    const bool currentChanged = m_currentChangedWhileDown;
    m_leftDown = false;                                   // das Loslassen kommt hier nicht mehr an
    m_currentChangedWhileDown = false;

    QStringList paths = selectedPaths();
    if (paths.isEmpty() && !currentPath().isEmpty())
        paths << currentPath();
    QList<QUrl> urls;
    QStringList nativePaths, urlTexts;
    for (const QString &path : std::as_const(paths)) {
        if (path.isEmpty())
            continue;
        const QString absolute = QFileInfo(path).absoluteFilePath();
        const QUrl url = QUrl::fromLocalFile(absolute);
        if (urls.contains(url))
            continue;
        urls << url;
        nativePaths << QDir::toNativeSeparators(absolute);
        urlTexts << url.toString();
    }
    if (urls.isEmpty())
        return;

    auto *mime = new QMimeData;
    mime->setUrls(urls);
    mime->setText(nativePaths.join(QLatin1Char('\n')));
    mime->setData(QStringLiteral("x-special/gnome-copied-files"),
                  (QStringLiteral("copy\n") + urlTexts.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());

    // Pille in der Akzentfarbe mit der Anzahl
    const QString label = urls.size() == 1 ? QStringLiteral("1 File") : QStringLiteral("%1 Files").arg(urls.size());
    const qreal dpr = devicePixelRatioF();
    const QSize size(fontMetrics().horizontalAdvance(label) + 24, 30);
    QPixmap pixmap(size * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    {
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        QColor pill(theme::kAccent);
        pill.setAlpha(225);
        painter.setBrush(pill);
        painter.drawRoundedRect(QRectF(QPointF(0, 0), QSizeF(size)).adjusted(0.5, 2.5, -0.5, -2.5), 12.5, 12.5);
        painter.setFont(font());
        painter.setPen(QColor(theme::isLight() ? Qt::white : Qt::black));
        painter.drawText(QRect(QPoint(0, 0), size), Qt::AlignCenter, label);
    }

    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(pixmap);
    drag->setHotSpot(QPoint(0, 15));
    drag->exec(supportedActions | Qt::CopyAction | Qt::MoveAction | Qt::LinkAction, Qt::CopyAction);

    // Wurde eine bisher nicht aktuelle Zeile gezogen, bekommt die Vorschau sie jetzt nachgereicht.
    if (currentChanged && !currentPath().isEmpty())
        emit rowClicked(currentPath());
}

// --- Rückmeldungen der Basisklasse ------------------------------------------

void DocListView::updateRow(int row)
{
    if (row < 0 || row >= m_model->rowCount())
        return;
    viewport()->update(QRect(0, rowViewportPosition(row), viewport()->width(), rowHeight(row)));
}

void DocListView::currentChanged(const QModelIndex &current, const QModelIndex &previous)
{
    QTableView::currentChanged(current, previous);
    const int newRow = current.isValid() ? current.row() : -1;
    const int oldRow = previous.isValid() ? previous.row() : -1;
    if (newRow == oldRow)
        return;
    updateRow(oldRow);                                    // Hervorhebung der aktuellen Zeile über alle Zellen
    updateRow(newRow);
    if (m_quiet > 0 || newRow < 0)
        return;
    if (m_leftDown) {                                     // erst beim Loslassen melden (rowClicked)
        m_currentChangedWhileDown = true;
        return;
    }
    emit userCurrentChanged(m_model->pathAt(newRow));
}

void DocListView::selectionChanged(const QItemSelection &selected, const QItemSelection &deselected)
{
    QTableView::selectionChanged(selected, deselected);
    updateRow(currentIndex().row());
    if (m_batch > 0) {
        m_batchDirty = true;
        return;
    }
    emit selectionPathsChanged();
}

// --- Zeichnen und Größe ------------------------------------------------------

void DocListView::paintEvent(QPaintEvent *event)
{
    QTableView::paintEvent(event);
    if (m_model->rowCount() > 0 || m_model->totalCount() > 0)
        return;
    QPainter painter(viewport());
    theme::paintPlaceholder(&painter, viewport()->rect(), QStringLiteral("Drag & Drop Files Here to Import"));
}

void DocListView::resizeEvent(QResizeEvent *event)
{
    QTableView::resizeEvent(event);
    syncColumns();
}

} // namespace jv
