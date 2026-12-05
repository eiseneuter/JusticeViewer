#include "Widgets.h"

#include "Theme.h"
#include "core/Paths.h"
#include "core/TextFormat.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDialogButtonBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSizePolicy>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionTab>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>

namespace jv {

namespace {

const QString kTagButtonMime = QStringLiteral("application/x-jv-tag-button");
const QString kSearchToolTip = QStringLiteral("Search by filename or content keywords");

// Mischfarbe zwischen zwei Farben (t = Anteil von b).
QColor mixColors(const QColor &a, const QColor &b, double t)
{
    return QColor(qRound(a.red() + (b.red() - a.red()) * t), qRound(a.green() + (b.green() - a.green()) * t),
                  qRound(a.blue() + (b.blue() - a.blue()) * t));
}

// Rahmen leerer Auswahlkästchen auf dem Fensterhintergrund.
QColor checkFrameColor()
{
    return theme::isLight() ? QColor(theme::kMuted) : QColor(0x73, 0x8e, 0xa6);
}

void centerOnParent(QDialog *dialog)
{
    const QWidget *parent = dialog->parentWidget();
    if (!parent)
        return;
    QRect dialogRect = dialog->frameGeometry();
    dialogRect.moveCenter(parent->frameGeometry().center());
    dialog->move(dialogRect.topLeft());
}

template <typename Box>
void setStandardLabels(Box *box)
{
    if (!box)
        return;
    if (auto *b = box->button(Box::Ok))
        b->setText(QStringLiteral("OK"));
    if (auto *b = box->button(Box::Cancel))
        b->setText(QStringLiteral("Cancel"));
    if (auto *b = box->button(Box::Yes))
        b->setText(QStringLiteral("Yes"));
    if (auto *b = box->button(Box::No))
        b->setText(QStringLiteral("No"));
}

// Gemeinsamer Aufbau der beiden Tag-Dialoge: Hinweis oben, darunter Eingabe und Knopfspalte.
void buildTagDialogLayout(QDialog *dialog, QLabel *hint, QLineEdit *input, QPushButton *primary,
                          QPushButton *cancel)
{
    auto *layout = new QVBoxLayout(dialog);
    layout->setSpacing(0);
    hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::kText));
    hint->setMargin(0);
    layout->addWidget(hint);

    auto *inputLayout = new QHBoxLayout;
    inputLayout->setContentsMargins(0, 0, 0, 0);
    inputLayout->setSpacing(8);
    inputLayout->addWidget(input);
    auto *buttonColumn = new QVBoxLayout;
    buttonColumn->setContentsMargins(0, 0, 0, 0);
    buttonColumn->setSpacing(4);
    buttonColumn->addWidget(primary);
    buttonColumn->addWidget(cancel);
    inputLayout->addLayout(buttonColumn);
    inputLayout->setAlignment(input, Qt::AlignTop);
    inputLayout->setAlignment(buttonColumn, Qt::AlignTop);
    layout->addLayout(inputLayout);
}

} // namespace

void applyOkCancelLabels(QDialogButtonBox *box)
{
    setStandardLabels(box);
}

void applyOkCancelLabels(QMessageBox *box)
{
    setStandardLabels(box);
}

// ---------------------------------------------------------------------------
// PinnedSearchLineEdit
// ---------------------------------------------------------------------------

PinnedSearchLineEdit::PinnedSearchLineEdit(QWidget *parent, int maxInstances)
    : QLineEdit(parent), m_maxInstances(qMax(1, maxInstances))
{
    setMouseTracking(true);
    connect(this, &QLineEdit::textChanged, this, [this] { onVisualStateChanged(); });
}

void PinnedSearchLineEdit::clear()
{
    m_pinnedTerms.clear();
    m_activationAnchor.reset();
    QLineEdit::clear();
    updateVisualLayout();
}

QString PinnedSearchLineEdit::currentTerm() const
{
    return QLineEdit::text();
}

QStringList PinnedSearchLineEdit::pinnedTerms() const
{
    return m_pinnedTerms;
}

void PinnedSearchLineEdit::setSearchState(const QStringList &pinnedTerms, const QString &currentTerm)
{
    QStringList normalized;
    for (const QString &term : pinnedTerms) {
        const QString trimmed = term.trimmed();
        if (!trimmed.isEmpty())
            normalized << trimmed;
    }
    const bool blocked = blockSignals(true);
    m_pinnedTerms = normalized;
    m_activationAnchor.reset();
    QLineEdit::setText(currentTerm);
    blockSignals(blocked);
    updateVisualLayout();
}

QStringList PinnedSearchLineEdit::searchTerms() const
{
    QStringList terms;
    for (const QString &term : m_pinnedTerms) {
        if (!term.isEmpty())
            terms << term;
    }
    const QString current = currentTerm();
    if (!current.isEmpty())
        terms << current;
    return terms;
}

void PinnedSearchLineEdit::setClearButtonPadding(int padding)
{
    m_baseLeftMargin = qMax(0, padding);
    updateVisualLayout();
}

void PinnedSearchLineEdit::setPinAllowed(bool allowed)
{
    if (m_pinAllowed != allowed) {
        m_pinAllowed = allowed;
        updateVisualLayout();
    }
}

void PinnedSearchLineEdit::setTrailingDeleteCallback(std::function<bool()> callback)
{
    m_trailingDeleteCallback = std::move(callback);
}

void PinnedSearchLineEdit::setPlaceholderText(const QString &text)
{
    m_placeholderSource = text;
    syncPlaceholderVisibility();
}

QString PinnedSearchLineEdit::activePlaceholderText() const
{
    return (m_pinnedTerms.isEmpty() && !hasFocus() && currentTerm().isEmpty()) ? m_placeholderSource : QString();
}

void PinnedSearchLineEdit::syncPlaceholderVisibility()
{
    const QString desired = activePlaceholderText();
    if (QLineEdit::placeholderText() != desired)
        QLineEdit::setPlaceholderText(desired);
}

void PinnedSearchLineEdit::focusInEvent(QFocusEvent *event)
{
    QLineEdit::focusInEvent(event);
    syncPlaceholderVisibility();
}

void PinnedSearchLineEdit::focusOutEvent(QFocusEvent *event)
{
    QLineEdit::focusOutEvent(event);
    syncPlaceholderVisibility();
}

void PinnedSearchLineEdit::resizeEvent(QResizeEvent *event)
{
    QLineEdit::resizeEvent(event);
    updateVisualLayout();
}

void PinnedSearchLineEdit::onVisualStateChanged()
{
    if (!currentTerm().isEmpty())
        m_activationAnchor.reset();
    updateVisualLayout();
}

bool PinnedSearchLineEdit::canPinCurrent() const
{
    return m_pinAllowed && !currentTerm().isEmpty() && searchTerms().size() < m_maxInstances;
}

// Breite der ersten "count" Pins samt Nadelkästchen (count < 0: alle).
int PinnedSearchLineEdit::prefixWidth(int count) const
{
    const QFontMetrics metrics = fontMetrics();
    const int n = count < 0 ? int(m_pinnedTerms.size()) : qMin(count, int(m_pinnedTerms.size()));
    int width = 0;
    for (int i = 0; i < n; ++i)
        width += metrics.horizontalAdvance(m_pinnedTerms.at(i)) + m_pinBoxWidth;
    return width;
}

void PinnedSearchLineEdit::pinCurrentTerm(std::optional<int> anchorX)
{
    const QString current = currentTerm();
    if (!canPinCurrent())
        return;
    const QFontMetrics metrics = fontMetrics();
    const int leadingCurrentGap = !m_pinnedTerms.isEmpty() ? m_edgeGap : 0;
    const int totalWidth = prefixWidth() + leadingCurrentGap + metrics.horizontalAdvance(current) + m_edgeGap
                           + m_pinBoxWidth;
    const int visualLeft = m_baseLeftMargin;
    const int availableWidth = qMax(0, (width() - m_edgeGap) - visualLeft);
    const int shiftBefore = qMax(0, totalWidth - availableWidth);
    const int textLeft = qMax(m_baseLeftMargin, cursorRect().left() - metrics.horizontalAdvance(current));
    m_pinnedTerms.append(current);
    // Der Anker hält die frisch gesetzte Nadel unter der Maus fest, bis wieder getippt wird.
    if (anchorX)
        m_activationAnchor = ActivationAnchor{int(m_pinnedTerms.size()) - 1, *anchorX, shiftBefore, textLeft};
    QLineEdit::clear();
    updateVisualLayout();
}

