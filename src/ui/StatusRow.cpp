#include "StatusRow.h"

#include "Theme.h"
#include "app/UndoStack.h"

#include <QCheckBox>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QWidgetAction>

#include <functional>

namespace jv {

namespace {

constexpr int kRowHeight = 22;        // Zeilenhöhe der Dokumentliste
constexpr int kUndoWidth = 76;
constexpr int kUndoMenuWidth = 18;
constexpr int kMaxVisibleHistoryRows = 10;
constexpr int kScrollBarRoom = 14;

// Kästchen mit Beschriftung; das Kästchen wird wie überall in der Anwendung selbst gemalt.
class CheckLabel : public QCheckBox
{
public:
    explicit CheckLabel(const QString &text, QWidget *parent = nullptr) : QCheckBox(text, parent)
    {
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::PointingHandCursor);
    }

    QSize sizeHint() const override
    {
        const QFontMetrics fm(font());
        return QSize(kPad + kBox + kGap + fm.horizontalAdvance(text()) + kPad + 2, qMax(kBox, fm.height()) + 4);
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    bool hitButton(const QPoint &pos) const override { return rect().contains(pos); }

    void focusInEvent(QFocusEvent *event) override
    {
        m_keyboardFocus = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason
                          || event->reason() == Qt::ShortcutFocusReason;
        QCheckBox::focusInEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const QRect box(kPad, (height() - kBox) / 2, kBox, kBox);
        theme::paintCheckBox(&p, box, isChecked() ? 1 : 0,
                             underMouse() ? QColor(theme::kText) : QColor(theme::kMuted));
        p.setPen(QColor(isEnabled() ? theme::kText : theme::kMuted));
        p.drawText(QRect(box.right() + 1 + kGap, 0, width(), height()), Qt::AlignLeft | Qt::AlignVCenter, text());
        if ((hasFocus() && m_keyboardFocus) || property("tab_focus").toBool())
            theme::paintFocusFrame(&p, rect().adjusted(0, 0, -1, -1));
    }

private:
    static constexpr int kBox = 14, kGap = 6, kPad = 3;
    bool m_keyboardFocus = false;
};

// Inhalt des Verlaufsmenüs: neuester Eintrag oben; markiert wird immer von oben bis zur Zeile
// unter dem Zeiger – genau das, was ein Klick zurücknimmt.
class HistoryList : public QWidget
{
public:
    HistoryList(const QStringList &rows, QWidget *parent = nullptr) : QWidget(parent), m_rows(rows)
    {
        setObjectName(QStringLiteral("jvUndoHistoryList"));
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

    std::function<void(int)> activated;   // Zeilenindex, 0 = oberste Zeile
    QScrollArea *scrollArea = nullptr;

    int rowHeight() const { return QFontMetrics(font()).height() + 8; }
    QSize sizeHint() const override
    {
        const QFontMetrics fm(font());
        int widest = 0;
        for (const QString &row : m_rows)
            widest = qMax(widest, fm.horizontalAdvance(row));
        return QSize(widest + 24, rowHeight() * int(m_rows.size()));
    }

    void setHovered(int row, bool reveal)
    {
        row = qBound(-1, row, int(m_rows.size()) - 1);
        if (row != m_hovered) {
            m_hovered = row;
            update();
        }
        if (reveal && row >= 0 && scrollArea)
            scrollArea->ensureVisible(0, row * rowHeight() + rowHeight() / 2, 0, rowHeight() / 2);
    }

    // Tasten des Menüs: Pfeile bewegen die Markierung, Enter löst aus.
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Leave) {
            setHovered(-1, false);
        } else if (event->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent *>(event)->key();
            if (key == Qt::Key_Down || key == Qt::Key_Up) {
                setHovered(qMax(0, m_hovered + (key == Qt::Key_Down ? 1 : -1)), true);
                return true;
            }
            if ((key == Qt::Key_Return || key == Qt::Key_Enter) && m_hovered >= 0) {
                if (activated)
                    activated(m_hovered);
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }

protected:
    void mouseMoveEvent(QMouseEvent *event) override { setHovered(rowAt(event->position().toPoint()), false); }
    void leaveEvent(QEvent *) override { setHovered(-1, false); }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        const int row = rowAt(event->position().toPoint());
        if (event->button() == Qt::LeftButton && row >= 0 && activated)
            activated(row);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const int h = rowHeight();
        if (m_hovered >= 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(theme::kSelection));
            p.drawRoundedRect(QRectF(1, 0, width() - 2, h * (m_hovered + 1)), 4, 4);
        }
        for (int i = 0; i < m_rows.size(); ++i) {
            const QRect r(8, i * h, width() - 16, h);
            p.setPen(QColor(i <= m_hovered ? theme::kSelectionText : theme::kText));
            p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(m_rows.at(i), Qt::ElideRight, r.width()));
        }
    }

private:
    int rowAt(const QPoint &pos) const
    {
        if (!rect().contains(pos))
            return -1;
        const int row = pos.y() / rowHeight();
        return row < m_rows.size() ? row : -1;
    }

