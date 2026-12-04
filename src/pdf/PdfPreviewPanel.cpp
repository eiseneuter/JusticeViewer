#include "PdfPreviewPanel.h"

#include "PdfView.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace jv {

namespace {

constexpr int kSlotW = 134, kSlotH = 164, kThumbW = 96, kThumbH = 136;

// Schrift direkt auf dem Fensterhintergrund: im dunklen Schema das helle Blau der Eingabefelder.
QString onBgText()
{
    return theme::isLight() ? theme::kText : theme::kInput;
}

QIcon magnifierIcon()
{
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(theme::kInputText), 1.6, Qt::SolidLine, Qt::RoundCap));
    p.drawEllipse(QPointF(6.8, 6.8), 4.2, 4.2);
    p.drawLine(QPointF(10.0, 10.0), QPointF(13.6, 13.6));
    return QIcon(pm);
}

// Auswahlkästchen "all / odd / even" über der Miniaturleiste.
class BulkOption : public QAbstractButton
{
public:
    BulkOption(const QString &mode, const QString &label, QWidget *parent) : QAbstractButton(parent)
    {
        setText(label);
        setProperty("mode", mode);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFixedSize(38, 34);
        setToolTip(QStringLiteral("Select pages to split"));
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        theme::paintCheckBox(&p, QRect((width() - 14) / 2, 1, 14, 14), isChecked() ? 1 : 0,
                             theme::isLight() ? QColor(theme::kMuted) : QColor(0x73, 0x8e, 0xa6));
        p.setPen(QColor(theme::kText));
        QFont f = p.font();
        f.setPixelSize(12);
        p.setFont(f);
        p.drawText(QRect(0, 17, width(), height() - 17), Qt::AlignHCenter | Qt::AlignTop, text());
    }
};

} // namespace

// ------------------------------------------------------ InlineButtonLineEdit --

InlineButtonLineEdit::InlineButtonLineEdit(QWidget *parent) : QLineEdit(parent)
{
    setStyleSheet(theme::lineEditStyle());
}

QToolButton *InlineButtonLineEdit::addButton(bool left, const QString &text, const QString &tooltip, int width)
{
    auto *b = new QToolButton(this);
    b->setText(text);
    b->setToolTip(tooltip);
    b->setCursor(Qt::ArrowCursor);
    b->setFocusPolicy(Qt::TabFocus);
    b->setFixedSize(width, 18);
    b->setStyleSheet(theme::subControlStyle(theme::kInputText, 13));
    (left ? m_left : m_right) << b;
    relayout();
    return b;
}

void InlineButtonLineEdit::resizeEvent(QResizeEvent *event)
{
    QLineEdit::resizeEvent(event);
    relayout();
}

void InlineButtonLineEdit::relayout()
{
    int x = 6;
    for (QToolButton *b : std::as_const(m_left)) {
        b->move(x, (height() - b->height()) / 2);
        x += b->width() + 3;
    }
    const int leftMargin = m_left.isEmpty() ? 0 : x + 2;
    x = width() - 6;
    for (auto it = m_right.crbegin(); it != m_right.crend(); ++it) {
        x -= (*it)->width();
        (*it)->move(x, (height() - (*it)->height()) / 2);
        x -= 3;
    }
    const int rightMargin = m_right.isEmpty() ? 0 : width() - x;
    setTextMargins(leftMargin, 0, rightMargin, 0);
}

// --------------------------------------------------------- PdfThumbnailStrip --

PdfThumbnailStrip::PdfThumbnailStrip(PdfView *view, QWidget *parent) : QAbstractScrollArea(parent), m_view(view)
{
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFocusPolicy(Qt::NoFocus);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setSingleStep(kSlotH);
    m_renderTimer.setSingleShot(true);
    m_renderTimer.setInterval(0);
    connect(&m_renderTimer, &QTimer::timeout, this, &PdfThumbnailStrip::renderNext);
    // Am Rollbalken ziehen blättert die Vorschau mit.
    connect(verticalScrollBar(), &QScrollBar::sliderMoved, this, [this](int value) {
        const int page = qBound(0, (value + kSlotH / 2) / kSlotH, qMax(0, m_view->pageCount() - 1));
        m_syncing = true;
        emit pageActivated(page);
        m_syncing = false;
    });
}