void PinnedSearchLineEdit::unpinToIndex(int index)
{
    if (index < 0 || index >= m_pinnedTerms.size())
        return;
    const QString newCurrent = m_pinnedTerms.at(index);
    m_pinnedTerms = m_pinnedTerms.mid(0, index);
    m_activationAnchor.reset();
    QLineEdit::setText(newCurrent);
    setCursorPosition(int(newCurrent.size()));
    updateVisualLayout();
}

void PinnedSearchLineEdit::updateVisualLayout()
{
    const QFontMetrics metrics = fontMetrics();
    const QString current = currentTerm();
    const bool hasCurrent = !current.isEmpty();
    const bool hasPins = !m_pinnedTerms.isEmpty();
    const int prefix = prefixWidth();
    const int currentWidth = metrics.horizontalAdvance(current);
    const bool showGrayPin = canPinCurrent();
    const int leadingCurrentGap = (hasPins && hasCurrent) ? m_edgeGap : 0;
    const int placeholderWidth =
        (!hasCurrent && !hasPins) ? metrics.horizontalAdvance(activePlaceholderText()) : 0;
    const int visualTextWidth = hasCurrent ? currentWidth : placeholderWidth;
    int totalWidth = prefix + leadingCurrentGap + visualTextWidth;
    if (showGrayPin)
        totalWidth += m_edgeGap + m_pinBoxWidth;
    else if (hasPins && !hasCurrent)
        totalWidth += m_cursorRoom;
    const int visualLeft = m_baseLeftMargin;
    const int contentRight = width() - m_edgeGap;
    const int availableWidth = qMax(0, contentRight - visualLeft);
    int shift = qMax(0, totalWidth - availableWidth);
    const bool anchored = !hasCurrent && m_activationAnchor.has_value();
    if (anchored) {
        const int prefixBeforeAnchor = prefixWidth(qMax(0, m_activationAnchor->index));
        shift = qMax(0, visualLeft + prefixBeforeAnchor - m_activationAnchor->textLeft);
    }
    int currentLeftVisual = qMax(visualLeft, visualLeft + prefix + leadingCurrentGap - shift);
    if (hasPins && !hasCurrent) {
        if (m_activationAnchor)
            currentLeftVisual = m_activationAnchor->x + m_pinBoxWidth;
        else
            currentLeftVisual = qMax(currentLeftVisual, visualLeft + prefix + m_edgeGap - shift);
    }
    const int grayLeft = currentLeftVisual + visualTextWidth + (showGrayPin ? m_edgeGap : 0);
    const bool grayAtEdge = showGrayPin && (grayLeft + m_pinBoxWidth > contentRight);
    int rightMargin = m_edgeGap + (grayAtEdge ? m_pinBoxWidth + m_edgeGap : 0);
    if (hasPins && !showGrayPin)
        rightMargin = qMax(rightMargin, m_cursorRoom);
    const int maxCurrentLeft = qMax(m_baseLeftMargin, contentRight - rightMargin - m_cursorRoom - 1);
    int currentLeft = qMin(qMax(m_baseLeftMargin, currentLeftVisual), maxCurrentLeft);
    if (hasPins && !hasCurrent)
        currentLeft = qMin(currentLeft, contentRight - m_cursorRoom - 2);
    setTextMargins(currentLeft, 0, rightMargin, 0);
    rebuildPinTargets(visualLeft, shift, showGrayPin, placeholderWidth, currentLeft);
    update();
}

void PinnedSearchLineEdit::rebuildPinTargets(int contentLeft, int shift, bool showGrayPin, int placeholderWidth,
                                             int currentLeft)
{
    m_pinTargets.clear();
    const QFontMetrics metrics = fontMetrics();
    const int top = qMax(0, (height() - m_pinBoxHeight) / 2);
    const QString current = currentTerm();
    int cursorX = contentLeft - shift;
    for (int pinIndex = 0; pinIndex < m_pinnedTerms.size(); ++pinIndex) {
        int slotLeft = cursorX + metrics.horizontalAdvance(m_pinnedTerms.at(pinIndex));
        if (current.isEmpty() && m_activationAnchor && pinIndex == m_activationAnchor->index)
            slotLeft = m_activationAnchor->x;
        m_pinTargets.push_back({QRect(slotLeft, top, m_pinBoxWidth, m_pinBoxHeight), true, pinIndex});
        cursorX = slotLeft + m_pinBoxWidth;
    }

    if (!showGrayPin)
        return;
    const int visualTextWidth = !current.isEmpty() ? metrics.horizontalAdvance(current) : placeholderWidth;
    int grayLeft = currentLeft + visualTextWidth + m_edgeGap;
    const int contentRight = width() - m_edgeGap;
    if (grayLeft + m_pinBoxWidth > contentRight)
        grayLeft = qMax(contentLeft, contentRight - m_pinBoxWidth);
    m_pinTargets.push_back(
        {QRect(grayLeft, top, m_pinBoxWidth, m_pinBoxHeight), false, int(m_pinnedTerms.size())});
}

const PinnedSearchLineEdit::PinTarget *PinnedSearchLineEdit::pinTargetAt(const QPoint &pos) const
{
    for (auto it = m_pinTargets.rbegin(); it != m_pinTargets.rend(); ++it) {
        if (it->rect.contains(pos))
            return &*it;
    }
    return nullptr;
}

void PinnedSearchLineEdit::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        if (const PinTarget *target = pinTargetAt(event->position().toPoint())) {
            // Kopie, weil das Umstecken die Zielliste neu aufbaut.
            const PinTarget hit = *target;
            if (hit.active)
                unpinToIndex(hit.index);
            else
                pinCurrentTerm(hit.rect.x());
            event->accept();
            return;
        }
    }
    QLineEdit::mousePressEvent(event);
}

void PinnedSearchLineEdit::mouseMoveEvent(QMouseEvent *event)
{
    const PinTarget *target = pinTargetAt(event->position().toPoint());
    std::optional<std::pair<int, bool>> hovered;
    if (target)
        hovered = std::make_pair(target->index, target->active);
    setCursor(target ? Qt::PointingHandCursor : Qt::IBeamCursor);
    if (hovered != m_hoveredPin) {
        m_hoveredPin = hovered;
        if (target)
            setToolTip(target->active ? QStringLiteral("Unpin results") : QStringLiteral("Pin results"));
        else
            setToolTip(kSearchToolTip);
        update();
    }
    QLineEdit::mouseMoveEvent(event);
}

void PinnedSearchLineEdit::leaveEvent(QEvent *event)
{
    m_hoveredPin.reset();
    setCursor(Qt::IBeamCursor);
    setToolTip(kSearchToolTip);
    update();
    QLineEdit::leaveEvent(event);
}

void PinnedSearchLineEdit::keyPressEvent(QKeyEvent *event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && event->modifiers() == Qt::NoModifier && canPinCurrent()) {
        pinCurrentTerm();
        event->accept();
        return;
    }
    const bool ctrlBackspace =
        event->key() == Qt::Key_Backspace && event->modifiers().testFlag(Qt::ControlModifier);
    if (ctrlBackspace && currentTerm().isEmpty()) {
        if (!m_pinnedTerms.isEmpty()) {
            unpinToIndex(int(m_pinnedTerms.size()) - 1);
            event->accept();
            return;
        }
        if (m_trailingDeleteCallback && m_trailingDeleteCallback()) {
            event->accept();
            return;
        }
    }
    QLineEdit::keyPressEvent(event);
}

