// PDF-Vorschau: Werkzeugleiste, Miniaturleiste mit Seitenauswahl für den Splitter
// und die eigentliche Ansicht.
#pragma once

#include <QAbstractScrollArea>
#include <QHash>
#include <QImage>
#include <QLineEdit>
#include <QList>
#include <QTimer>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QPushButton;
class QSplitter;
class QToolButton;

namespace jv {

class PdfView;

// Eingabefeld mit eingebetteten Knöpfen links und rechts.
class InlineButtonLineEdit : public QLineEdit
{
    Q_OBJECT
public:
    explicit InlineButtonLineEdit(QWidget *parent = nullptr);
    // Wunschbreite ist die Höchstbreite: das Feld gibt bei Platzmangel nach, statt die Leiste zu sprengen.
    QSize sizeHint() const override
    {
        const QSize hint = QLineEdit::sizeHint();
        return {maximumWidth() < QWIDGETSIZE_MAX ? maximumWidth() : hint.width(), hint.height()};
    }
    QToolButton *addButton(bool left, const QString &text, const QString &tooltip, int width = 16);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void relayout();
    QList<QToolButton *> m_left, m_right;
};

// Miniaturen aller Seiten, selbst gezeichnet und bei Bedarf gerendert.
class PdfThumbnailStrip : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit PdfThumbnailStrip(PdfView *view, QWidget *parent = nullptr);
    void reset();
    void setCurrentPage(int page);
    void setSplitOrder(const QList<int> &pages1Based);
    void invalidatePage(int page);

signals:
    void pageActivated(int page);
    void checkboxToggled(int page1Based, bool checked);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    QRect slotRect(int page) const;
    QRect checkboxRect(const QRect &slot) const;
    QRect imageRect(const QRect &slot) const;
    void updateRange();
    void renderNext();

    PdfView *m_view;
    QHash<int, QImage> m_thumbs;
    QList<int> m_splitOrder;
    int m_current = -1;
    QTimer m_renderTimer;
    bool m_syncing = false;
};

class PdfPreviewPanel : public QWidget
{
    Q_OBJECT
public:
    explicit PdfPreviewPanel(QWidget *parent = nullptr);
    ~PdfPreviewPanel() override;

    PdfView *view() const { return m_view; }
    bool showPdf(const QString &path);
    void clear();
    void release();   // Datei freigeben (vor Umbenennen/Überschreiben), Anzeige leeren
    QString path() const;
    int pageCount() const;
    void setMissingMessage(const QString &text);

    QList<int> splitSelectedPages() const { return m_splitPages; }
    void setSplitSelectedPages(const QList<int> &pages1Based);

    bool hasPendingRotations() const;
    QHash<int, int> pendingRotations() const;   // Seite (0-basiert) -> Vierteldrehungen
    void discardRotations();

    QList<QWidget *> navigationWidgets() const;
    void focusSearch();

signals:
    // previous = Auswahl vor der Änderung; bulk = über all/odd/even ausgelöst
    void splitSelectionChanged(const QList<int> &pages, const QList<int> &previous, bool bulk);
    void pendingRotationsChanged();
    // Klick außerhalb der Vorschau, während gedrehte Seiten noch unbestätigt sind.
    void rotationDecisionNeeded();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void buildToolbar(QHBoxLayout *layout);
    void applySplitSelection(const QList<int> &pages, bool bulk);
    void onBulkToggled(const QString &mode, bool checked);
    void triggerSearch();
    void stepSearch(int step);
    void syncSearchUi();
    void syncZoomUi();
    void syncPageUi();
    void positionPageIndicator();
    void applyZoomInput();
    void jumpToEnteredPage();
    void toggleThumbnails();

    PdfView *m_view = nullptr;
    PdfThumbnailStrip *m_strip = nullptr;
    QSplitter *m_splitter = nullptr;
    QWidget *m_thumbsPanel = nullptr;
    QWidget *m_viewContainer = nullptr;
    QLabel *m_missingLabel = nullptr;
    QToolButton *m_thumbsToggle = nullptr;
    QLabel *m_fileLabel = nullptr;
    InlineButtonLineEdit *m_searchInput = nullptr;
    QToolButton *m_searchPrev = nullptr, *m_searchNext = nullptr, *m_searchTrigger = nullptr, *m_searchClear = nullptr;
    QLabel *m_searchCount = nullptr;
    InlineButtonLineEdit *m_zoomInput = nullptr;
    QToolButton *m_zoomOut = nullptr, *m_zoomIn = nullptr;
    QPushButton *m_fitButton = nullptr, *m_rotateButton = nullptr;
    QLineEdit *m_pageInput = nullptr;
    QLabel *m_pageCountLabel = nullptr;
    QLabel *m_pageIndicator = nullptr;
    QList<QWidget *> m_bulkOptions;
    QString m_bulkMode;
    QList<int> m_splitPages;
    QString m_fileName;
    QString m_activeQuery;
    bool m_jumpToFirstResult = false;
    bool m_decisionPending = false;
};

} // namespace jv
