// Eigene PDF-Ansicht: fortlaufende Seiten, Zoom, Textauswahl, Suchtreffer und
// Dreh-Vorschau werden direkt gezeichnet – ohne Overlay über einer fremden Ansicht.
#pragma once

#include <QAbstractScrollArea>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPointer>
#include <QTimer>

class QPdfSearchModel;

namespace jv {

class PdfView : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit PdfView(QWidget *parent = nullptr);
    ~PdfView() override;

    bool load(const QString &path);
    void closeDocument();
    bool isLoaded() const;
    QString path() const { return m_path; }
    QPdfDocument *document() const { return m_doc; }
    int pageCount() const;

    int currentPage() const { return m_currentPage; }        // 0-basiert
    void jumpToPage(int page, qreal offsetInPagePoints = 0); // Seite an den oberen Rand holen

    double zoom() const { return m_zoom; }                   // 1.0 = 100 %
    void setZoom(double zoom);
    double fitFactor(int page = -1) const;                   // ganze Seite sichtbar
    void zoomToFit();
    void setFitOnResize(bool on) { m_fitOnResize = on; }     // Fit bei Größenänderung halten

    // Dreh-Vorschau in Vierteldrehungen im Uhrzeigersinn; die Datei bleibt unberührt.
    void rotatePage(int page, int quarterTurns = 1);
    int pageRotation(int page) const { return m_rotations.value(page, 0); }
    QHash<int, int> rotations() const { return m_rotations; }
    void clearRotations();

    void setSearchString(const QString &text);
    QString searchString() const;
    int searchResultCount() const;
    int currentSearchResult() const { return m_currentResult; }
    void setCurrentSearchResult(int index);

    bool hasSelection() const { return !m_selection.isEmpty(); }
    QString selectedText() const;
    void clearSelection();
    void copySelection();

    QImage renderThumbnail(int page, const QSize &bounds) const;

signals:
    void documentChanged();
    void currentPageChanged(int page);
    void zoomChanged(double zoom);
    void searchResultsChanged();
    void currentSearchResultChanged(int index);
    void pageRotationChanged(int page);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    struct PageSlot {
        QRectF rect;        // Lage im Dokument-Koordinatensystem (Pixel)
        QSizeF pointSize;   // ungedrehte Seitengröße in Punkt
    };
    struct RenderedPage {
        QImage image;
        QRect clip;         // gerenderter Ausschnitt der Seite in Gerätepixeln (leer = ganze Seite)
        QSize fullSize;     // Seitengröße in Gerätepixeln, für die gerendert wurde
        int rotation = 0;
    };
    struct TextPos {
        int page = -1;
        QPointF point;      // Seitenkoordinaten in Punkt, ungedreht
        bool valid() const { return page >= 0; }
    };

    double pixelsPerPoint() const;
    void relayout(bool keepAnchor = true);
    void updateScrollBars();
    void updateCurrentPage();
    QPoint scrollOffset() const;
    QRectF pageRectInViewport(int page) const;
    int pageAt(const QPointF &viewportPos, bool nearest) const;
    QPointF toPagePoint(int page, const QPointF &viewportPos) const;
    QTransform pageToViewport(int page) const;
    QSizeF rotatedPointSize(int page) const;

    void scheduleRender();
    void renderPending();
    bool ensureRendered(int page, const QRect &visibleDevRect, bool renderNow);
    void trimCache();

    const QList<QRectF> &textLines(int page);
    QPointF snapToText(int page, const QPointF &point);
    TextPos textPosAt(const QPointF &viewportPos, bool nearestPage);
    void updateSelection(const TextPos &anchor, const TextPos &cursor);
    void selectWordAt(const TextPos &pos);
    bool overText(const QPointF &viewportPos);
    void scrollToSearchResult(int index);
    void onSearchModelChanged();

    QPdfDocument *m_doc = nullptr;
#ifdef Q_OS_WIN
    // QPdfDocument::close() lässt eine von load(Pfad) selbst geöffnete Datei offen. Unter Windows
    // ließe sie sich dann weder umbenennen noch löschen, deshalb öffnet und schließt die Ansicht sie selbst.
    QFile m_file;
#endif
    QPdfSearchModel *m_search = nullptr;
    QString m_path;
    QList<PageSlot> m_pages;
    QSizeF m_contentSize;
    double m_zoom = 1.0;
    bool m_fitOnResize = false;
    int m_currentPage = 0;
    QHash<int, int> m_rotations;

    QHash<int, RenderedPage> m_cache;
    QList<int> m_renderQueue;
    QTimer m_renderTimer;
    QTimer m_sharpenTimer;

    QHash<int, QList<QRectF>> m_textLines;
    TextPos m_anchor;
    bool m_dragging = false;
    QHash<int, QPdfSelection> m_selection;   // je Seite
    int m_currentResult = -1;
    QTimer m_autoScrollTimer;
    QPoint m_lastMousePos;
};

} // namespace jv