void PinnedSearchLineEdit::paintEvent(QPaintEvent *event)
{
    QLineEdit::paintEvent(event);
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(palette().color(foregroundRole()));
        const QFontMetrics metrics = fontMetrics();
        const int contentLeft = m_baseLeftMargin;
        const QString current = currentTerm();
        const bool hasCurrent = !current.isEmpty();
        const bool hasPins = !m_pinnedTerms.isEmpty();
        const bool showGrayPin = canPinCurrent();
        const int leadingCurrentGap = (hasPins && hasCurrent) ? m_edgeGap : 0;
        int totalWidth = prefixWidth() + leadingCurrentGap + metrics.horizontalAdvance(current);
        if (showGrayPin)
            totalWidth += m_edgeGap + m_pinBoxWidth;
        else if (hasPins && !hasCurrent)
            totalWidth += m_cursorRoom;
        const int contentRight = width() - m_edgeGap;
        const int availableWidth = qMax(0, contentRight - contentLeft);
        int shift = qMax(0, totalWidth - availableWidth);
        if (!hasCurrent && m_activationAnchor) {
            const int prefixBeforeAnchor = prefixWidth(qMax(0, m_activationAnchor->index));
            shift = qMax(0, contentLeft + prefixBeforeAnchor - m_activationAnchor->textLeft);
        }
        int textX = contentLeft - shift;
        const int textY = (height() + metrics.ascent() - metrics.descent()) / 2;
        for (const QString &term : std::as_const(m_pinnedTerms)) {
            painter.drawText(textX, textY, term);
            textX += metrics.horizontalAdvance(term) + m_pinBoxWidth;
        }
        for (const PinTarget &target : m_pinTargets) {
            const bool hovered = m_hoveredPin && m_hoveredPin->first == target.index
                                 && m_hoveredPin->second == target.active;
            // Hervorhebung unter der Maus: im dunklen Schema heller, auf dem weißen Feld dunkler.
            const bool light = theme::isLight();
            QColor shaftColor(0x8a, 0x94, 0x9a);
            QColor headColor(target.active ? theme::kDangerHover : light ? theme::kMuted : theme::kRaisedPressed);
            if (hovered) {
                shaftColor = light ? shaftColor.darker(125) : shaftColor.lighter(120);
                headColor = light ? headColor.darker(125) : headColor.lighter(120);
            }
            const QRect &rect = target.rect;
            const int topX = rect.center().x() + 2;
            const int topY = rect.y();
            const int bottomY = rect.y() + rect.height() - 1;
            const int bottomX = topX - 4;
            painter.setPen(QPen(shaftColor, 2, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(topX, topY + 5, bottomX, bottomY);
            painter.setPen(Qt::NoPen);
            painter.setBrush(headColor);
            painter.drawEllipse(QRectF(topX - 4, topY + 1, 8, 8));
        }
    }
    syncPlaceholderVisibility();
}

// ---------------------------------------------------------------------------
// DraggableTagFilterButton
// ---------------------------------------------------------------------------

DraggableTagFilterButton::DraggableTagFilterButton(const QString &text, QWidget *parent) : QToolButton(parent)
{
    setText(text);
    setFocusPolicy(Qt::StrongFocus);
}

void DraggableTagFilterButton::mousePressEvent(QMouseEvent *event)
{
    const QPoint pos = event->position().toPoint();
    if (event->button() == Qt::LeftButton && menu() && popupMode() == QToolButton::MenuButtonPopup) {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        const QRect menuRect =
            style()->subControlRect(QStyle::CC_ToolButton, &option, QStyle::SC_ToolButtonMenu, this);
        if (menuRect.contains(pos)) {
            popupMenuAlignedToDropdown();
            event->accept();
            return;
        }
    }
    if (event->button() == Qt::LeftButton)
        m_dragStartPos = pos;
    QToolButton::mousePressEvent(event);
}

void DraggableTagFilterButton::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton) || !m_dragStartPos)
        return;
    if (text() == kUntagged)
        return;
    const QPoint pos = event->position().toPoint();
    if ((pos - *m_dragStartPos).manhattanLength() < QApplication::startDragDistance())
        return;
    auto *drag = new QDrag(this);
    auto *mime = new QMimeData;
    mime->setText(text());
    mime->setData(kTagButtonMime, text().toUtf8());
    drag->setMimeData(mime);
    QPixmap pixmap = grab();
    {
        // Halbtransparentes Abbild des Knopfs als Ziehbild.
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        painter.fillRect(pixmap.rect(), QColor(0, 0, 0, 127));
    }
    drag->setPixmap(pixmap);
    drag->setHotSpot(pos);
    drag->exec(Qt::CopyAction);
}

void DraggableTagFilterButton::popupMenuAlignedToDropdown()
{
    QMenu *m = menu();
    if (!m)
        return;
    m->ensurePolished();
    const int anchorX = width() - m->sizeHint().width() + 5;
    m->popup(mapToGlobal(QPoint(anchorX, height())));
}

void DraggableTagFilterButton::showMenu()
{
    popupMenuAlignedToDropdown();
}

void DraggableTagFilterButton::paintEvent(QPaintEvent *event)
{
    QToolButton::paintEvent(event);
    if (!menu())
        return;
    QColor triangleColor(theme::kText);
    if (property("filter_mode").toString() == QLatin1String("exclude"))
        triangleColor = QColor(Qt::white);
    else if (isChecked())
        triangleColor = QColor(Qt::black);
    QPainter painter(this);
    const QPixmap triangle = theme::trianglePixmap(QStringLiteral("down"), triangleColor, 7, 8);
    const int x = width() - 12;
    const int y = qMax(0, (height() - triangle.height()) / 2);
    painter.drawPixmap(x, y, triangle);
}

// ---------------------------------------------------------------------------
// TagButtonsContainer
// ---------------------------------------------------------------------------

TagButtonsContainer::TagButtonsContainer(QWidget *parent) : QWidget(parent)
{
    setAcceptDrops(true);
}

QList<DraggableTagFilterButton *> TagButtonsContainer::tagButtons() const
{
    QList<DraggableTagFilterButton *> buttons;
    const QLayout *l = layout();
    if (!l)
        return buttons;
    for (int i = 0; i < l->count(); ++i) {
        if (auto *button = qobject_cast<DraggableTagFilterButton *>(l->itemAt(i)->widget()))
            buttons << button;
    }
    std::stable_sort(buttons.begin(), buttons.end(),
                     [](const QWidget *a, const QWidget *b) { return a->x() < b->x(); });
    return buttons;
}

QList<DraggableTagFilterButton *> TagButtonsContainer::movableButtons() const
{
    QList<DraggableTagFilterButton *> buttons;
    const auto all = tagButtons();
    for (DraggableTagFilterButton *button : all) {
        if (button->text() != kUntagged)
            buttons << button;
    }
    return buttons;
}

int TagButtonsContainer::targetIndexFromPos(const QPoint &pos) const
{
    const auto buttons = movableButtons();
    for (int index = 0; index < buttons.size(); ++index) {
        const double midpoint = buttons.at(index)->x() + buttons.at(index)->width() / 2.0;
        if (pos.x() < midpoint)
            return index;
    }
    return int(buttons.size());
}

int TagButtonsContainer::indicatorXForIndex(int index) const
{
    const auto buttons = movableButtons();
    if (buttons.isEmpty())
        return 2;
    index = qBound(0, index, int(buttons.size()));
    if (index <= 0)
        return buttons.first()->x() - 2;
    if (index >= buttons.size())
        return buttons.last()->x() + buttons.last()->width() + 2;
    const QWidget *left = buttons.at(index - 1);
    const QWidget *right = buttons.at(index);
    return int((left->x() + left->width() + right->x()) / 2.0);
}

void TagButtonsContainer::updateDropIndicator(const QPoint &pos)
{
    const int targetIndex = targetIndexFromPos(pos);
    const int indicatorX = indicatorXForIndex(targetIndex);
    if (m_dropTargetIndex != targetIndex || m_dropIndicatorX != indicatorX) {
        m_dropTargetIndex = targetIndex;
        m_dropIndicatorX = indicatorX;
        update();
    }
}

void TagButtonsContainer::clearDropIndicator()
{
    if (m_dropIndicatorX || m_dropTargetIndex) {
        m_dropIndicatorX.reset();
        m_dropTargetIndex.reset();
        update();
    }
}

