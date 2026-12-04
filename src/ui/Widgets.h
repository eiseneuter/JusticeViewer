// Kleine, in sich geschlossene Widgets und Dialoge der Oberfläche.
#pragma once

#include <QColor>
#include <QDialog>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPixmap>
#include <QPoint>
#include <QPushButton>
#include <QRect>
#include <QStringList>
#include <QTabBar>
#include <QToolButton>
#include <QWidget>

#include <functional>
#include <optional>
#include <utility>
#include <vector>

class QDialogButtonBox;
class QHBoxLayout;
class QMessageBox;
class QTextDocument;
class QTimer;

namespace jv {

// Setzt nur die Beschriftungen "OK"/"Cancel"/"Yes"/"No"; das Aussehen kommt vom globalen Stylesheet.
void applyOkCancelLabels(QDialogButtonBox *box);
void applyOkCancelLabels(QMessageBox *box);

// Suchfeld, das bestätigte Begriffe als Text mit Stecknadel vor der Eingabe zeichnet.
class PinnedSearchLineEdit : public QLineEdit
{
    Q_OBJECT
public:
    explicit PinnedSearchLineEdit(QWidget *parent = nullptr, int maxInstances = 10);

    QString currentTerm() const;
    QStringList pinnedTerms() const;
    QStringList searchTerms() const;
    void setSearchState(const QStringList &pinnedTerms, const QString &currentTerm = QString());
    void setClearButtonPadding(int padding);
    void setPinAllowed(bool allowed);
    void setTrailingDeleteCallback(std::function<bool()> callback);
    // Verdeckt QLineEdit::setPlaceholderText: der Platzhalter erscheint nur ohne Fokus, Text und Pins.
    void setPlaceholderText(const QString &text);

public slots:
    // Verdeckt QLineEdit::clear und entfernt zusätzlich alle Pins.
    void clear();

protected:
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    struct PinTarget {
        QRect rect;
        bool active = false;
        int index = 0;
    };
    struct ActivationAnchor {
        int index = -1;
        int x = 0;
        int shift = 0;
        int textLeft = 0;
    };

    QString activePlaceholderText() const;
    void syncPlaceholderVisibility();
    void onVisualStateChanged();
    void pinCurrentTerm(std::optional<int> anchorX = std::nullopt);
    void unpinToIndex(int index);
    bool canPinCurrent() const;
    int prefixWidth(int count = -1) const;
    void updateVisualLayout();
    void rebuildPinTargets(int contentLeft, int shift, bool showGrayPin, int placeholderWidth, int currentLeft);
    const PinTarget *pinTargetAt(const QPoint &pos) const;

    int m_maxInstances;
    int m_pinBoxWidth = 22;
    int m_pinBoxHeight = 22;
    int m_edgeGap = 5;
    int m_cursorRoom = 7;
    int m_baseLeftMargin = 0;
    QStringList m_pinnedTerms;
    std::vector<PinTarget> m_pinTargets;
    std::optional<std::pair<int, bool>> m_hoveredPin;
    QString m_placeholderSource;
    std::optional<ActivationAnchor> m_activationAnchor;
    bool m_pinAllowed = true;
    std::function<bool()> m_trailingDeleteCallback;
};

// Tag-Filterknopf: ziehbar (außer "Untagged"), Menü rechtsbündig unter dem Pfeil.
class DraggableTagFilterButton : public QToolButton
{
    Q_OBJECT
public:
    explicit DraggableTagFilterButton(const QString &text, QWidget *parent = nullptr);

public slots:
    // Verdeckt QToolButton::showMenu.
    void showMenu();

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void popupMenuAlignedToDropdown();

    std::optional<QPoint> m_dragStartPos;
};

// Leiste der Tag-Knöpfe; nimmt das Umsortieren per Drag & Drop an.
class TagButtonsContainer : public QWidget
{
    Q_OBJECT
public:
    explicit TagButtonsContainer(QWidget *parent = nullptr);

signals:
    void reorderRequested(const QString &tag, int targetIndex);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QList<DraggableTagFilterButton *> tagButtons() const;
    QList<DraggableTagFilterButton *> movableButtons() const;
    int targetIndexFromPos(const QPoint &pos) const;
    int indicatorXForIndex(int index) const;
    void updateDropIndicator(const QPoint &pos);
    void clearDropIndicator();
    bool isSupportedDrag(const QDropEvent *event) const;

