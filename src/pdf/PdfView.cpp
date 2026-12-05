#include "PdfView.h"

#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfDocumentRenderOptions>
#include <QPdfLink>
#include <QPdfSearchModel>
#include <QScrollBar>
#include <QWheelEvent>
#include <cmath>

namespace jv {

namespace {
constexpr int kMargin = 12;
constexpr int kSpacing = 12;
constexpr double kMinZoom = 0.05;
constexpr double kMaxZoom = 8.0;
constexpr qint64 kFullPagePixelLimit = 14'000'000;   // darüber wird nur der sichtbare Ausschnitt gerendert

QPdfDocumentRenderOptions::Rotation toRotation(int quarterTurns)
{
    switch (((quarterTurns % 4) + 4) % 4) {
    case 1: return QPdfDocumentRenderOptions::Rotation::Clockwise90;
    case 2: return QPdfDocumentRenderOptions::Rotation::Clockwise180;
    case 3: return QPdfDocumentRenderOptions::Rotation::Clockwise270;
    default: return QPdfDocumentRenderOptions::Rotation::None;
    }
}
} // namespace

PdfView::PdfView(QWidget *parent) : QAbstractScrollArea(parent)
{
    m_doc = new QPdfDocument(this);
    m_search = new QPdfSearchModel(this);
    m_search->setDocument(m_doc);
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setSingleStep(40);
    horizontalScrollBar()->setSingleStep(40);

    m_renderTimer.setSingleShot(true);
    m_renderTimer.setInterval(0);
    connect(&m_renderTimer, &QTimer::timeout, this, &PdfView::renderPending);
    m_sharpenTimer.setSingleShot(true);
    m_sharpenTimer.setInterval(90);
    connect(&m_sharpenTimer, &QTimer::timeout, this, [this] { viewport()->update(); });
    m_autoScrollTimer.setInterval(30);
    connect(&m_autoScrollTimer, &QTimer::timeout, this, [this] {
        if (!m_dragging) {
            m_autoScrollTimer.stop();
            return;
        }
        const int h = viewport()->height();
        int dy = 0;
        if (m_lastMousePos.y() < 0)
            dy = qMax(-60, m_lastMousePos.y() / 2 - 4);
        else if (m_lastMousePos.y() > h)
            dy = qMin(60, (m_lastMousePos.y() - h) / 2 + 4);
        if (dy == 0)
            return;
        verticalScrollBar()->setValue(verticalScrollBar()->value() + dy);
        updateSelection(m_anchor, textPosAt(m_lastMousePos, true));
    });

    auto changed = [this] { onSearchModelChanged(); };
    connect(m_search, &QAbstractItemModel::rowsInserted, this, changed);
    connect(m_search, &QAbstractItemModel::rowsRemoved, this, changed);
    connect(m_search, &QAbstractItemModel::modelReset, this, changed);
}

#ifdef Q_OS_WIN
PdfView::~PdfView()
{
    // Das Dokument liest aus m_file und muss deshalb vor dieser Datei schließen.
    if (m_doc->status() != QPdfDocument::Status::Null)
        m_doc->close();
}
#else
PdfView::~PdfView() = default;
#endif

bool PdfView::isLoaded() const { return m_doc->status() == QPdfDocument::Status::Ready; }
int PdfView::pageCount() const { return isLoaded() ? m_doc->pageCount() : 0; }
double PdfView::pixelsPerPoint() const { return m_zoom * logicalDpiY() / 72.0; }

bool PdfView::load(const QString &path)
{
    closeDocument();
    if (path.isEmpty())
        return false;
#ifdef Q_OS_WIN
    m_file.setFileName(path);
    if (m_file.open(QIODevice::ReadOnly))
        m_doc->load(&m_file);
    const auto err = m_file.isOpen() ? m_doc->error() : QPdfDocument::Error::FileNotFound;
#else
    const auto err = m_doc->load(path);
#endif
    if (err != QPdfDocument::Error::None || !isLoaded()) {
        m_doc->close();
#ifdef Q_OS_WIN
        m_file.close();
#endif
        emit documentChanged();
        return false;
    }
    m_path = path;
    relayout(false);
    verticalScrollBar()->setValue(0);
    horizontalScrollBar()->setValue(horizontalScrollBar()->maximum() / 2);
    updateCurrentPage();
    emit documentChanged();
    emit currentPageChanged(m_currentPage);
    viewport()->update();
    return true;
}

void PdfView::closeDocument()
{
    m_renderTimer.stop();
    m_renderQueue.clear();
    m_cache.clear();
    m_textLines.clear();
    m_selection.clear();
    m_rotations.clear();
    m_anchor = {};
    m_dragging = false;
    m_currentResult = -1;
    m_currentPage = 0;
    m_pages.clear();
    m_contentSize = {};
    m_search->setSearchString(QString());
    if (m_doc->status() != QPdfDocument::Status::Null)
        m_doc->close();
#ifdef Q_OS_WIN
    m_file.close();
#endif
    m_path.clear();
    updateScrollBars();
    viewport()->update();
}

QSizeF PdfView::rotatedPointSize(int page) const
{
    const QSizeF s = m_pages.at(page).pointSize;
    return (pageRotation(page) % 2) ? s.transposed() : s;
}

void PdfView::relayout(bool keepAnchor)
{
    // Anker: der Punkt der Seite, der gerade in der Mitte des Sichtbereichs liegt.
    int anchorPage = -1;
    QPointF anchorRel;
    const QPointF anchorView(viewport()->width() / 2.0, viewport()->height() / 2.0);
    if (keepAnchor && !m_pages.isEmpty()) {
        anchorPage = pageAt(anchorView, true);
        if (anchorPage >= 0) {
            const QRectF r = pageRectInViewport(anchorPage);
            anchorRel = QPointF(r.width() > 0 ? (anchorView.x() - r.x()) / r.width() : 0.5,
                                r.height() > 0 ? (anchorView.y() - r.y()) / r.height() : 0.0);
        }
    }

    const int count = pageCount();
    if (m_pages.size() != count) {
        m_pages.resize(count);
        for (int i = 0; i < count; ++i)
            m_pages[i].pointSize = m_doc->pagePointSize(i);
    }
    const double ppp = pixelsPerPoint();
    double maxWidth = 0;
    for (int i = 0; i < count; ++i)
        maxWidth = qMax(maxWidth, rotatedPointSize(i).width() * ppp);
    const double contentWidth = qMax<double>(maxWidth + 2 * kMargin, viewport()->width());
    double y = kMargin;
    for (int i = 0; i < count; ++i) {
        const QSizeF size = rotatedPointSize(i) * ppp;
        m_pages[i].rect = QRectF(std::round((contentWidth - size.width()) / 2.0), y,
                                 std::round(size.width()), std::round(size.height()));
        y += std::round(size.height()) + kSpacing;
    }
    m_contentSize = QSizeF(contentWidth, count ? y - kSpacing + kMargin : 0);
    updateScrollBars();

    if (anchorPage >= 0 && anchorPage < m_pages.size()) {
        const QRectF r = m_pages.at(anchorPage).rect;
        const QPointF docPoint(r.x() + anchorRel.x() * r.width(), r.y() + anchorRel.y() * r.height());
        horizontalScrollBar()->setValue(int(docPoint.x() - anchorView.x()));
        verticalScrollBar()->setValue(int(docPoint.y() - anchorView.y()));
    }
    updateCurrentPage();
    viewport()->update();
}

void PdfView::updateScrollBars()
{
    const QSize vp = viewport()->size();
    horizontalScrollBar()->setRange(0, qMax(0, int(m_contentSize.width()) - vp.width()));
    horizontalScrollBar()->setPageStep(vp.width());
    verticalScrollBar()->setRange(0, qMax(0, int(m_contentSize.height()) - vp.height()));
    verticalScrollBar()->setPageStep(vp.height());
}

QPoint PdfView::scrollOffset() const
{
    return {horizontalScrollBar()->value(), verticalScrollBar()->value()};
}

QRectF PdfView::pageRectInViewport(int page) const
{
    return m_pages.at(page).rect.translated(-scrollOffset());
}

int PdfView::pageAt(const QPointF &viewportPos, bool nearest) const
{
    const QPointF docPos = viewportPos + scrollOffset();
    int best = -1;
    double bestDist = 1e18;
    for (int i = 0; i < m_pages.size(); ++i) {
        const QRectF &r = m_pages.at(i).rect;
        if (r.contains(docPos))
            return i;
        if (!nearest)
            continue;
        const double dy = docPos.y() < r.top() ? r.top() - docPos.y()
                                               : (docPos.y() > r.bottom() ? docPos.y() - r.bottom() : 0);
        if (dy < bestDist) {
            bestDist = dy;
            best = i;
        }
    }
    return best;
}

QTransform PdfView::pageToViewport(int page) const
{
    const QRectF r = pageRectInViewport(page);
    const QSizeF pt = m_pages.at(page).pointSize;
    const double s = pt.width() > 0 ? ((pageRotation(page) % 2) ? r.width() / pt.height() : r.width() / pt.width()) : 1.0;
    QTransform t;
    t.translate(r.x(), r.y());
    switch (pageRotation(page)) {
    case 1: t.translate(pt.height() * s, 0); t.rotate(90); break;
    case 2: t.translate(pt.width() * s, pt.height() * s); t.rotate(180); break;
    case 3: t.translate(0, pt.width() * s); t.rotate(270); break;
    default: break;
    }
    t.scale(s, s);
    return t;
}

QPointF PdfView::toPagePoint(int page, const QPointF &viewportPos) const
{
    return pageToViewport(page).inverted().map(viewportPos);
}

void PdfView::updateCurrentPage()
{
    if (m_pages.isEmpty())
        return;
    const QRectF view(scrollOffset(), QSizeF(viewport()->size()));
    int best = m_currentPage;
    double bestArea = -1;
    for (int i = 0; i < m_pages.size(); ++i) {
        const QRectF vis = m_pages.at(i).rect.intersected(view);
        if (vis.isEmpty()) {
            if (bestArea >= 0 && m_pages.at(i).rect.top() > view.bottom())
                break;
            continue;
        }
        // Eine Seite, die oben anliegt und mindestens das halbe Fenster füllt, gewinnt sofort.
        const double area = vis.width() * vis.height();
        if (area > bestArea + 1.0) {
            bestArea = area;
            best = i;
        }
    }
    if (best != m_currentPage) {
        m_currentPage = best;
        emit currentPageChanged(best);
    }
}

void PdfView::jumpToPage(int page, qreal offsetInPagePoints)
{
    if (m_pages.isEmpty())
        return;
    page = qBound(0, page, int(m_pages.size()) - 1);
    const double y = m_pages.at(page).rect.top() - kSpacing / 2.0 + offsetInPagePoints * pixelsPerPoint();
    verticalScrollBar()->setValue(int(y));
    // Am Dokumentende lässt sich die letzte Seite nicht nach oben holen – trotzdem gilt sie als aktuell.
    if (m_currentPage != page) {
        m_currentPage = page;
        emit currentPageChanged(page);
    }
    viewport()->update();
}

void PdfView::setZoom(double zoom)
{
    zoom = qBound(kMinZoom, zoom, kMaxZoom);
    if (qFuzzyCompare(zoom, m_zoom))
        return;
    m_zoom = zoom;
    relayout(true);
    m_sharpenTimer.start();   // während des Zoomens die alte Kachel skaliert zeigen, danach scharf rendern
    emit zoomChanged(m_zoom);
}

double PdfView::fitFactor(int page) const
{
    if (m_pages.isEmpty())
        return 1.0;
    if (page < 0)
        page = m_currentPage;
    page = qBound(0, page, int(m_pages.size()) - 1);
    const QSizeF pt = rotatedPointSize(page);
    const QSize vp = maximumViewportSize();
    const double dpi = logicalDpiY() / 72.0;
    const double wf = (vp.width() - 2 * kMargin) / (pt.width() * dpi);
    const double hf = (vp.height() - 2 * kMargin) / (pt.height() * dpi);
    return qBound(kMinZoom, qMin(wf, hf), kMaxZoom);
}

void PdfView::zoomToFit()
{
    const int page = m_currentPage;
    setZoom(fitFactor(page));
    jumpToPage(page);
}

void PdfView::rotatePage(int page, int quarterTurns)
{
    if (page < 0 || page >= m_pages.size())
        return;
    const int r = (((pageRotation(page) + quarterTurns) % 4) + 4) % 4;
    if (r == 0)
        m_rotations.remove(page);
    else
        m_rotations.insert(page, r);
    m_cache.remove(page);
    m_selection.remove(page);
    relayout(false);
    jumpToPage(page);
    emit pageRotationChanged(page);
}

void PdfView::clearRotations()
{
    if (m_rotations.isEmpty())
        return;
    const int page = m_currentPage;
    const QList<int> pages = m_rotations.keys();
    m_rotations.clear();
    for (int p : pages)
        m_cache.remove(p);
    relayout(false);
    jumpToPage(page);
    for (int p : pages)
        emit pageRotationChanged(p);
}

// ---------------------------------------------------------------- Rendern --

void PdfView::scheduleRender()
{
    if (!m_renderTimer.isActive())
        m_renderTimer.start();
}

bool PdfView::ensureRendered(int page, const QRect &visibleDevRect, bool renderNow)
{
    const qreal dpr = devicePixelRatioF();
    const QRectF pr = m_pages.at(page).rect;
    const QSize full(qMax(1, int(std::round(pr.width() * dpr))), qMax(1, int(std::round(pr.height() * dpr))));
    const int rotation = pageRotation(page);
    auto it = m_cache.constFind(page);
    if (it != m_cache.constEnd() && it->rotation == rotation && it->fullSize == full
        && (it->clip.isEmpty() || it->clip.contains(visibleDevRect)))
        return true;
    if (!renderNow)
        return false;

    QPdfDocumentRenderOptions options;
    options.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    RenderedPage rendered;
    rendered.fullSize = full;
    rendered.rotation = rotation;
    if (qint64(full.width()) * full.height() <= kFullPagePixelLimit) {
        options.setRotation(toRotation(rotation));
        rendered.image = m_doc->render(page, full, options);
    } else {
        // Großer Zoom: nur den sichtbaren Bereich (mit Rand) rendern.
        const QSize pad(int(viewport()->width() * dpr * 0.5), int(viewport()->height() * dpr * 0.5));
        const QRect clip = visibleDevRect.adjusted(-pad.width(), -pad.height(), pad.width(), pad.height())
                               .intersected(QRect(QPoint(0, 0), full));
        if (clip.isEmpty())
            return false;
        // Der Ausschnitt-Renderer kennt keine Drehung: ungedreht rendern, dann das Bild drehen.
        const QSize unrotFull = (rotation % 2) ? full.transposed() : full;
        QRect src = clip;
        switch (rotation) {
        case 1: src = QRect(clip.y(), full.width() - clip.right() - 1, clip.height(), clip.width()); break;
        case 2: src = QRect(full.width() - clip.right() - 1, full.height() - clip.bottom() - 1, clip.width(), clip.height()); break;
        case 3: src = QRect(full.height() - clip.bottom() - 1, clip.x(), clip.height(), clip.width()); break;
        default: break;
        }
        options.setScaledSize(unrotFull);
        options.setScaledClipRect(src);
        QImage img = m_doc->render(page, src.size(), options);
        if (rotation)
            img = img.transformed(QTransform().rotate(90.0 * rotation));
        rendered.image = img;
        rendered.clip = clip;
    }
    if (rendered.image.isNull())
        return false;
    m_cache.insert(page, rendered);
    trimCache();
    return true;
}

void PdfView::trimCache()
{
    qint64 bytes = 0;
    for (const RenderedPage &r : std::as_const(m_cache))
        bytes += r.image.sizeInBytes();
    const qint64 limit = 220LL * 1024 * 1024;
    while ((bytes > limit || m_cache.size() > 14) && m_cache.size() > 1) {
        int farthest = -1, dist = -1;
        for (auto it = m_cache.cbegin(); it != m_cache.cend(); ++it) {
            const int d = qAbs(it.key() - m_currentPage);
            if (d > dist) {
                dist = d;
                farthest = it.key();
            }
        }
        if (farthest < 0 || dist <= 1)
            break;
        bytes -= m_cache.value(farthest).image.sizeInBytes();
        m_cache.remove(farthest);
    }
}

void PdfView::renderPending()
{
    if (m_renderQueue.isEmpty() || !isLoaded())
        return;
    const int page = m_renderQueue.takeFirst();
    if (page >= 0 && page < m_pages.size()) {
        const qreal dpr = devicePixelRatioF();
        const QRectF vis = pageRectInViewport(page).intersected(QRectF(viewport()->rect()));
        if (!vis.isEmpty()) {
            const QRectF local = vis.translated(-pageRectInViewport(page).topLeft());
            const QRect dev = QRectF(local.topLeft() * dpr, local.size() * dpr).toAlignedRect();
            ensureRendered(page, dev, true);
            viewport()->update();
        }
    }
    if (!m_renderQueue.isEmpty())
        m_renderTimer.start();
}

void PdfView::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), QColor(theme::kBg));
    if (m_pages.isEmpty())
        return;
    const qreal dpr = devicePixelRatioF();
    const QRectF view(viewport()->rect());
    const bool settling = m_sharpenTimer.isActive();

    QPdfLink currentLink;
    if (m_currentResult >= 0 && m_currentResult < searchResultCount())
        currentLink = m_search->resultAtIndex(m_currentResult);

    for (int i = 0; i < m_pages.size(); ++i) {
        const QRectF r = pageRectInViewport(i);
        if (r.bottom() < view.top())
            continue;
        if (r.top() > view.bottom())
            break;

        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 40));
        p.drawRect(r.translated(0, 2).adjusted(-1, 0, 1, 1));
        // Weißes Blatt auf hellem Grund: eine feine Kante hält die Seite sichtbar.
        if (theme::isLight())
            p.fillRect(r.adjusted(-1, -1, 1, 1), QColor(theme::kBorder));
        p.fillRect(r, Qt::white);

        const QRectF local = r.intersected(view).translated(-r.topLeft());
        const QRect dev = QRectF(local.topLeft() * dpr, local.size() * dpr).toAlignedRect();
        const bool fresh = ensureRendered(i, dev, false);
        auto it = m_cache.constFind(i);
        if (it != m_cache.constEnd() && it->rotation == pageRotation(i) && !it->image.isNull()) {
            QRectF target = r;
            if (!it->clip.isEmpty()) {
                const double sx = r.width() / it->fullSize.width(), sy = r.height() / it->fullSize.height();
                target = QRectF(r.x() + it->clip.x() * sx, r.y() + it->clip.y() * sy,
                                it->clip.width() * sx, it->clip.height() * sy);
            }
            p.setRenderHint(QPainter::SmoothPixmapTransform, !fresh);
            p.drawImage(target, it->image);
        }
        if (!fresh && !settling && !m_renderQueue.contains(i)) {
            m_renderQueue.append(i);
            scheduleRender();
        }

        p.setRenderHint(QPainter::Antialiasing, true);
        const QTransform t = pageToViewport(i);
        if (!searchString().isEmpty()) {
            for (const QPdfLink &link : m_search->resultsOnPage(i)) {
                const bool current = currentLink.isValid() && link.page() == currentLink.page()
                                     && link.rectangles() == currentLink.rectangles();
                p.setPen(current ? QPen(QColor(0xd3, 0x54, 0x00), 1.5) : Qt::NoPen);
                p.setBrush(current ? QColor(243, 156, 18, 150) : QColor(241, 196, 15, 110));
                for (const QRectF &rect : link.rectangles())
                    p.drawPolygon(t.map(QPolygonF(rect.adjusted(-0.5, -0.5, 0.5, 0.5))));
            }
        }
        auto sel = m_selection.constFind(i);
        if (sel != m_selection.constEnd()) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(61, 174, 233, 105));
            for (const QPolygonF &poly : sel->bounds())
                p.drawPolygon(t.map(poly));
        }
        p.setRenderHint(QPainter::Antialiasing, false);
    }
}