bool TagButtonsContainer::isSupportedDrag(const QDropEvent *event) const
{
    const auto *source = qobject_cast<DraggableTagFilterButton *>(event->source());
    if (!source || source->text() == kUntagged || source->parent() != this)
        return false;
    return event->mimeData()->hasFormat(kTagButtonMime);
}

void TagButtonsContainer::dragEnterEvent(QDragEnterEvent *event)
{
    if (!isSupportedDrag(event)) {
        event->ignore();
        return;
    }
    updateDropIndicator(event->position().toPoint());
    event->acceptProposedAction();
}

void TagButtonsContainer::dragMoveEvent(QDragMoveEvent *event)
{
    if (!isSupportedDrag(event)) {
        event->ignore();
        return;
    }
    updateDropIndicator(event->position().toPoint());
    event->acceptProposedAction();
}

void TagButtonsContainer::dragLeaveEvent(QDragLeaveEvent *event)
{
    clearDropIndicator();
    QWidget::dragLeaveEvent(event);
}

void TagButtonsContainer::dropEvent(QDropEvent *event)
{
    if (!isSupportedDrag(event)) {
        event->ignore();
        return;
    }
    const QString dragTag = event->mimeData()->text().trimmed();
    const std::optional<int> targetIndex = m_dropTargetIndex;
    clearDropIndicator();
    if (!dragTag.isEmpty() && targetIndex)
        emit reorderRequested(dragTag, *targetIndex);
    event->acceptProposedAction();
}

void TagButtonsContainer::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    if (!m_dropIndicatorX)
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(theme::kText), 2, Qt::SolidLine, Qt::RoundCap));
    const int yTop = 4;
    const int yBottom = qMax(yTop + 2, height() - 4);
    painter.drawLine(*m_dropIndicatorX, yTop, *m_dropIndicatorX, yBottom);
}

// ---------------------------------------------------------------------------
// TagManagerDialog / RenameTagDialog / SetDateDialog
// ---------------------------------------------------------------------------

TagManagerDialog::TagManagerDialog(const QStringList &currentTags, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Manage Tags"));
    setModal(true);
    resize(430, 165);
    for (const QString &tag : currentTags) {
        if (tag != kUntagged)
            m_tags << tag;
    }

    auto *hint = new QLabel(QStringLiteral("Enter the name of a new tag (or category)."));
    m_inputTag = new QLineEdit;
    m_inputTag->setPlaceholderText(QStringLiteral("New Tag Name"));
    m_btnAdd = new QPushButton(QStringLiteral("Add new tag"));
    m_btnCancel = new QPushButton(QStringLiteral("Cancel"));
    connect(m_btnAdd, &QPushButton::clicked, this, &TagManagerDialog::addTag);
    connect(m_btnCancel, &QPushButton::clicked, this, &QDialog::reject);
    buildTagDialogLayout(this, hint, m_inputTag, m_btnAdd, m_btnCancel);
}

QString TagManagerDialog::newTagName() const
{
    return m_newTagName;
}

void TagManagerDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    m_inputTag->setFocus();
    centerOnParent(this);
}

void TagManagerDialog::addTag()
{
    const QString text = m_inputTag->text().trimmed();
    if (isReservedPageTag(text)) {
        m_inputTag->setFocus();
        return;
    }
    if (text == kUntagged) {
        QMessageBox::warning(
            this, QStringLiteral("Reserved Tag"),
            QStringLiteral("'Untagged' is managed automatically and cannot be created manually."));
        return;
    }
    if (m_tags.contains(text)) {
        m_inputTag->setFocus();
        return;
    }
    if (text.isEmpty())
        return;
    m_newTagName = text;
    m_inputTag->clear();
    accept();
}

RenameTagDialog::RenameTagDialog(const QString &tagName, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Rename Tag"));
    setModal(true);
    resize(430, 165);

    auto *hint = new QLabel(QStringLiteral("Rename this tag. All documents will be updated.<br>"
                                           "You can restore the old name with the Undo button later."));
    hint->setTextFormat(Qt::RichText);
    m_inputTag = new QLineEdit;
    m_inputTag->setText(tagName);
    m_inputTag->selectAll();
    m_btnRename = new QPushButton(QStringLiteral("Rename tag"));
    m_btnCancel = new QPushButton(QStringLiteral("Cancel"));
    connect(m_btnRename, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_btnCancel, &QPushButton::clicked, this, &QDialog::reject);
    buildTagDialogLayout(this, hint, m_inputTag, m_btnRename, m_btnCancel);
}

QString RenameTagDialog::newTagName() const
{
    return m_inputTag->text().trimmed();
}

void RenameTagDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    m_inputTag->setFocus();
    m_inputTag->selectAll();
    centerOnParent(this);
}

SetDateDialog::SetDateDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Set Issue Date"));
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(5);

    layout->addWidget(new QLabel(
        QStringLiteral("Please enter the issue date of the document in <b>YY-MM-DD</b> format.")));

    m_dateInput = new QLineEdit;
    m_dateInput->setPlaceholderText(QStringLiteral("YY-MM-DD"));
    connect(m_dateInput, &QLineEdit::textChanged, this, &SetDateDialog::validateInput);
    layout->addWidget(m_dateInput);

    // Das Leerzeichen hält die Zeilenhöhe frei, damit der Dialog bei Fehlern nicht springt.
    m_errorLabel = new QLabel(QStringLiteral(" "));
    m_errorLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(theme::kDanger));
    layout->addWidget(m_errorLabel);

    m_errorTimer = new QTimer(this);
    m_errorTimer->setSingleShot(true);
    connect(m_errorTimer, &QTimer::timeout, this, [this] { m_errorLabel->setText(QStringLiteral(" ")); });

    auto *buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    applyOkCancelLabels(buttonBox);
    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttonBox);

    m_okButton = buttonBox->button(QDialogButtonBox::Ok);
    m_cancelButton = buttonBox->button(QDialogButtonBox::Cancel);
    m_okButton->setEnabled(false);
    m_okButton->setStyleSheet(QStringLiteral("QPushButton:disabled { background-color: %1; }").arg(theme::kBg));
    if (m_cancelButton) {
        m_cancelButton->setDefault(false);
        m_cancelButton->setAutoDefault(false);
    }
    m_okButton->setDefault(true);
    m_okButton->setAutoDefault(true);
}

QString SetDateDialog::date() const
{
    return m_dateInput->text();
}

void SetDateDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    m_dateInput->setFocus(Qt::OtherFocusReason);
    centerOnParent(this);
}

void SetDateDialog::showError(const QString &message)
{
    m_errorLabel->setText(message);
    m_errorTimer->start(5000);
}

void SetDateDialog::validateInput(const QString &text)
{
    m_errorTimer->stop();
    m_errorLabel->setText(QStringLiteral(" "));
    m_okButton->setEnabled(false);

    static const QRegularExpression invalidChars(QStringLiteral("[^0-9-]"));
    if (text.contains(invalidChars)) {
        showError(QStringLiteral("Invalid entry"));
        return;
    }

    // Unvollständige Eingaben bleiben ohne Meldung.
    static const QRegularExpression complete(QStringLiteral("\\A[0-9]{2}-[0-9]{2}-[0-9]{2}\\z"));
    if (!complete.match(text).hasMatch())
        return;

    const QStringList parts = text.split(QLatin1Char('-'));
    const int month = parts.at(1).toInt();
    const int day = parts.at(2).toInt();
    if (month > 12 || month == 0) {
        showError(QStringLiteral("Wrong month"));
        return;
    }
    if (day > 31 || day == 0) {
        showError(QStringLiteral("Wrong day"));
        return;
    }
    m_okButton->setEnabled(true);
}

void SetDateDialog::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_okButton->isEnabled())
            accept();
        else
            event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

// ---------------------------------------------------------------------------
// TagChipWidget / TagDropArea
// ---------------------------------------------------------------------------