void PdfThumbnailStrip::reset()
{
    m_thumbs.clear();
    m_splitOrder.clear();
    m_current = -1;
    updateRange();
    verticalScrollBar()->setValue(0);
    viewport()->update();
}

void PdfThumbnailStrip::updateRange()
{
    const int total = m_view->pageCount() * kSlotH;
    verticalScrollBar()->setRange(0, qMax(0, total - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
}

QRect PdfThumbnailStrip::slotRect(int page) const
{
    const int x0 = qMax(0, (viewport()->width() - kSlotW) / 2);
    return {x0, page * kSlotH - verticalScrollBar()->value(), kSlotW, kSlotH};
}

QRect PdfThumbnailStrip::checkboxRect(const QRect &slot) const
{
    return {slot.x() + 1, slot.y() + (kThumbH - 20) / 2, 24, 20};
}

QRect PdfThumbnailStrip::imageRect(const QRect &slot) const
{
    return {slot.x() + 38, slot.y(), kThumbW, kThumbH};
}

void PdfThumbnailStrip::setCurrentPage(int page)
{
    if (m_current == page)
        return;
    m_current = page;
    if (!m_syncing && page >= 0) {
        const int top = page * kSlotH, bottom = top + kSlotH;
        QScrollBar *v = verticalScrollBar();
        if (top < v->value())
            v->setValue(top);
        else if (bottom > v->value() + viewport()->height())
            v->setValue(bottom - viewport()->height());
    }
    viewport()->update();
}

void PdfThumbnailStrip::setSplitOrder(const QList<int> &pages1Based)
{
    m_splitOrder = pages1Based;
    viewport()->update();
}

void PdfThumbnailStrip::invalidatePage(int page)
{
    m_thumbs.remove(page);
    viewport()->update();
}

void PdfThumbnailStrip::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    updateRange();
}

void PdfThumbnailStrip::scrollContentsBy(int, int) { viewport()->update(); }

void PdfThumbnailStrip::renderNext()
{
    const int count = m_view->pageCount();
    const int first = qMax(0, verticalScrollBar()->value() / kSlotH);
    const int last = qMin(count - 1, (verticalScrollBar()->value() + viewport()->height()) / kSlotH);
    for (int page = first; page <= last; ++page) {
        if (m_thumbs.contains(page))
            continue;
        m_thumbs.insert(page, m_view->renderThumbnail(page, QSize(kThumbW, kThumbH)));
        viewport()->update();
        m_renderTimer.start();
        return;
    }
}

void PdfThumbnailStrip::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const int count = m_view->pageCount();
    if (count <= 0)
        return;
    const int first = qMax(0, verticalScrollBar()->value() / kSlotH);
    const int last = qMin(count - 1, (verticalScrollBar()->value() + viewport()->height()) / kSlotH);
    bool missing = false;
    for (int page = first; page <= last; ++page) {
        const QRect slot = slotRect(page);
        const QRect box = checkboxRect(slot);
        const int order = m_splitOrder.indexOf(page + 1);
        if (order >= 0) {
            p.setPen(QPen(QColor(theme::kAccent), 1.6));
            p.setBrush(QColor(theme::kBg));
            p.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
            QFont f = p.font();
            f.setBold(true);
            f.setPixelSize(13);
            p.setFont(f);
            p.setPen(QColor(theme::kText));
            p.drawText(box, Qt::AlignCenter, QString::number(order + 1));
        } else {
            p.setPen(QPen(QColor(theme::kBorder), 1.6));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        }

        const QRect area = imageRect(slot);
        QRect drawn = area;
        auto it = m_thumbs.constFind(page);
        if (it != m_thumbs.constEnd() && !it->isNull()) {
            const QSize size = it->deviceIndependentSize().toSize();
            drawn = QRect(area.x() + (area.width() - size.width()) / 2, area.y() + (area.height() - size.height()) / 2,
                          size.width(), size.height());
            // Weiße Miniatur auf hellem Grund: feine Kante wie um die Seiten der Ansicht.
            if (theme::isLight())
                p.fillRect(drawn.adjusted(-1, -1, 1, 1), QColor(theme::kBorder));
            p.drawImage(drawn, *it);
        } else {
            p.fillRect(area, theme::isLight() ? QColor(0, 0, 0, 18) : QColor(255, 255, 255, 30));
            missing = true;
        }
        if (page == m_current) {
            p.setPen(Qt::NoPen);
            QColor mark(theme::kAccent);
            mark.setAlpha(132);
            p.setBrush(mark);
            p.drawRoundedRect(area.adjusted(-7, 0, 7, 0), 6, 6);
        }
        QFont f = p.font();
        f.setBold(false);
        f.setPixelSize(15);
        p.setFont(f);
        p.setPen(QColor(theme::kText));
        p.drawText(QRect(area.x(), area.bottom() + 3, area.width(), 22), Qt::AlignHCenter | Qt::AlignTop,
                   QString::number(page + 1));
    }
    if (missing && !m_renderTimer.isActive())
        m_renderTimer.start();
}