    std::optional<int> m_dropIndicatorX;
    std::optional<int> m_dropTargetIndex;
};

// "Neuen Tag anlegen": prüft nur die Eingabe, gespeichert wird vom Aufrufer.
class TagManagerDialog : public QDialog
{
    Q_OBJECT
public:
    explicit TagManagerDialog(const QStringList &currentTags, QWidget *parent = nullptr);

    QString newTagName() const;

protected:
    void showEvent(QShowEvent *event) override;

private:
    void addTag();

    QStringList m_tags;
    QString m_newTagName;
    QLineEdit *m_inputTag = nullptr;
    QPushButton *m_btnAdd = nullptr;
    QPushButton *m_btnCancel = nullptr;
};

class RenameTagDialog : public QDialog
{
    Q_OBJECT
public:
    explicit RenameTagDialog(const QString &tagName, QWidget *parent = nullptr);

    QString newTagName() const;

protected:
    void showEvent(QShowEvent *event) override;

private:
    QLineEdit *m_inputTag = nullptr;
    QPushButton *m_btnRename = nullptr;
    QPushButton *m_btnCancel = nullptr;
};

class SetDateDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SetDateDialog(QWidget *parent = nullptr);

    QString date() const;

protected:
    void showEvent(QShowEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void showError(const QString &message);
    void validateInput(const QString &text);

    QLineEdit *m_dateInput = nullptr;
    QLabel *m_errorLabel = nullptr;
    QTimer *m_errorTimer = nullptr;
    QPushButton *m_okButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
};

class TagChipWidget : public QFrame
{
    Q_OBJECT
public:
    explicit TagChipWidget(const QString &text, QWidget *parent = nullptr);

    QString text() const;

signals:
    void removeRequested();

private:
    QLabel *m_label = nullptr;
    QPushButton *m_btnRemove = nullptr;
};

// Ablagefläche für Tag-Knöpfe; zeigt die Tags des aktiven Dokuments als Chips.
class TagDropArea : public QWidget
{
    Q_OBJECT
public:
    explicit TagDropArea(QWidget *parent = nullptr);

    QStringList tags() const;
    void setTags(const QStringList &tags);
    void addTag(const QString &tag, bool emitChange = true);
    void removeTag(const QString &tag);
    void addToolWidget(QWidget *widget);
    void setActiveOrigPath(const QString &path);
    QString activeOrigPath() const;
    void showErrorMessage();
    void hideError();
    QString missingTextMessage() const;

signals:
    void tagsChanged(const QStringList &tags);
    void focusRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void setDragActive(bool active);

    QStringList m_tags;
    QString m_activeOrigPath;
    bool m_showError = false;
    bool m_dragActive = false;
    QTimer *m_errorTimer = nullptr;
    QHBoxLayout *m_mainLayout = nullptr;
    QWidget *m_tagsContainer = nullptr;
    QHBoxLayout *m_tagsLayout = nullptr;
    QWidget *m_toolsContainer = nullptr;
    QHBoxLayout *m_toolsLayout = nullptr;
};

// Knopf mit fettem Haupttext und normal gesetztem Zusatz.
class MixedWeightButton : public QPushButton
{
    Q_OBJECT
public:
    explicit MixedWeightButton(const QString &boldText = QString(), const QString &suffixText = QString(),
                               QWidget *parent = nullptr);

    void setMixedText(const QString &boldText, const QString &suffixText = QString());
    QSize sizeHint() const override;

protected:
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void updateDocument();

    QString m_boldText;
    QString m_suffixText;
    QTextDocument *m_doc = nullptr;
};

class CoffeeDonateIconWidget : public QWidget
{
    Q_OBJECT
public:
    explicit CoffeeDonateIconWidget(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
};

class CoffeeDonateWidget : public QWidget
{
    Q_OBJECT
public:
    explicit CoffeeDonateWidget(QWidget *parent = nullptr);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    void relayout();