TagChipWidget::TagChipWidget(const QString &text, QWidget *parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("TagChip"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 2, 5, 2);
    layout->setSpacing(5);
    m_label = new QLabel(text);
    layout->addWidget(m_label);
    m_btnRemove = theme::makeRemoveButton(this);
    connect(m_btnRemove, &QPushButton::clicked, this, &TagChipWidget::removeRequested);
    layout->addWidget(m_btnRemove);
    setStyleSheet(theme::tagChipStyle());
}

QString TagChipWidget::text() const
{
    return m_label->text();
}

TagDropArea::TagDropArea(QWidget *parent) : QWidget(parent)
{
    setAcceptDrops(true);
    m_errorTimer = new QTimer(this);
    m_errorTimer->setSingleShot(true);
    connect(m_errorTimer, &QTimer::timeout, this, &TagDropArea::hideError);

    m_mainLayout = new QHBoxLayout(this);
    m_mainLayout->setContentsMargins(10, 2, 10, 2);
    m_mainLayout->setSpacing(5);
    m_mainLayout->setAlignment(Qt::AlignVCenter);

    m_tagsContainer = new QWidget;
    m_tagsContainer->setObjectName(QStringLiteral("TagsContainer"));
    m_tagsLayout = new QHBoxLayout(m_tagsContainer);
    m_tagsLayout->setAlignment(Qt::AlignLeft);
    m_tagsLayout->setContentsMargins(0, 0, 0, 0);

    m_toolsContainer = new QWidget;
    m_toolsContainer->setObjectName(QStringLiteral("TagToolsContainer"));
    m_toolsLayout = new QHBoxLayout(m_toolsContainer);
    m_toolsLayout->setContentsMargins(0, 0, 0, 0);
    m_toolsLayout->setAlignment(Qt::AlignRight);

    m_mainLayout->addWidget(m_tagsContainer);
    m_mainLayout->addStretch();
    m_mainLayout->addWidget(m_toolsContainer);

    setObjectName(QStringLiteral("TagDropArea"));
    // Die Fläche malt sich selbst; die Behälter dürfen den Hinweistext nicht verdecken.
    setStyleSheet(QStringLiteral("#TagsContainer, #TagToolsContainer { background: transparent; }"));
}

void TagDropArea::setDragActive(bool active)
{
    if (m_dragActive == active)
        return;
    m_dragActive = active;
    update();
}

QStringList TagDropArea::tags() const
{
    return m_tags;
}

void TagDropArea::setActiveOrigPath(const QString &path)
{
    m_activeOrigPath = path;
}

QString TagDropArea::activeOrigPath() const
{
    return m_activeOrigPath;
}

void TagDropArea::showErrorMessage()
{
    m_showError = true;
    update();
    m_errorTimer->start(5000);
}

QString TagDropArea::missingTextMessage() const
{
    return QStringLiteral("Tagging impossible. Please create a TXT file first with 'PDF Convert' or 'Scan'.");
}

void TagDropArea::hideError()
{
    m_showError = false;
    update();
}

void TagDropArea::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const QColor dragColor = theme::isLight() ? mixColors(QColor(theme::kBg), QColor(theme::kAccent), 0.22)
                                              : QColor(0x3b, 0x55, 0x6f);
    painter.setBrush(m_dragActive ? dragColor : QColor(theme::kBg));
    painter.drawRoundedRect(rect(), theme::kRadius, theme::kRadius);

    if (m_showError) {
        QFont font = painter.font();
        font.setItalic(false);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(QColor(theme::kDanger));
        painter.drawText(rect().adjusted(10, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, missingTextMessage());
    } else {
        theme::paintPlaceholder(&painter, rect(), QStringLiteral("Drag tag-buttons here"));
    }
}

void TagDropArea::dragEnterEvent(QDragEnterEvent *event)
{
    if (!event->mimeData()->hasText() || event->mimeData()->hasUrls()) {
        setDragActive(false);
        event->ignore();
        return;
    }

    bool taggable = false;
    if (!m_activeOrigPath.isEmpty()) {
        const QString txtPath = findExistingTxtPath(m_activeOrigPath);
        taggable = !txtPath.isEmpty() && QFileInfo::exists(txtPath) && hasValidTxtTagHeader(txtPath);
    }
    if (!taggable)
        showErrorMessage();

    setDragActive(true);
    event->accept();
}

void TagDropArea::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasText() && !event->mimeData()->hasUrls()) {
        setDragActive(true);
        event->accept();
    } else {
        setDragActive(false);
        event->ignore();
    }
}

void TagDropArea::dragLeaveEvent(QDragLeaveEvent *event)
{
    setDragActive(false);
    hideError();
    event->accept();
}

void TagDropArea::dropEvent(QDropEvent *event)
{
    setDragActive(false);
    hideError();
    const QString txtPath = m_activeOrigPath.isEmpty() ? QString() : findExistingTxtPath(m_activeOrigPath);
    if (txtPath.isEmpty() || !QFileInfo::exists(txtPath)) {
        event->ignore();
        return;
    }

    const QString tag = event->mimeData()->text();
    if (!tag.isEmpty() && !m_tags.contains(tag))
        addTag(tag);
    event->accept();
}

void TagDropArea::setTags(const QStringList &tags)
{
    QStringList cleaned;
    bool hasRealTag = false;
    for (const QString &tag : tags) {
        if (tag.trimmed().isEmpty())
            continue;
        cleaned << tag;
        hasRealTag = hasRealTag || tag != kUntagged;
    }
    // "Untagged" steht nur allein.
    if (hasRealTag)
        cleaned.removeAll(kUntagged);

    m_tags.clear();
    while (QLayoutItem *child = m_tagsLayout->takeAt(0)) {
        if (QWidget *widget = child->widget())
            widget->deleteLater();
        delete child;
    }
    for (const QString &tag : std::as_const(cleaned))
        addTag(tag.trimmed(), false);
}

void TagDropArea::addTag(const QString &tag, bool emitChange)
{
    if (m_tags.contains(tag))
        return;
    if (tag != kUntagged && m_tags.contains(kUntagged)) {
        QStringList remaining = m_tags;
        remaining.removeOne(kUntagged);
        setTags(remaining);
    }
    m_tags.append(tag);
    auto *chip = new TagChipWidget(tag);
    connect(chip, &TagChipWidget::removeRequested, this, [this, tag] { removeTag(tag); });
    m_tagsLayout->addWidget(chip);
    if (emitChange)
        emit tagsChanged(m_tags);
}

void TagDropArea::removeTag(const QString &tag)
{
    if (!m_tags.contains(tag))
        return;
    QStringList remaining = m_tags;
    remaining.removeOne(tag);
    setTags(remaining);
    emit tagsChanged(m_tags);
    emit focusRequested();
}

void TagDropArea::addToolWidget(QWidget *widget)
{
    m_toolsLayout->addWidget(widget);
}

// ---------------------------------------------------------------------------
// MixedWeightButton
// ---------------------------------------------------------------------------

MixedWeightButton::MixedWeightButton(const QString &boldText, const QString &suffixText, QWidget *parent)
    : QPushButton(parent), m_boldText(boldText), m_suffixText(suffixText)
{
    m_doc = new QTextDocument(this);
    m_doc->setDocumentMargin(0);
    updateDocument();
}

void MixedWeightButton::setMixedText(const QString &boldText, const QString &suffixText)
{
    m_boldText = boldText;
    m_suffixText = suffixText;
    updateDocument();
    updateGeometry();
    update();
}

void MixedWeightButton::updateDocument()
{
    const QString color = isEnabled() ? QStringLiteral("#ffffff") : QStringLiteral("#bdc3c7");
    QString html = QStringLiteral("<div style='text-align:center; white-space:nowrap;'>"
                                  "<span style='font-weight:700; font-size:14px; color:%1;'>%2</span>")
                       .arg(color, m_boldText.toHtmlEscaped());
    if (!m_suffixText.isEmpty()) {
        html += QStringLiteral(" <span style='font-weight:400; font-size:12px; color:%1;'>%2</span>")
                    .arg(color, m_suffixText.toHtmlEscaped());
    }
    html += QStringLiteral("</div>");
    m_doc->setHtml(html);
}

void MixedWeightButton::changeEvent(QEvent *event)
{
    QPushButton::changeEvent(event);
    if (event->type() == QEvent::EnabledChange) {
        updateDocument();
        update();
    }
}