void PdfView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    if (m_fitOnResize && !m_pages.isEmpty()) {
        const int page = m_currentPage;
        m_zoom = fitFactor(page);
        relayout(false);
        jumpToPage(page);
        emit zoomChanged(m_zoom);
    } else {
        relayout(true);
    }
}

void PdfView::scrollContentsBy(int, int)
{
    updateCurrentPage();
    viewport()->update();
}

void PdfView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() == Qt::ControlModifier) {
        const int delta = event->angleDelta().y() ? event->angleDelta().y() : event->pixelDelta().y();
        if (delta != 0) {
            m_fitOnResize = false;
            setZoom(m_zoom * (delta > 0 ? 1.1 : 1.0 / 1.1));
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

// ------------------------------------------------------------ Textauswahl --

const QList<QRectF> &PdfView::textLines(int page)
{
    auto it = m_textLines.constFind(page);
    if (it != m_textLines.constEnd())
        return *it;
    QList<QRectF> lines;
    const QPdfSelection all = m_doc->getAllText(page);
    for (const QPolygonF &poly : all.bounds()) {
        const QRectF r = poly.boundingRect();
        if (r.width() > 0.2 && r.height() > 0.2)
            lines << r;
    }
    return *m_textLines.insert(page, lines);
}

// Legt einen Punkt auf die nächstgelegene Textzeile, damit die Auswahl auch
// beim Ziehen über Ränder und Zeilenzwischenräume nicht abreißt.
QPointF PdfView::snapToText(int page, const QPointF &point)
{
    const QList<QRectF> &lines = textLines(page);
    if (lines.isEmpty())
        return point;
    int best = -1;
    double bestScore = 1e18;
    for (int i = 0; i < lines.size(); ++i) {
        const QRectF &r = lines.at(i);
        const double dy = point.y() < r.top() ? r.top() - point.y()
                                              : (point.y() > r.bottom() ? point.y() - r.bottom() : 0);
        const double dx = point.x() < r.left() ? r.left() - point.x()
                                               : (point.x() > r.right() ? point.x() - r.right() : 0);
        const double score = dy * 1000.0 + dx;
        if (score < bestScore) {
            bestScore = score;
            best = i;
        }
    }
    const QRectF &r = lines.at(best);
    const double inset = qMin(1.0, r.width() / 4.0);
    return {qBound(r.left() + inset, point.x(), r.right() - inset), r.center().y()};
}

PdfView::TextPos PdfView::textPosAt(const QPointF &viewportPos, bool nearestPage)
{
    TextPos pos;
    pos.page = pageAt(viewportPos, nearestPage);
    if (pos.page >= 0)
        pos.point = toPagePoint(pos.page, viewportPos);
    return pos;
}

bool PdfView::overText(const QPointF &viewportPos)
{
    const int page = pageAt(viewportPos, false);
    if (page < 0)
        return false;
    const QPointF pt = toPagePoint(page, viewportPos);
    for (const QRectF &r : textLines(page))
        if (r.adjusted(-3, -3, 3, 3).contains(pt))
            return true;
    return false;
}

void PdfView::updateSelection(const TextPos &anchor, const TextPos &cursor)
{
    m_selection.clear();
    if (!anchor.valid() || !cursor.valid() || !isLoaded()) {
        viewport()->update();
        return;
    }
    TextPos a = anchor, b = cursor;
    if (a.page > b.page)
        std::swap(a, b);
    if (a.page == b.page) {
        const QPdfSelection sel = m_doc->getSelection(a.page, snapToText(a.page, a.point), snapToText(b.page, b.point));
        if (sel.isValid())
            m_selection.insert(a.page, sel);
    } else {
        const QList<QRectF> &first = textLines(a.page);
        if (!first.isEmpty()) {
            const QRectF last = first.last();
            const QPdfSelection sel = m_doc->getSelection(a.page, snapToText(a.page, a.point),
                                                          QPointF(last.right() - 0.5, last.center().y()));
            if (sel.isValid())
                m_selection.insert(a.page, sel);
        }
        for (int page = a.page + 1; page < b.page; ++page) {
            const QPdfSelection sel = m_doc->getAllText(page);
            if (sel.isValid())
                m_selection.insert(page, sel);
        }
        const QList<QRectF> &lastLines = textLines(b.page);
        if (!lastLines.isEmpty()) {
            const QRectF head = lastLines.first();
            const QPdfSelection sel = m_doc->getSelection(b.page, QPointF(head.left() + 0.5, head.center().y()),
                                                          snapToText(b.page, b.point));
            if (sel.isValid())
                m_selection.insert(b.page, sel);
        }
    }
    viewport()->update();
}

void PdfView::selectWordAt(const TextPos &pos)
{
    if (!pos.valid())
        return;
    const QList<QRectF> &lines = textLines(pos.page);
    QRectF line;
    for (const QRectF &r : lines) {
        if (r.adjusted(-3, -3, 3, 3).contains(pos.point)) {
            line = r;
            break;
        }
    }
    if (line.isNull())
        return;
    // Zeichenindex über eine Hilfsauswahl vom Klickpunkt bis zum Zeilenende bestimmen.
    const QPointF p(qBound(line.left() + 0.5, pos.point.x(), line.right() - 0.5), line.center().y());
    const QPdfSelection probe = m_doc->getSelection(pos.page, p, QPointF(line.right() - 0.3, line.center().y()));
    const QString text = m_doc->getAllText(pos.page).text();
    int index = probe.isValid() ? probe.startIndex() : -1;
    if (index < 0 || index >= text.size())
        return;
    auto isWord = [&](int i) { return text.at(i).isLetterOrNumber() || text.at(i) == QLatin1Char('_'); };
    if (!isWord(index))
        return;
    int start = index, end = index;
    while (start > 0 && isWord(start - 1))
        --start;
    while (end + 1 < text.size() && isWord(end + 1))
        ++end;
    const QPdfSelection word = m_doc->getSelectionAtIndex(pos.page, start, end - start + 1);
    m_selection.clear();
    if (word.isValid())
        m_selection.insert(pos.page, word);
    viewport()->update();
}

QString PdfView::selectedText() const
{
    QList<int> pages = m_selection.keys();
    std::sort(pages.begin(), pages.end());
    QStringList parts;
    for (int page : pages)
        parts << m_selection.constFind(page)->text();
    return parts.join(QLatin1Char('\n'));
}

void PdfView::clearSelection()
{
    if (m_selection.isEmpty())
        return;
    m_selection.clear();
    viewport()->update();
}

void PdfView::copySelection()
{
    const QString text = selectedText();
    if (!text.isEmpty())
        QApplication::clipboard()->setText(text);
}

void PdfView::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    if (event->button() == Qt::LeftButton && isLoaded()) {
        m_anchor = textPosAt(event->position(), true);
        m_dragging = m_anchor.valid();
        m_lastMousePos = event->position().toPoint();
        clearSelection();
        event->accept();
        return;
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void PdfView::mouseMoveEvent(QMouseEvent *event)
{
    m_lastMousePos = event->position().toPoint();
    if (m_dragging && (event->buttons() & Qt::LeftButton)) {
        updateSelection(m_anchor, textPosAt(event->position(), true));
        const bool outside = m_lastMousePos.y() < 0 || m_lastMousePos.y() > viewport()->height();
        if (outside && !m_autoScrollTimer.isActive())
            m_autoScrollTimer.start();
        else if (!outside)
            m_autoScrollTimer.stop();
        return;
    }
    viewport()->setCursor(isLoaded() && overText(event->position()) ? Qt::IBeamCursor : Qt::ArrowCursor);
}

void PdfView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_dragging = false;
        m_autoScrollTimer.stop();
    }
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void PdfView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && isLoaded()) {
        m_dragging = false;
        selectWordAt(textPosAt(event->position(), false));
        event->accept();
        return;
    }
    QAbstractScrollArea::mouseDoubleClickEvent(event);
}