void PdfThumbnailStrip::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    const QPoint pos = event->position().toPoint();
    const int page = (pos.y() + verticalScrollBar()->value()) / kSlotH;
    if (page < 0 || page >= m_view->pageCount())
        return;
    const QRect slot = slotRect(page);
    if (checkboxRect(slot).adjusted(-2, -6, 6, 6).contains(pos))
        emit checkboxToggled(page + 1, !m_splitOrder.contains(page + 1));
    else if (imageRect(slot).contains(pos))
        emit pageActivated(page);
    event->accept();
}

void PdfThumbnailStrip::wheelEvent(QWheelEvent *event)
{
    // Ein Rasterschritt = eine Seite weiter, die Vorschau folgt.
    const int delta = event->angleDelta().y() ? event->angleDelta().y() : event->pixelDelta().y();
    if (delta != 0 && m_view->pageCount() > 0) {
        const int base = m_current >= 0 ? m_current : verticalScrollBar()->value() / kSlotH;
        const int target = qBound(0, base + (delta > 0 ? -1 : 1), m_view->pageCount() - 1);
        if (target != base)
            emit pageActivated(target);
    }
    event->accept();
}

// ----------------------------------------------------------- PdfPreviewPanel --

PdfPreviewPanel::PdfPreviewPanel(QWidget *parent) : QWidget(parent)
{
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(4);

    m_view = new PdfView;
    auto *controls = new QHBoxLayout;
    controls->setContentsMargins(5, 5, 5, 0);
    controls->setSpacing(5);
    buildToolbar(controls);
    page->addLayout(controls);

    m_splitter = new QSplitter(Qt::Horizontal);
    m_splitter->setChildrenCollapsible(false);

    m_thumbsPanel = new QWidget;
    m_thumbsPanel->setMinimumWidth(160);
    m_thumbsPanel->setMaximumWidth(240);
    auto *thumbs = new QVBoxLayout(m_thumbsPanel);
    thumbs->setContentsMargins(4, 0, 0, 0);
    thumbs->setSpacing(2);
    auto *bulkRow = new QHBoxLayout;
    bulkRow->setContentsMargins(0, 0, 0, 0);
    bulkRow->setSpacing(8);
    bulkRow->addStretch(1);
    for (const auto &[mode, label] : {std::pair{QStringLiteral("all"), QStringLiteral("all")},
                                      std::pair{QStringLiteral("odd"), QStringLiteral("odd")},
                                      std::pair{QStringLiteral("even"), QStringLiteral("even")}}) {
        auto *option = new BulkOption(mode, label, m_thumbsPanel);
        connect(option, &QAbstractButton::clicked, this, [this, option](bool checked) {
            onBulkToggled(option->property("mode").toString(), checked);
        });
        m_bulkOptions << option;
        bulkRow->addWidget(option, 0, Qt::AlignVCenter);
    }
    bulkRow->addStretch(1);
    thumbs->addLayout(bulkRow);
    m_strip = new PdfThumbnailStrip(m_view);
    thumbs->addWidget(m_strip, 1);
    m_splitter->addWidget(m_thumbsPanel);

    m_viewContainer = new QWidget;
    auto *viewLayout = new QVBoxLayout(m_viewContainer);
    viewLayout->setContentsMargins(0, 0, 0, 0);
    viewLayout->addWidget(m_view);
    m_missingLabel = new QLabel(m_viewContainer);
    m_missingLabel->setAlignment(Qt::AlignCenter);
    m_missingLabel->setWordWrap(true);
    m_missingLabel->setStyleSheet(QStringLiteral("color: %2; background: %1; padding: 12px;")
                                      .arg(theme::kBg, theme::isLight() ? theme::kMuted : theme::kRaisedPressed));
    m_missingLabel->hide();
    m_pageIndicator = new QLabel(QStringLiteral("Page: -"), m_viewContainer);
    m_pageIndicator->setAlignment(Qt::AlignCenter);
    m_pageIndicator->setFixedSize(88, 28);
    m_pageIndicator->setStyleSheet(QStringLiteral(
        "background-color: %1; color: %2; font-size: 14px; border: 1px solid %3; border-bottom: none;"
        " border-top-left-radius: 8px; border-top-right-radius: 8px; padding: 0px 6px;")
                                       .arg(theme::kBg, onBgText(), theme::kBorder));
    m_viewContainer->installEventFilter(this);
    m_splitter->addWidget(m_viewContainer);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({160, 1000});
    page->addWidget(m_splitter, 1);

    connect(m_strip, &PdfThumbnailStrip::pageActivated, this, [this](int p) { m_view->jumpToPage(p); });
    connect(m_strip, &PdfThumbnailStrip::checkboxToggled, this, [this](int page1, bool checked) {
        QList<int> pages = m_splitPages;
        if (checked && !pages.contains(page1))
            pages << page1;
        else if (!checked)
            pages.removeAll(page1);
        else
            return;
        m_bulkMode.clear();
        for (QWidget *w : std::as_const(m_bulkOptions))
            static_cast<QAbstractButton *>(w)->setChecked(false);
        applySplitSelection(pages, false);
    });
    connect(m_view, &PdfView::currentPageChanged, this, [this](int) { syncPageUi(); });
    connect(m_view, &PdfView::zoomChanged, this, [this](double) { syncZoomUi(); });
    connect(m_view, &PdfView::searchResultsChanged, this, [this] {
        if (m_jumpToFirstResult && m_view->searchResultCount() > 0) {
            m_jumpToFirstResult = false;
            m_view->setCurrentSearchResult(0);
        }
        syncSearchUi();
    });
    connect(m_view, &PdfView::currentSearchResultChanged, this, [this](int) { syncSearchUi(); });
    connect(m_view, &PdfView::pageRotationChanged, this, [this](int p) {
        m_strip->invalidatePage(p);
        emit pendingRotationsChanged();
    });
    qApp->installEventFilter(this);
    clear();
}