QSize MixedWeightButton::sizeHint() const
{
    const QString combined = m_suffixText.isEmpty() ? m_boldText : m_boldText + QLatin1Char(' ') + m_suffixText;
    const QSize size = QPushButton::sizeHint();
    return QSize(qMax(size.width(), fontMetrics().horizontalAdvance(combined) + 24), size.height());
}

void MixedWeightButton::paintEvent(QPaintEvent *)
{
    QStylePainter painter(this);
    QStyleOptionButton option;
    initStyleOption(&option);
    option.text.clear();
    painter.drawControl(QStyle::CE_PushButtonBevel, option);
    QRect contentRect = style()->subElementRect(QStyle::SE_PushButtonContents, &option, this);
    if (option.state & QStyle::State_Sunken)
        contentRect.translate(1, 1);
    m_doc->setTextWidth(contentRect.width());
    const int textHeight = fontMetrics().height();
    painter.save();
    painter.translate(contentRect.x(), contentRect.y() + qMax(0.0, (contentRect.height() - textHeight) / 2.0));
    m_doc->drawContents(&painter);
    painter.restore();
}

// ---------------------------------------------------------------------------
// CoffeeDonateIconWidget / CoffeeDonateWidget
// ---------------------------------------------------------------------------

CoffeeDonateIconWidget::CoffeeDonateIconWidget(QWidget *parent) : QWidget(parent)
{
    setFixedSize(26, 27);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void CoffeeDonateIconWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    const QColor bodyColor(0xf4, 0xef, 0xe7);
    const QColor lidColor(0xef, 0xe6, 0xdb);
    // Der helle Becher braucht auf hellem Grund eine kräftigere Kontur.
    const QColor outlineColor = theme::isLight() ? QColor(0xa8, 0x97, 0x82) : QColor(0xd7, 0xcc, 0xbe);
    const QColor sleeveColor(0x8b, 0x5e, 0x3c);

    QPainterPath cupBody;
    cupBody.moveTo(2.3, 4.4);
    cupBody.lineTo(19.7, 4.4);
    cupBody.lineTo(16.6, 26.2);
    cupBody.lineTo(5.4, 26.2);
    cupBody.closeSubpath();
    painter.setBrush(bodyColor);
    painter.drawPath(cupBody);

    painter.setBrush(lidColor);
    painter.drawRoundedRect(QRectF(0.7, 2.6, 20.0, 3.3), 1.5, 1.5);
    painter.drawRoundedRect(QRectF(2.8, 1.6, 16.4, 1.7), 0.8, 0.8);

    painter.setBrush(sleeveColor);
    painter.drawRoundedRect(QRectF(2.9, 12.0, 16.2, 9.8), 1.6, 1.6);
    painter.setBrush(QColor(Qt::white));
    painter.drawEllipse(QRectF(8.8, 15.1, 4.4, 4.4));

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(outlineColor, 0.8));
    painter.drawPath(cupBody);
}

CoffeeDonateWidget::CoffeeDonateWidget(QWidget *parent) : QWidget(parent)
{
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_iconWidget = new CoffeeDonateIconWidget(this);
    m_label = new QLabel(
        QStringLiteral("Click to buy me a coffe. Please<br>consider donating for JusticeViewer."), this);
    m_label->setTextFormat(Qt::RichText);
    m_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_label->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-style: normal;").arg(theme::kText));
    m_iconWidget->raise();
    m_label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_label->setAttribute(Qt::WA_TranslucentBackground, true);
    const int totalWidth = m_leftIconOverhang + m_iconWidget->width() + m_label->sizeHint().width()
                           + m_rightMargin - m_textOverlapPx;
    const int totalHeight = qMax(m_iconWidget->height(), m_label->sizeHint().height());
    setFixedSize(totalWidth, totalHeight);
    relayout();
}

void CoffeeDonateWidget::relayout()
{
    const int iconY = qMax(0, (height() - m_iconWidget->height()) / 2) + m_iconTop;
    m_iconWidget->move(0, iconY);
    const int labelWidth = m_label->sizeHint().width();
    const int labelHeight = qMax(height(), m_label->sizeHint().height());
    const int labelX = m_leftIconOverhang + m_iconWidget->width() - m_textOverlapPx;
    const int labelY = qMax(0, (height() - labelHeight) / 2) + m_labelTop;
    m_label->setGeometry(labelX, labelY, labelWidth, labelHeight);
    m_iconWidget->raise();
}

void CoffeeDonateWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    relayout();
}

void CoffeeDonateWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        openExternalUrl(kDonationUrl);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

// ---------------------------------------------------------------------------
// TriangleEyeButton
// ---------------------------------------------------------------------------

TriangleEyeButton::TriangleEyeButton(QWidget *parent) : QPushButton(parent)
{
    setCursor(Qt::PointingHandCursor);
    setCheckable(true);
    setFixedSize(34, 30);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFocusPolicy(Qt::StrongFocus);
}

QSize TriangleEyeButton::sizeHint() const
{
    return QSize(34, 30);
}

void TriangleEyeButton::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // Ruhezustand etwas zurückgenommen, unter der Maus und aktiv näher an der Textfarbe.
    const bool light = theme::isLight();
    const QColor text(theme::kText), bg(theme::kBg);
    QColor iconColor = light ? mixColors(text, bg, 0.30) : QColor(0xcf, 0xd8, 0xde);
    if (!isEnabled())
        iconColor = light ? mixColors(text, bg, 0.60) : QColor(0xae, 0xb9, 0xc2);
    else if (isDown() || isChecked() || hasFocus())
        iconColor = text;
    else if (underMouse())
        iconColor = light ? mixColors(text, bg, 0.12) : QColor(0xdf, 0xe6, 0xeb);

    const QRect r = rect().adjusted(2, 3, -2, -3);
    const int centerX = r.right() - 13;
    const int centerY = r.center().y() + 1;
    const double halfWidth = 12.0;
    const int eyeDepth = 7;
    const QPen linePen(iconColor, 1.8, Qt::SolidLine, Qt::RoundCap);
    painter.setPen(linePen);

    if (isChecked()) {
        // Geschlossenes Auge: Bogen nach unten, Wimpern darunter.
        const int closedCenterY = centerY + 3;
        QPainterPath arch;
        arch.moveTo(centerX - halfWidth, closedCenterY);
        arch.quadTo(centerX, closedCenterY + eyeDepth, centerX + halfWidth, closedCenterY);
        painter.drawPath(arch);
        const int lashY = closedCenterY + 3;
        for (int offset : {-10, 0, 10})
            painter.drawLine(centerX + offset - 4, lashY + 5, centerX + offset, lashY);
    } else {
        QPainterPath arch;
        arch.moveTo(centerX - halfWidth, centerY);
        arch.quadTo(centerX, centerY - eyeDepth, centerX + halfWidth, centerY);
        painter.setPen(Qt::NoPen);
        painter.setBrush(iconColor);
        painter.drawEllipse(QPointF(centerX, centerY + eyeDepth * 0.65 - 3), 5.0, 5.0);

        painter.setPen(linePen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(arch);

        const int lashY = centerY - eyeDepth + 3;
        for (int offset : {-10, 0, 10})
            painter.drawLine(centerX + offset, lashY, centerX + offset + 4, lashY - 5);
    }

    if (property("tab_focus").toBool())
        theme::paintFocusFrame(&painter, rect().adjusted(4, 4, -4, -4));
}

// ---------------------------------------------------------------------------
// ImportDropZone
// ---------------------------------------------------------------------------

ImportDropZone::ImportDropZone(QWidget *parent) : QWidget(parent)
{
    setAcceptDrops(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void ImportDropZone::setEmptyHintVisible(bool visible)
{
    if (m_emptyHintVisible == visible)
        return;
    m_emptyHintVisible = visible;
    update();
}

bool ImportDropZone::isEmptyHintVisible() const
{
    return m_emptyHintVisible;
}

void ImportDropZone::setActive(bool active)
{
    if (m_isActive == active)
        return;
    m_isActive = active;
    update();
}

void ImportDropZone::dragEnterEvent(QDragEnterEvent *event)
{
    // Nur Dateien von außen; Ziehvorgänge aus der Anwendung selbst gehören anderen Zielen.
    if (event->mimeData()->hasUrls() && !event->source()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
        setActive(true);
    } else {
        event->ignore();
    }
}

void ImportDropZone::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls() && !event->source()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
        setActive(true);
    } else {
        setActive(false);
        event->ignore();
    }
}