    QStringList m_rows;
    int m_hovered = -1;
};

// Geteilter Knopf: links "Undo", rechts der Pfeil; dazwischen bleibt 1 px frei.
QString undoPartStyle(const QString &selector, bool active, bool leftPart)
{
    const QString none = QStringLiteral("transparent");
    const QString bg = active ? theme::kDanger : none;
    const QString hover = active ? theme::kRedHover : none;
    const QString pressed = active ? theme::kRedPressed : none;
    const QColor danger(theme::kDanger);
    const QString border = active ? (theme::isLight() ? danger.darker(114) : danger.lighter(118)).name() : theme::kInactiveBorder;
    const QString color = active ? theme::kOnColor : theme::kInactiveText;
    const QString shape = leftPart
        ? QStringLiteral("border-right: none; border-top-left-radius: %1px; border-bottom-left-radius: %1px;"
                         " border-top-right-radius: 0px; border-bottom-right-radius: 0px;"
                         " font-size: 11px; padding: 2px 6px;")
        : QStringLiteral("border-left: none; border-top-right-radius: %1px; border-bottom-right-radius: %1px;"
                         " border-top-left-radius: 0px; border-bottom-left-radius: 0px; padding: 0px;");
    return QStringLiteral("%1, %1:disabled { background-color: %2; color: %3; border: 1px solid %4; outline: none; %5 }"
                          "%1:hover { background-color: %6; }"
                          "%1[tab_focus=\"true\"], %1:pressed { background-color: %7; }")
        .arg(selector, bg, color, border, shape.arg(theme::kRadius), hover, pressed);
}

QString barStyle(bool error)
{
    return QStringLiteral("QProgressBar { border: none; border-radius: 4px; background-color: %1; }"
                          "QProgressBar::chunk { background-color: %2; border-radius: 4px; }")
        .arg(theme::isLight() ? theme::kRaised : theme::kSurface, error ? theme::kDanger : theme::kProgress);
}

} // namespace