PdfPreviewPanel::~PdfPreviewPanel() = default;

void PdfPreviewPanel::buildToolbar(QHBoxLayout *layout)
{
    m_thumbsToggle = new QToolButton;
    m_thumbsToggle->setCheckable(true);
    m_thumbsToggle->setChecked(true);
    m_thumbsToggle->setFixedSize(26, 30);
    m_thumbsToggle->setToolTip(QStringLiteral("Show or hide page thumbnails"));
    m_thumbsToggle->setStyleSheet(QStringLiteral("QToolButton { background: transparent; border: none; padding: 0px; }"
                                                 "QToolButton:hover { background: %1; }").arg(theme::kSurface));
    m_thumbsToggle->setIcon(QIcon(theme::trianglePixmap(QStringLiteral("left"), QColor(theme::kText), 9, 11)));
    connect(m_thumbsToggle, &QToolButton::clicked, this, &PdfPreviewPanel::toggleThumbnails);
    layout->addWidget(m_thumbsToggle);

    m_fileLabel = new QLabel(QStringLiteral("No PDF selected"));
    m_fileLabel->setMinimumWidth(60);
    m_fileLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_fileLabel->installEventFilter(this);
    layout->addWidget(m_fileLabel, 1);
    layout->addSpacing(6);

    m_searchInput = new InlineButtonLineEdit;
    m_searchInput->setMinimumWidth(120);
    m_searchInput->setMaximumWidth(248);
    m_searchInput->setPlaceholderText(QStringLiteral("Search"));
    m_searchInput->setToolTip(QStringLiteral("Search in the PDF preview (Press Enter)"));
    m_searchClear = m_searchInput->addButton(true, QString(), QStringLiteral("Clear"));
    m_searchClear->setIcon(theme::clearIcon());
    m_searchTrigger = m_searchInput->addButton(false, QString(), QStringLiteral("Search"), 18);
    m_searchTrigger->setIcon(magnifierIcon());
    m_searchTrigger->setCursor(Qt::PointingHandCursor);
    m_searchPrev = m_searchInput->addButton(false, QStringLiteral("△"), QStringLiteral("Previous result"));
    m_searchNext = m_searchInput->addButton(false, QStringLiteral("▽"), QStringLiteral("Next result"));
    connect(m_searchClear, &QToolButton::clicked, m_searchInput, &QLineEdit::clear);
    connect(m_searchTrigger, &QToolButton::clicked, this, &PdfPreviewPanel::triggerSearch);
    connect(m_searchPrev, &QToolButton::clicked, this, [this] { stepSearch(-1); });
    connect(m_searchNext, &QToolButton::clicked, this, [this] { stepSearch(1); });
    connect(m_searchInput, &QLineEdit::returnPressed, this, &PdfPreviewPanel::triggerSearch);
    connect(m_searchInput, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (text.isEmpty()) {
            m_activeQuery.clear();
            m_view->setSearchString(QString());
        }
        syncSearchUi();
    });
    m_searchInput->installEventFilter(this);
    layout->addWidget(m_searchInput);

    m_searchCount = new QLabel(QStringLiteral("0/0"));
    m_searchCount->setStyleSheet(QStringLiteral("color: %1; padding: 0px 3px;").arg(onBgText()));
    m_searchCount->setFixedWidth(80);
    m_searchCount->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_searchCount);

    m_zoomInput = new InlineButtonLineEdit;
    m_zoomInput->setFixedWidth(112);
    m_zoomInput->setAlignment(Qt::AlignCenter);
    m_zoomInput->setText(QStringLiteral("100%"));
    m_zoomOut = m_zoomInput->addButton(true, QStringLiteral("−"), QStringLiteral("Zoom out"), 18);
    m_zoomIn = m_zoomInput->addButton(false, QStringLiteral("+"), QStringLiteral("Zoom in"), 18);
    connect(m_zoomOut, &QToolButton::clicked, this, [this] {
        m_view->setFitOnResize(false);
        m_view->setZoom(m_view->zoom() / 1.2);
    });
    connect(m_zoomIn, &QToolButton::clicked, this, [this] {
        m_view->setFitOnResize(false);
        m_view->setZoom(m_view->zoom() * 1.2);
    });
    connect(m_zoomInput, &QLineEdit::returnPressed, this, &PdfPreviewPanel::applyZoomInput);
    layout->addWidget(m_zoomInput);

    m_fitButton = new QPushButton(QStringLiteral("Fit"));
    m_fitButton->setFixedWidth(54);
    m_fitButton->setToolTip(QStringLiteral("Fit page to view"));
    connect(m_fitButton, &QPushButton::clicked, this, [this] {
        m_view->setFitOnResize(true);
        m_view->zoomToFit();
    });
    layout->addWidget(m_fitButton);

    m_rotateButton = new QPushButton(QStringLiteral("Rotate"));
    m_rotateButton->setFixedWidth(72);
    m_rotateButton->setToolTip(QStringLiteral("Rotate current page 90° clockwise"));
    connect(m_rotateButton, &QPushButton::clicked, this, [this] {
        if (m_view->isLoaded())
            m_view->rotatePage(m_view->currentPage(), 1);
    });
    layout->addWidget(m_rotateButton);

    m_pageInput = new QLineEdit;
    m_pageInput->setFixedWidth(52);
    m_pageInput->setAlignment(Qt::AlignCenter);
    m_pageInput->setText(QStringLiteral("1"));
    m_pageInput->setStyleSheet(theme::lineEditStyle());
    connect(m_pageInput, &QLineEdit::returnPressed, this, &PdfPreviewPanel::jumpToEnteredPage);
    layout->addWidget(m_pageInput);

    m_pageCountLabel = new QLabel(QStringLiteral("/ 0"));
    m_pageCountLabel->setStyleSheet(QStringLiteral("color: %1; min-width: 40px;").arg(onBgText()));
    layout->addWidget(m_pageCountLabel);
}