void ImportDropZone::dragLeaveEvent(QDragLeaveEvent *event)
{
    setActive(false);
    event->accept();
}

void ImportDropZone::dropEvent(QDropEvent *event)
{
    setActive(false);
    if (!event->mimeData()->hasUrls() || event->source()) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();

    QStringList files;
    const QList<QUrl> urls = event->mimeData()->urls();
    for (const QUrl &url : urls) {
        if (!url.isLocalFile())
            continue;
        const QString path = url.toLocalFile();
        if (QFileInfo(path).isFile())
            files << path;
    }
    if (!files.isEmpty())
        emit filesDropped(files);
}

void ImportDropZone::paintEvent(QPaintEvent *)
{
    // Die Fläche malt ihren Grund selbst, damit die durchsichtige Tabelle darüber runde Ecken zeigt.
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(m_isActive ? theme::kSurfaceHover : theme::kSurface));
    painter.drawRoundedRect(rect(), theme::kRadius, theme::kRadius);

    if (m_emptyHintVisible)
        theme::paintPlaceholder(&painter, rect(), QStringLiteral("Drag & Drop Files Here to Import"));

    if (m_isActive) {
        QPen pen{QColor(theme::kAccent)};   // geschweift: MSVC liest die runde Form als Funktionsdeklaration
        pen.setStyle(Qt::DashLine);
        pen.setWidth(2);
        painter.setPen(pen);
        QColor veil(theme::kSurface);
        veil.setAlpha(150);
        painter.setBrush(veil);
        painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), theme::kRadius, theme::kRadius);
    }
}

// ---------------------------------------------------------------------------
// ScaledImageLabel
// ---------------------------------------------------------------------------

ScaledImageLabel::ScaledImageLabel(QWidget *parent) : QLabel(parent)
{
    setAlignment(Qt::AlignCenter);
}

void ScaledImageLabel::setPixmap(const QPixmap &pixmap)
{
    m_originalPixmap = pixmap;
    updateScaled();
}

void ScaledImageLabel::resizeEvent(QResizeEvent *event)
{
    updateScaled();
    QLabel::resizeEvent(event);
}

void ScaledImageLabel::setScaleFactor(double factor)
{
    m_scaleFactor = factor;
    updateScaled();
}

void ScaledImageLabel::setFitToView(bool enabled)
{
    m_fitToView = enabled;
    updateScaled();
}

void ScaledImageLabel::updateScaled()
{
    if (m_originalPixmap.isNull())
        return;
    QScrollArea *area = nullptr;
    for (QWidget *p = parentWidget(); p && !area; p = p->parentWidget())
        area = qobject_cast<QScrollArea *>(p);

    if (m_fitToView && area) {
        const QSize viewportSize = area->viewport()->size();
        if (viewportSize.width() > 0 && viewportSize.height() > 0) {
            const QPixmap scaled =
                m_originalPixmap.scaled(viewportSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            QLabel::setPixmap(scaled);
            setFixedSize(scaled.size());
            return;
        }
    }
    const int baseHeight = area ? area->viewport()->height() : height();
    if (baseHeight > 0) {
        const QPixmap scaled =
            m_originalPixmap.scaledToHeight(int(baseHeight * m_scaleFactor), Qt::SmoothTransformation);
        QLabel::setPixmap(scaled);
        setFixedSize(scaled.size());
    } else {
        QLabel::setPixmap(m_originalPixmap);
    }
}

// ---------------------------------------------------------------------------
// AccentTabBar
// ---------------------------------------------------------------------------

AccentTabBar::AccentTabBar(const QList<QColor> &accentColors, int thickness, QWidget *parent)
    : QTabBar(parent), m_accentColors(accentColors), m_accentThickness(thickness)
{
    m_dragHoverTimer = new QTimer(this);
    m_dragHoverTimer->setSingleShot(true);
    connect(m_dragHoverTimer, &QTimer::timeout, this, &AccentTabBar::activateDragHoverTab);
    setCursor(Qt::SizeAllCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAcceptDrops(true);
}

int AccentTabBar::keyboardFocusIndex() const
{
    return m_keyboardFocusIndex;
}

void AccentTabBar::setKeyboardFocusIndex(int index)
{
    const int normalized = (index >= 0 && index < count()) ? index : -1;
    if (m_keyboardFocusIndex == normalized)
        return;
    m_keyboardFocusIndex = normalized;
    update();
}

void AccentTabBar::clearKeyboardFocusIndex()
{
    setKeyboardFocusIndex(-1);
}

void AccentTabBar::setAccentColors(const QList<QColor> &accentColors)
{
    m_accentColors = accentColors;
    update();
}

void AccentTabBar::recalculateTabWidths()
{
    const int tabCount = qMax(1, count());
    // Maßgeblich ist die Breite des Reiter-Widgets: die eigene Breite folgt aus den Reitern und taugt nicht als Vorgabe.
    int availableWidth = parentWidget() ? parentWidget()->width() : width();
    const int adjustedWidth = qMax(0, availableWidth - kWidthAdjustmentPx);
    const int previous = m_tabWidthOverride;
    m_tabWidthOverride = adjustedWidth > 0 ? qMax(1, adjustedWidth / tabCount) : -1;
    // Nur bei geänderter Breite neu setzen: jedes setStyleSheet löst ein Neu-Polieren aus.
    if (m_tabWidthOverride > 0 && m_tabWidthOverride != previous) {
        setStyleSheet(QStringLiteral("QTabBar::tab { min-width: %1px; max-width: %1px; }").arg(m_tabWidthOverride));
    }
    updateGeometry();
    update();
}

QSize AccentTabBar::tabSizeHint(int index) const
{
    const QSize size = QTabBar::tabSizeHint(index);
    const int targetWidth = m_tabWidthOverride > 0 ? m_tabWidthOverride : size.width();
    return QSize(targetWidth, size.height() + m_accentThickness);
}

void AccentTabBar::resizeEvent(QResizeEvent *event)
{
    QTabBar::resizeEvent(event);
    recalculateTabWidths();
}

bool AccentTabBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        recalculateTabWidths();
    return QTabBar::eventFilter(watched, event);
}

void AccentTabBar::showEvent(QShowEvent *event)
{
    QTabBar::showEvent(event);
    if (parentWidget()) {
        parentWidget()->removeEventFilter(this);
        parentWidget()->installEventFilter(this);
    }
    recalculateTabWidths();
}

void AccentTabBar::tabInserted(int index)
{
    QTabBar::tabInserted(index);
    recalculateTabWidths();
}

void AccentTabBar::tabRemoved(int index)
{
    QTabBar::tabRemoved(index);
    recalculateTabWidths();
}

void AccentTabBar::focusInEvent(QFocusEvent *event)
{
    if (event->reason() != Qt::TabFocusReason && event->reason() != Qt::BacktabFocusReason)
        clearKeyboardFocusIndex();
    QTabBar::focusInEvent(event);
}

void AccentTabBar::mousePressEvent(QMouseEvent *event)
{
    clearKeyboardFocusIndex();
    QTabBar::mousePressEvent(event);
}

void AccentTabBar::clearDragHoverState()
{
    m_dragHoverTimer->stop();
    m_dragHoverIndex = -1;
}

void AccentTabBar::scheduleDragHoverActivation(int index)
{
    if (index < 0 || index >= count() || index == currentIndex()) {
        clearDragHoverState();
        return;
    }
    if (m_dragHoverIndex == index && m_dragHoverTimer->isActive())
        return;
    m_dragHoverIndex = index;
    m_dragHoverTimer->start(400);
}

void AccentTabBar::activateDragHoverTab()
{
    const int index = m_dragHoverIndex;
    clearDragHoverState();
    if (index < 0 || index >= count() || index == currentIndex())
        return;
    setCurrentIndex(index);
}

void AccentTabBar::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        scheduleDragHoverActivation(tabAt(event->position().toPoint()));
        return;
    }
    clearDragHoverState();
    QTabBar::dragEnterEvent(event);
}