void PdfView::keyPressEvent(QKeyEvent *event)
{
    QScrollBar *v = verticalScrollBar();
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
    } else if (event->matches(QKeySequence::SelectAll) && isLoaded()) {
        m_selection.clear();
        for (int page = 0; page < qMin(pageCount(), 400); ++page) {
            const QPdfSelection sel = m_doc->getAllText(page);
            if (sel.isValid())
                m_selection.insert(page, sel);
        }
        viewport()->update();
    } else if (event->key() == Qt::Key_Escape && hasSelection()) {
        clearSelection();
    } else if (event->key() == Qt::Key_PageDown || event->key() == Qt::Key_Space) {
        v->setValue(v->value() + viewport()->height() - 40);
    } else if (event->key() == Qt::Key_PageUp) {
        v->setValue(v->value() - viewport()->height() + 40);
    } else if (event->key() == Qt::Key_Home) {
        v->setValue(0);
    } else if (event->key() == Qt::Key_End) {
        v->setValue(v->maximum());
    } else if (event->key() == Qt::Key_Down) {
        v->setValue(v->value() + v->singleStep());
    } else if (event->key() == Qt::Key_Up) {
        v->setValue(v->value() - v->singleStep());
    } else {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    event->accept();
}

void PdfView::contextMenuEvent(QContextMenuEvent *event)
{
    if (!isLoaded())
        return;
    QMenu menu(this);
    theme::styleMenu(&menu);
    QAction *copy = menu.addAction(QStringLiteral("Copy"), this, &PdfView::copySelection);
    copy->setShortcut(QKeySequence::Copy);
    copy->setEnabled(hasSelection());
    menu.exec(event->globalPos());
}