StatusRow::StatusRow(UndoStack *stack, bool autoScanEnabled, QWidget *parent)
    : QWidget(parent), m_stack(stack), m_autoScanOn(autoScanEnabled)
{
    // Platz für den 22 px hohen Knopf plus die Ränder (4 oben, 2 unten).
    setFixedHeight(kRowHeight + 6);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 4, 0, 2);
    row->setSpacing(5);

    auto *undoBox = new QWidget(this);
    undoBox->setFixedSize(kUndoWidth, kRowHeight);
    auto *undoLayout = new QHBoxLayout(undoBox);
    undoLayout->setContentsMargins(0, 0, 0, 0);
    undoLayout->setSpacing(1);
    m_undoMain = new QPushButton(QStringLiteral("Undo"), undoBox);
    m_undoMain->setFixedSize(kUndoWidth - kUndoMenuWidth - 1, kRowHeight);
    m_undoMenu = new QToolButton(undoBox);
    m_undoMenu->setFixedSize(kUndoMenuWidth, kRowHeight);
    m_undoMenu->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_undoMenu->setIconSize(QSize(7, 8));
    m_undoMenu->setToolTip(QStringLiteral("Show Undo list"));
    undoLayout->addWidget(m_undoMain);
    undoLayout->addWidget(m_undoMenu);
    row->addWidget(undoBox, 0, Qt::AlignVCenter);

    auto *autoScan = new CheckLabel(QStringLiteral("Auto-Scan"), this);
    autoScan->setChecked(autoScanEnabled);
    autoScan->setToolTip(QStringLiteral("Allow or supress automatic scanning"));
    m_autoScan = autoScan;
    row->addWidget(autoScan, 0, Qt::AlignVCenter);

    // Balken und Meldung liegen übereinander; der Platz bleibt auch im Ruhezustand belegt,
    // damit die Zähler rechts stehen bleiben.
    m_progressArea = new QWidget(this);
    QSizePolicy areaPolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    areaPolicy.setRetainSizeWhenHidden(true);
    m_progressArea->setSizePolicy(areaPolicy);
    auto *grid = new QGridLayout(m_progressArea);
    grid->setContentsMargins(0, 2, 0, 2);
    grid->setSpacing(0);
    m_bar = new QProgressBar(m_progressArea);
    m_bar->setTextVisible(false);
    m_bar->setFixedHeight(18);
    m_bar->setRange(0, 100);
    m_bar->setValue(0);
    m_bar->setStyleSheet(barStyle(false));
    m_message = new QLabel(m_progressArea);
    m_message->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_message->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_message->setStyleSheet(QStringLiteral("color: %1; font-size: 11px; padding-left: 6px; background: transparent;")
                                 .arg(theme::kText));
    // Lange Meldungen dürfen die Zeile nicht aufziehen.
    m_message->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    grid->addWidget(m_bar, 0, 0);
    grid->addWidget(m_message, 0, 0);
    m_progressArea->hide();
    row->addWidget(m_progressArea, 1, Qt::AlignVCenter);

    auto *counters = new QHBoxLayout;
    counters->setContentsMargins(0, 0, 0, 0);
    counters->setSpacing(6);
    for (QLabel **label : {&m_selected, &m_filtered, &m_total}) {
        *label = new QLabel(this);
        (*label)->setStyleSheet(QStringLiteral("color: %1;").arg(theme::kText));
        counters->addWidget(*label);
    }
    row->addLayout(counters);
    setCounts(0, 0, 0);

    connect(m_undoMain, &QPushButton::clicked, this, [this] { emit undoRequested(); });
    connect(m_undoMenu, &QToolButton::clicked, this, [this] { showHistoryMenu(); });
    connect(m_autoScan, &QAbstractButton::toggled, this, [this](bool on) {
        m_autoScanOn = on;
        emit autoScanToggled(on);
    });
    if (m_stack)
        connect(m_stack, &UndoStack::changed, this, [this] { refreshUndoState(); });
    refreshUndoState();
}

void StatusRow::showStatus(const QString &message, int value, bool indeterminate, bool error)
{
    ++m_token;
    if (error != m_errorShown) {
        m_errorShown = error;
        m_bar->setStyleSheet(barStyle(error));
    }
    if (indeterminate) {
        m_bar->setRange(0, 0);
    } else {
        m_bar->setRange(0, 100);
        m_bar->setValue(qBound(0, value, 100));
    }
    m_message->setText(message);
    m_progressArea->show();
}

void StatusRow::hideStatus()
{
    ++m_token;
    m_message->clear();
    m_bar->setRange(0, 100);
    m_bar->setValue(0);
    m_progressArea->hide();
}

void StatusRow::scheduleHide(int delayMs)
{
    const quint64 token = m_token;
    QTimer::singleShot(qMax(0, delayMs), this, [this, token] {
        if (token == m_token)
            hideStatus();
    });
}

void StatusRow::setCounts(int selected, int filtered, int total)
{
    m_selected->setText(QStringLiteral("Selected: %1").arg(selected));
    m_filtered->setText(QStringLiteral("Filtered: %1").arg(filtered));
    m_total->setText(QStringLiteral("Total: %1").arg(total));
}