void AccentTabBar::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        scheduleDragHoverActivation(tabAt(event->position().toPoint()));
        return;
    }
    clearDragHoverState();
    QTabBar::dragMoveEvent(event);
}

void AccentTabBar::dragLeaveEvent(QDragLeaveEvent *event)
{
    clearDragHoverState();
    QTabBar::dragLeaveEvent(event);
}

void AccentTabBar::dropEvent(QDropEvent *event)
{
    clearDragHoverState();
    QTabBar::dropEvent(event);
}

void AccentTabBar::paintEvent(QPaintEvent *)
{
    QStylePainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont labelFont = font();
    labelFont.setBold(true);
    const QFontMetrics labelMetrics(labelFont);
    for (int index = 0; index < count(); ++index) {
        QStyleOptionTab option;
        initStyleOption(&option, index);
        const QRect tab = tabRect(index);
        option.rect = tab.adjusted(0, m_accentThickness, 0, 0);
        painter.drawControl(QStyle::CE_TabBarTabShape, option);

        // Reiterfarbe: eigene Angabe am Reiter vor der Liste, sonst Rahmenfarbe.
        QColor color;
        const QVariant data = tabData(index);
        if (data.metaType().id() == QMetaType::QColor)
            color = data.value<QColor>();
        else if (!data.toString().isEmpty())
            color = QColor(data.toString());
        if (!color.isValid())
            color = index < m_accentColors.size() ? m_accentColors.at(index) : QColor(theme::kBorder);
        if (!color.isValid())
            color = QColor(theme::kBorder);
        const int barY = index == currentIndex() ? tab.y() : tab.y() + m_accentThickness;
        painter.fillRect(tab.x(), barY, tab.width(), m_accentThickness, color);

        painter.save();
        painter.setFont(labelFont);
        painter.setPen(QColor(theme::kText));
        const QString text = labelMetrics.elidedText(tabText(index), Qt::ElideRight, qMax(0, option.rect.width() - 8));
        painter.drawText(option.rect.adjusted(4, 0, -4, 0), Qt::AlignCenter, text);
        painter.restore();

        if (index == m_keyboardFocusIndex)
            theme::paintFocusFrame(&painter, option.rect.adjusted(5, 4, -5, -4));
    }
}

// ---------------------------------------------------------------------------
// PdfThumbnailSelectWidget
// ---------------------------------------------------------------------------

PdfThumbnailSelectWidget::PdfThumbnailSelectWidget(int pageNumber, QWidget *parent)
    : QFrame(parent), m_pageNumber(qMax(1, pageNumber))
{
    setFixedSize(134, 164);
    setStyleSheet(QStringLiteral("QFrame { background: transparent; border: none; border-radius: %1px; }")
                      .arg(theme::kRadius));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(30, 0, 0, 2);
    layout->setSpacing(4);

    m_imageLabel = new QLabel;
    m_imageLabel->setFixedSize(96, 136);
    m_imageLabel->setAlignment(Qt::AlignCenter);
    m_imageLabel->setStyleSheet(QStringLiteral("background: transparent;"));

    m_pageLabel = new QLabel(QString::number(m_pageNumber));
    m_pageLabel->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_pageLabel->setStyleSheet(
        QStringLiteral("color: %1; background: transparent; font-size: 16px;").arg(theme::kText));

    auto *imageRow = new QHBoxLayout;
    imageRow->setContentsMargins(8, 0, 0, 0);
    imageRow->setSpacing(0);
    imageRow->addWidget(m_imageLabel, 0, Qt::AlignLeft | Qt::AlignTop);
    imageRow->addStretch(1);
    layout->addLayout(imageRow);
    layout->addWidget(m_pageLabel, 0, Qt::AlignHCenter | Qt::AlignTop);
}

int PdfThumbnailSelectWidget::pageNumber() const
{
    return m_pageNumber;
}

QLabel *PdfThumbnailSelectWidget::imageLabel() const
{
    return m_imageLabel;
}

QLabel *PdfThumbnailSelectWidget::pageLabel() const
{
    return m_pageLabel;
}

std::optional<int> PdfThumbnailSelectWidget::splitOrderBadge() const
{
    return m_splitOrder;
}

void PdfThumbnailSelectWidget::setSplitOrderBadge(std::optional<int> order)
{
    if (order)
        order = qMax(1, *order);
    if (m_splitOrder == order)
        return;
    m_splitOrder = order;
    update();
}

void PdfThumbnailSelectWidget::triggerCheckboxToggle()
{
    emit checkboxToggled(m_pageNumber, !m_splitOrder.has_value());
}

QRect PdfThumbnailSelectWidget::checkboxRect() const
{
    const int boxWidth = 24, boxHeight = 20;
    return QRect(1, qMax(0, (136 - boxHeight) / 2), boxWidth, boxHeight);
}

QRect PdfThumbnailSelectWidget::leftInteractionRect() const
{
    return QRect(0, 0, 28, height());
}

void PdfThumbnailSelectWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QFrame::mousePressEvent(event);
        return;
    }
    const QPoint pos = event->position().toPoint();
    if (checkboxRect().contains(pos))
        emit checkboxToggled(m_pageNumber, !m_splitOrder.has_value());
    else if (m_imageLabel->geometry().contains(pos))
        emit activated(m_pageNumber);
    event->accept();
}

void PdfThumbnailSelectWidget::paintEvent(QPaintEvent *event)
{
    QFrame::paintEvent(event);
    QPainter painter(this);
    const QRect box = checkboxRect();
    if (!m_splitOrder) {
        theme::paintCheckBox(&painter, box, 0, QColor(theme::kBorder));
        return;
    }
    // Gewähltes Kästchen wie ein angehaktes, nur mit der Reihenfolge-Nummer statt des Hakens.
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(theme::kAccent));
    painter.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    QFont orderFont = painter.font();
    orderFont.setBold(true);
    orderFont.setPointSize(qMax(9, orderFont.pointSize() + 2));
    painter.setFont(orderFont);
    painter.setPen(QColor(theme::kSelectionText));
    painter.drawText(box, Qt::AlignCenter, QString::number(*m_splitOrder));
}

// ---------------------------------------------------------------------------
// PdfThumbBulkOptionWidget
// ---------------------------------------------------------------------------

PdfThumbBulkOptionWidget::PdfThumbBulkOptionWidget(const QString &modeKey, const QString &labelText,
                                                   QWidget *parent)
    : QWidget(parent), m_modeKey(modeKey.trimmed().toLower()), m_labelText(labelText)
{
    setCursor(Qt::PointingHandCursor);
    setFixedSize(38, 34);
}

QString PdfThumbBulkOptionWidget::modeKey() const
{
    return m_modeKey;
}

QString PdfThumbBulkOptionWidget::labelText() const
{
    return m_labelText;
}

bool PdfThumbBulkOptionWidget::isChecked() const
{
    return m_checked;
}

void PdfThumbBulkOptionWidget::setChecked(bool checked)
{
    if (m_checked == checked)
        return;
    m_checked = checked;
    update();
}

QRect PdfThumbBulkOptionWidget::checkboxRect() const
{
    return QRect((width() - 14) / 2, 1, 14, 14);
}

void PdfThumbBulkOptionWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        emit toggled(m_modeKey, !m_checked);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void PdfThumbBulkOptionWidget::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    QPainter painter(this);
    theme::paintCheckBox(&painter, checkboxRect(), m_checked ? 1 : 0, checkFrameColor());
    painter.setPen(QColor(theme::kText));
    QFont labelFont = painter.font();
    labelFont.setPointSize(qMax(8, labelFont.pointSize()));
    painter.setFont(labelFont);
    painter.drawText(QRect(0, 18, width(), height() - 18), Qt::AlignHCenter | Qt::AlignTop, m_labelText);
}

} // namespace jv