// ------------------------------------------------------------------ Suche --

void PdfView::setSearchString(const QString &text)
{
    if (m_search->searchString() == text)
        return;
    m_currentResult = -1;
    m_search->setSearchString(text);
    onSearchModelChanged();
}

QString PdfView::searchString() const { return m_search->searchString(); }

int PdfView::searchResultCount() const { return m_search->rowCount(QModelIndex()); }

void PdfView::onSearchModelChanged()
{
    if (m_currentResult >= searchResultCount())
        m_currentResult = -1;
    viewport()->update();
    emit searchResultsChanged();
}

void PdfView::setCurrentSearchResult(int index)
{
    const int count = searchResultCount();
    if (count <= 0) {
        m_currentResult = -1;
        return;
    }
    m_currentResult = ((index % count) + count) % count;
    scrollToSearchResult(m_currentResult);
    viewport()->update();
    emit currentSearchResultChanged(m_currentResult);
}

void PdfView::scrollToSearchResult(int index)
{
    const QPdfLink link = m_search->resultAtIndex(index);
    if (!link.isValid() || link.page() < 0 || link.page() >= m_pages.size())
        return;
    QRectF bounds;
    for (const QRectF &r : link.rectangles())
        bounds |= r;
    const QRectF target = pageToViewport(link.page()).mapRect(bounds);
    const QRectF comfort = QRectF(viewport()->rect()).adjusted(20, 40, -20, -60);
    if (comfort.contains(target))
        return;
    verticalScrollBar()->setValue(int(verticalScrollBar()->value() + target.center().y() - viewport()->height() / 3.0));
    if (target.left() < comfort.left() || target.right() > comfort.right())
        horizontalScrollBar()->setValue(int(horizontalScrollBar()->value() + target.center().x() - viewport()->width() / 2.0));
}

QImage PdfView::renderThumbnail(int page, const QSize &bounds) const
{
    if (!isLoaded() || page < 0 || page >= m_pages.size())
        return {};
    const qreal dpr = devicePixelRatioF();
    const QSizeF pt = rotatedPointSize(page);
    const QSize size = pt.scaled(QSizeF(bounds) * dpr, Qt::KeepAspectRatio).toSize().expandedTo(QSize(1, 1));
    QPdfDocumentRenderOptions options;
    options.setRotation(toRotation(pageRotation(page)));
    options.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    QImage rendered = m_doc->render(page, size, options);
    QImage out(rendered.size(), QImage::Format_RGB32);
    out.fill(Qt::white);
    QPainter p(&out);
    p.drawImage(0, 0, rendered);
    p.end();
    out.setDevicePixelRatio(dpr);
    return out;
}

} // namespace jv