bool StatusRow::autoScanEnabled() const
{
    return m_autoScanOn;
}

QList<QWidget *> StatusRow::navigationWidgets() const
{
    return {m_undoMain, m_undoMenu};
}

void StatusRow::refreshUndoState()
{
    const bool active = m_stack && !m_stack->isEmpty();
    m_undoMain->setEnabled(active);
    m_undoMenu->setEnabled(active);
    m_undoMain->setStyleSheet(undoPartStyle(QStringLiteral("QPushButton"), active, true));
    m_undoMenu->setStyleSheet(undoPartStyle(QStringLiteral("QToolButton"), active, false));
    // Eigenes Bild je Zustand, damit der Stil das Dreieck im gesperrten Zustand nicht verwäscht.
    const QPixmap triangle = theme::trianglePixmap(
        QStringLiteral("up"), QColor(active ? theme::kOnColor : theme::kInactiveText), 7, 8);
    QIcon icon;
    icon.addPixmap(triangle, QIcon::Normal);
    icon.addPixmap(triangle, QIcon::Disabled);
    m_undoMenu->setIcon(icon);
    m_undoMain->setToolTip(active ? QStringLiteral("Undo %1").arg(m_stack->topDescription())
                                  : QStringLiteral("Nothing to undo"));
    if (!active && m_historyMenu)
        m_historyMenu->close();
}

void StatusRow::showHistoryMenu()
{
    if (!m_stack || m_stack->isEmpty())
        return;
    if (m_historyMenu) {
        m_historyMenu->close();
        return;
    }
    const QStringList descriptions = m_stack->descriptions();   // ältester zuerst
    const int count = int(descriptions.size());
    QStringList rows;
    for (int i = count; i >= 1; --i)
        rows << QStringLiteral("%1. Undo %2").arg(i).arg(descriptions.at(i - 1));

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    theme::styleMenu(menu);
    m_historyMenu = menu;

    auto *scroll = new QScrollArea(menu);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(count > kMaxVisibleHistoryRows ? Qt::ScrollBarAlwaysOn
                                                                       : Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    scroll->viewport()->setStyleSheet(QStringLiteral("background: transparent;"));
    auto *list = new HistoryList(rows, scroll);
    list->scrollArea = scroll;
    list->ensurePolished();
    const QSize content = list->sizeHint();
    list->setFixedSize(content);
    scroll->setWidget(list);
    scroll->setFixedSize(content.width() + (count > kMaxVisibleHistoryRows ? kScrollBarRoom : 0),
                         list->rowHeight() * qMin(count, kMaxVisibleHistoryRows));
    menu->installEventFilter(list);
    scroll->installEventFilter(list);
    scroll->viewport()->installEventFilter(list);

    list->activated = [this, menu, count](int row) {
        const int index = count - row;   // 1 = ältester Eintrag
        menu->close();
        // Erst nach dem Schließen melden: der Empfänger fragt unter Umständen noch nach.
        QMetaObject::invokeMethod(this, [this, index] { emit undoToIndexRequested(index); }, Qt::QueuedConnection);
    };

    auto *action = new QWidgetAction(menu);
    action->setDefaultWidget(scroll);
    menu->addAction(action);

    // Über dem Undo-Knopf, rechtsbündig mit ihm, und immer ganz auf dem Bildschirm.
    menu->ensurePolished();
    const QSize size = menu->sizeHint();
    const QPoint topLeft = m_undoMain->mapToGlobal(QPoint(0, 0));
    const int right = m_undoMenu->mapToGlobal(QPoint(m_undoMenu->width(), 0)).x();
    QPoint pos(right - size.width(), topLeft.y() - size.height());
    QScreen *screen = QGuiApplication::screenAt(topLeft);
    if (!screen)
        screen = this->screen();
    if (screen) {
        const QRect area = screen->availableGeometry();
        pos.setX(qMax(area.left(), qMin(pos.x(), area.right() + 1 - size.width())));
        pos.setY(qMax(area.top(), qMin(pos.y(), area.bottom() + 1 - size.height())));
    }
    menu->popup(pos);
}

} // namespace jv