QList<QWidget *> PdfPreviewPanel::navigationWidgets() const
{
    return {m_thumbsToggle, m_searchClear, m_searchInput, m_searchTrigger, m_searchPrev, m_searchNext,
            m_zoomOut, m_zoomInput, m_zoomIn, m_fitButton, m_rotateButton, m_pageInput};
}

void PdfPreviewPanel::focusSearch()
{
    m_searchInput->setFocus(Qt::ShortcutFocusReason);
    m_searchInput->selectAll();
}

QString PdfPreviewPanel::path() const { return m_view->path(); }
int PdfPreviewPanel::pageCount() const { return m_view->pageCount(); }

bool PdfPreviewPanel::showPdf(const QString &path)
{
    const QList<int> previous = m_splitPages;
    m_missingLabel->hide();
    m_fileName = QFileInfo(path).fileName();
    m_splitPages.clear();
    m_bulkMode.clear();
    for (QWidget *w : std::as_const(m_bulkOptions))
        static_cast<QAbstractButton *>(w)->setChecked(false);
    m_activeQuery.clear();
    m_jumpToFirstResult = false;
    {
        QSignalBlocker block(m_searchInput);
        m_searchInput->clear();
    }
    const bool ok = m_view->load(path);
    m_strip->reset();
    if (ok) {
        m_view->setFitOnResize(true);
        m_view->zoomToFit();
        m_view->jumpToPage(0);
        m_strip->setCurrentPage(0);
    } else {
        setMissingMessage(QStringLiteral("This PDF could not be opened."));
    }
    m_fileLabel->setToolTip(m_fileName);
    m_fileLabel->setText(m_fileLabel->fontMetrics().elidedText(m_fileName, Qt::ElideMiddle, qMax(40, m_fileLabel->width())));
    m_pageCountLabel->setText(QStringLiteral("/ %1").arg(m_view->pageCount()));
    m_rotateButton->setEnabled(ok);
    syncPageUi();
    syncZoomUi();
    syncSearchUi();
    if (!previous.isEmpty())
        emit splitSelectionChanged({}, previous, false);
    return ok;
}