    CoffeeDonateIconWidget *m_iconWidget = nullptr;
    QLabel *m_label = nullptr;
    int m_leftIconOverhang = 11;
    int m_rightMargin = 3;
    int m_textOverlapPx = 18;
    int m_iconTop = 0;
    int m_labelTop = 0;
};

// Umschaltknopf mit gezeichnetem Auge (offen / geschlossen bei "checked").
class TriangleEyeButton : public QPushButton
{
    Q_OBJECT
public:
    explicit TriangleEyeButton(QWidget *parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
};

// Fläche hinter der Dokumentliste; nimmt nur Dateien von außerhalb der Anwendung an.
class ImportDropZone : public QWidget
{
    Q_OBJECT
public:
    explicit ImportDropZone(QWidget *parent = nullptr);

    void setEmptyHintVisible(bool visible);
    bool isEmptyHintVisible() const;

signals:
    void filesDropped(const QStringList &files);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void setActive(bool active);

    bool m_isActive = false;
    bool m_emptyHintVisible = true;
};

// Bildanzeige, die sich an der umgebenden QScrollArea ausrichtet (Zoomfaktor oder Einpassen).
class ScaledImageLabel : public QLabel
{
    Q_OBJECT
public:
    explicit ScaledImageLabel(QWidget *parent = nullptr);

    // Verdeckt QLabel::setPixmap: merkt sich das Original und zeigt die skalierte Fassung.
    void setPixmap(const QPixmap &pixmap);
    void setScaleFactor(double factor);
    void setFitToView(bool enabled);
    void updateScaled();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    QPixmap m_originalPixmap;
    double m_scaleFactor = 1.0;
    bool m_fitToView = false;
};

// Reiterleiste mit Farbbalken je Reiter, gleich breiten Reitern und Reiterwechsel beim Datei-Ziehen.
class AccentTabBar : public QTabBar
{
    Q_OBJECT
public:
    static constexpr int kWidthAdjustmentPx = 14;

    explicit AccentTabBar(const QList<QColor> &accentColors = {}, int thickness = 5, QWidget *parent = nullptr);

    int keyboardFocusIndex() const;
    void setKeyboardFocusIndex(int index);
    void clearKeyboardFocusIndex();
    void setAccentColors(const QList<QColor> &accentColors);
    void recalculateTabWidths();

protected:
    QSize tabSizeHint(int index) const override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void tabInserted(int index) override;
    void tabRemoved(int index) override;
    void focusInEvent(QFocusEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void clearDragHoverState();
    void scheduleDragHoverActivation(int index);
    void activateDragHoverTab();

    QList<QColor> m_accentColors;
    int m_accentThickness;
    int m_tabWidthOverride = -1;
    int m_keyboardFocusIndex = -1;
    int m_dragHoverIndex = -1;
    QTimer *m_dragHoverTimer = nullptr;
};

// PDF-Seitenvorschau mit Auswahlkästchen links, das die Reihenfolge-Nummer zeigt.
class PdfThumbnailSelectWidget : public QFrame
{
    Q_OBJECT
public:
    explicit PdfThumbnailSelectWidget(int pageNumber, QWidget *parent = nullptr);

    int pageNumber() const;
    QLabel *imageLabel() const;
    QLabel *pageLabel() const;
    std::optional<int> splitOrderBadge() const;
    void setSplitOrderBadge(std::optional<int> order);
    void triggerCheckboxToggle();
    QRect leftInteractionRect() const;

signals:
    void checkboxToggled(int pageNumber, bool checked);
    void activated(int pageNumber);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QRect checkboxRect() const;

    int m_pageNumber;
    std::optional<int> m_splitOrder;
    QLabel *m_imageLabel = nullptr;
    QLabel *m_pageLabel = nullptr;
};

// Kästchen mit Beschriftung darunter für die Sammelauswahl der PDF-Seiten.
class PdfThumbBulkOptionWidget : public QWidget
{
    Q_OBJECT
public:
    explicit PdfThumbBulkOptionWidget(const QString &modeKey, const QString &labelText, QWidget *parent = nullptr);

    QString modeKey() const;
    QString labelText() const;
    bool isChecked() const;
    void setChecked(bool checked);

signals:
    void toggled(const QString &modeKey, bool checked);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QRect checkboxRect() const;

    QString m_modeKey;
    QString m_labelText;
    bool m_checked = false;
};

} // namespace jv