void PdfPreviewPanel::clear()
{
    m_view->closeDocument();
    m_strip->reset();
    m_splitPages.clear();
    m_fileName.clear();
    m_fileLabel->setText(QStringLiteral("No PDF selected"));
    m_fileLabel->setToolTip(QString());
    m_pageCountLabel->setText(QStringLiteral("/ 0"));
    m_pageInput->setText(QStringLiteral("1"));
    m_pageIndicator->setText(QStringLiteral("Page: -"));
    m_rotateButton->setEnabled(false);
    syncSearchUi();
}

void PdfPreviewPanel::release()
{
    const QString name = m_fileName;
    m_view->closeDocument();
    m_strip->reset();
    m_fileName = name;
}

void PdfPreviewPanel::setMissingMessage(const QString &text)
{
    m_missingLabel->setText(text);
    m_missingLabel->setGeometry(m_viewContainer->rect());
    m_missingLabel->show();
    m_missingLabel->raise();
}

void PdfPreviewPanel::setSplitSelectedPages(const QList<int> &pages1Based)
{
    m_splitPages = pages1Based;
    m_strip->setSplitOrder(m_splitPages);
}

void PdfPreviewPanel::applySplitSelection(const QList<int> &pages, bool bulk)
{
    QList<int> normalized;
    for (int page : pages)
        if (page >= 1 && page <= m_view->pageCount() && !normalized.contains(page))
            normalized << page;
    const QList<int> previous = m_splitPages;
    m_splitPages = normalized;
    m_strip->setSplitOrder(m_splitPages);
    emit splitSelectionChanged(m_splitPages, previous, bulk);
}

void PdfPreviewPanel::onBulkToggled(const QString &mode, bool checked)
{
    for (QWidget *w : std::as_const(m_bulkOptions))
        static_cast<QAbstractButton *>(w)->setChecked(checked && w->property("mode").toString() == mode);
    if (!checked) {
        m_bulkMode.clear();
        applySplitSelection({}, true);
        return;
    }
    m_bulkMode = mode;
    QList<int> pages;
    for (int page = 1; page <= m_view->pageCount(); ++page) {
        if (mode == QLatin1String("all") || (mode == QLatin1String("odd") && page % 2 == 1)
            || (mode == QLatin1String("even") && page % 2 == 0))
            pages << page;
    }
    applySplitSelection(pages, true);
}

bool PdfPreviewPanel::hasPendingRotations() const { return !m_view->rotations().isEmpty(); }
QHash<int, int> PdfPreviewPanel::pendingRotations() const { return m_view->rotations(); }
void PdfPreviewPanel::discardRotations() { m_view->clearRotations(); }

void PdfPreviewPanel::triggerSearch()
{
    m_view->clearSelection();
    const QString text = m_searchInput->text();
    if (text.isEmpty()) {
        m_activeQuery.clear();
        m_view->setSearchString(QString());
        syncSearchUi();
        return;
    }
    if (m_activeQuery != text) {
        m_activeQuery = text;
        m_jumpToFirstResult = true;
        m_view->setSearchString(text);
        if (m_view->searchResultCount() > 0) {
            m_jumpToFirstResult = false;
            m_view->setCurrentSearchResult(0);
        }
    } else {
        stepSearch(1);
    }
    syncSearchUi();
}

void PdfPreviewPanel::stepSearch(int step)
{
    if (m_view->searchResultCount() <= 0)
        return;
    const int current = m_view->currentSearchResult();
    m_view->setCurrentSearchResult(current < 0 ? (step > 0 ? 0 : -1) : current + step);
}

void PdfPreviewPanel::syncSearchUi()
{
    const int count = m_view->searchResultCount();
    const int current = m_view->currentSearchResult();
    m_searchCount->setText(QStringLiteral("%1/%2").arg(count > 0 ? qMax(0, current) + (current >= 0 ? 1 : 0) : 0).arg(count));
    m_searchPrev->setEnabled(count > 0);
    m_searchNext->setEnabled(count > 0);
    m_searchClear->setVisible(true);
}

void PdfPreviewPanel::syncZoomUi()
{
    if (!m_zoomInput->hasFocus() || !m_zoomInput->isModified())
        m_zoomInput->setText(QStringLiteral("%1%").arg(qRound(m_view->zoom() * 100.0)));
}

void PdfPreviewPanel::syncPageUi()
{
    const bool loaded = m_view->isLoaded();
    const int page = m_view->currentPage();
    m_pageInput->setText(QString::number(loaded ? page + 1 : 1));
    m_pageIndicator->setText(loaded ? QStringLiteral("Page: %1").arg(page + 1) : QStringLiteral("Page: -"));
    m_pageIndicator->setVisible(loaded);
    m_strip->setCurrentPage(loaded ? page : -1);
    positionPageIndicator();
}

void PdfPreviewPanel::positionPageIndicator()
{
    m_pageIndicator->move((m_viewContainer->width() - m_pageIndicator->width()) / 2,
                          m_viewContainer->height() - m_pageIndicator->height());
    m_pageIndicator->raise();
}

void PdfPreviewPanel::applyZoomInput()
{
    static const QRegularExpression number(QStringLiteral(R"((\d+(?:[.,]\d+)?))"));
    const auto m = number.match(m_zoomInput->text());
    if (m.hasMatch()) {
        const double percent = m.captured(1).replace(QLatin1Char(','), QLatin1Char('.')).toDouble();
        if (percent > 0) {
            m_view->setFitOnResize(false);
            m_view->setZoom(percent / 100.0);
        }
    }
    m_zoomInput->setModified(false);
    syncZoomUi();
    m_view->setFocus();
}

void PdfPreviewPanel::jumpToEnteredPage()
{
    bool ok = false;
    const int page = m_pageInput->text().trimmed().toInt(&ok);
    if (ok && m_view->pageCount() > 0)
        m_view->jumpToPage(qBound(1, page, m_view->pageCount()) - 1);
    syncPageUi();
}

void PdfPreviewPanel::toggleThumbnails()
{
    const bool show = m_thumbsToggle->isChecked();
    m_thumbsPanel->setVisible(show);
    m_thumbsToggle->setIcon(QIcon(theme::trianglePixmap(show ? QStringLiteral("left") : QStringLiteral("right"),
                                                        QColor(theme::kText), 9, 11)));
}

void PdfPreviewPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    positionPageIndicator();
}

bool PdfPreviewPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_viewContainer && event->type() == QEvent::Resize) {
        positionPageIndicator();
        if (m_missingLabel->isVisible())
            m_missingLabel->setGeometry(m_viewContainer->rect());
    } else if (watched == m_fileLabel && event->type() == QEvent::Resize) {
        m_fileLabel->setText(m_fileName.isEmpty()
                                 ? QStringLiteral("No PDF selected")
                                 : m_fileLabel->fontMetrics().elidedText(m_fileName, Qt::ElideMiddle, qMax(40, m_fileLabel->width())));
    } else if (watched == m_searchInput && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->modifiers() == Qt::NoModifier && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)) {
            stepSearch(key->key() == Qt::Key_Up ? -1 : 1);
            return true;
        }
    } else if (event->type() == QEvent::MouseButtonPress && !m_decisionPending && hasPendingRotations()) {
        // Gedrehte Seiten sind nur Vorschau: der erste Klick außerhalb verlangt eine Entscheidung.
        auto *w = qobject_cast<QWidget *>(watched);
        if (w && w->window() == window() && w != this && !isAncestorOf(w)) {
            m_decisionPending = true;
            emit rotationDecisionNeeded();
            m_decisionPending = false;
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace jv
