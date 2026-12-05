#include "Theme.h"

#include <QApplication>
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QChildEvent>
#include <QDialog>
#include <QEvent>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QStyleFactory>
#include <QTabBar>
#include <QToolButton>

namespace jv::theme {

namespace {

// Ring über dem Knopf, der gerade per Tastatur erreicht wurde oder im Dialog vorausgewählt ist.
class FocusRing : public QWidget
{
public:
    explicit FocusRing(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        paintFocusFrame(&painter, rect().adjusted(1, 1, -1, -1));
    }
};

// Eine Stelle für die Fokusmarkierung aller Knöpfe, gleich auf Linux und Windows:
// - Tab, Umschalt+Tab und Tastenkürzel markieren den erreichten Knopf, ein Mausklick nicht;
// - in Dialogen ist der vorausgewählte Knopf (der auf Enter reagiert) von Anfang an markiert.
class FocusTracker : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::FocusIn: {
            auto *widget = qobject_cast<QWidget *>(watched);
            if (!widget)
                break;
            const Qt::FocusReason reason = static_cast<QFocusEvent *>(event)->reason();
            if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason || reason == Qt::ShortcutFocusReason)
                m_keyboard = true;
            else if (reason == Qt::MouseFocusReason)
                m_keyboard = false;
            else // Fenster wieder aktiv, Menü zu, Fokus vom Programm gesetzt: Zustand von vorher behalten
                m_keyboard = widget == m_resume;
            m_resume = nullptr;
            schedule();
            break;
        }
        case QEvent::FocusOut: {
            const Qt::FocusReason reason = static_cast<QFocusEvent *>(event)->reason();
            const bool temporary = reason == Qt::ActiveWindowFocusReason || reason == Qt::PopupFocusReason
                                   || reason == Qt::MenuBarFocusReason;
            m_resume = (temporary && m_keyboard) ? qobject_cast<QWidget *>(watched) : nullptr;
            schedule();
            break;
        }
        case QEvent::Resize:
            if (m_ring && watched == m_ring->parentWidget())
                m_ring->setGeometry(ringRect(m_ring->parentWidget()));
            break;
        case QEvent::EnabledChange:
        case QEvent::Show:
        case QEvent::Hide:
            if (qobject_cast<QPushButton *>(watched))
                schedule();
            break;
        default:
            break;
        }
        return false;
    }

private:
    void schedule()
    {
        if (m_pending)
            return;
        m_pending = true;
        QMetaObject::invokeMethod(this, [this] { m_pending = false; apply(); }, Qt::QueuedConnection);
    }

    static bool wantsRing(QWidget *widget)
    {
        // Ankreuzfelder zeichnen ihren Rahmen selbst.
        if (qobject_cast<QCheckBox *>(widget) || qobject_cast<QRadioButton *>(widget))
            return false;
        // Knöpfe, Reiterleisten und Listen; Eingabefelder zeigen den Fokus über ihren Rahmen.
        return qobject_cast<QAbstractButton *>(widget) || qobject_cast<QTabBar *>(widget)
               || qobject_cast<QAbstractItemView *>(widget);
    }

    QWidget *target() const
    {
        QWidget *focus = QApplication::focusWidget();
        if (!focus)
            return nullptr;
        auto *dialog = qobject_cast<QDialog *>(focus->window());
        if (wantsRing(focus) && (m_keyboard || dialog))
            return focus;
        // Fokus im Eingabefeld eines Dialogs: der Knopf, den Enter auslöst.
        if (dialog && !wantsRing(focus)) {
            const auto buttons = dialog->findChildren<QPushButton *>();
            for (QPushButton *button : buttons)
                if (button->isDefault() && button->isEnabled() && button->isVisibleTo(dialog))
                    return button;
        }
        return nullptr;
    }

    // Bei Reiterleisten umschließt der Ring den aktuellen Reiter.
    QRect ringRect(QWidget *widget)
    {
        if (auto *bar = qobject_cast<QTabBar *>(widget)) {
            if (!bar->property("jv_ring_hooked").toBool()) {
                bar->setProperty("jv_ring_hooked", true);
                connect(bar, &QTabBar::currentChanged, this, [this] { schedule(); });
                connect(bar, &QTabBar::tabMoved, this, [this] { schedule(); });
            }
            return bar->tabRect(bar->currentIndex()).adjusted(1, 4, -1, 0);
        }
        return widget->rect();
    }

    void apply()
    {
        QWidget *widget = target();
        if (!widget) {
            if (m_ring)
                m_ring->hide();
            return;
        }
        if (!m_ring)
            m_ring = new FocusRing(widget); // gehört dem Knopf; verschwindet er, entsteht der Ring neu
        else if (m_ring->parentWidget() != widget)
            m_ring->setParent(widget);
        m_ring->setGeometry(ringRect(widget));
        m_ring->raise();
        m_ring->show();
    }

    QPointer<FocusRing> m_ring;
    QPointer<QWidget> m_resume;
    bool m_keyboard = false;
    bool m_pending = false;
};

} // namespace

QString withShortcut(const QString &shortcut, const QString &text)
{
    const QString s = shortcut.trimmed(), t = text.trimmed();
    return s.isEmpty() ? t : QStringLiteral("(%1) %2").arg(s, t);
}

static QString tooltipRule()
{
    return QStringLiteral(
               "QToolTip { background-color: %1; color: %2; border: 1px solid %3;"
               " border-radius: 4px; padding: 4px 6px; font-size: 12px; }")
        .arg(kMenuBg, kText, kMenuBorder);
}

QString globalStyleSheet()
{
    return QStringLiteral(R"(
QWidget { background-color: %BG%; color: %TEXT%; font-size: 14px; }
QMainWindow, QDialog { background-color: %BG%; }
QLabel { background-color: transparent; }
QHeaderView::section {
    background-color: %RAISED%; color: %TEXT%; padding: 6px 3px; border: none;
    border-right: 1px solid %BG%; border-bottom: 1px solid %BG%; font-weight: normal;
}
QHeaderView::up-arrow, QHeaderView::down-arrow { image: none; width: 0px; height: 0px; }
QLineEdit, QPlainTextEdit, QTextEdit {
    background-color: %INPUT%; color: %INPUTTEXT%; border: 1px solid %INPUTBORDER%;
    border-radius: %R%px; padding: 5px; selection-background-color: %ACCENT%; selection-color: %ACCENTTEXT%;
}
QLineEdit:focus { border: 1px solid %ACCENT%; }
QLineEdit:disabled { background-color: %INPUTDISABLED%; color: %INPUTDISABLEDTEXT%; }
QScrollArea { border: none; }
QAbstractScrollArea::corner { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; border: none; width: 12px; margin: 0px; }
QScrollBar:horizontal { background: transparent; border: none; height: 12px; margin: 0px; }
QScrollBar::handle:vertical { background-color: %SCROLL%; border-radius: 4px; margin: 2px; min-height: 24px; }
QScrollBar::handle:horizontal { background-color: %SCROLL%; border-radius: 4px; margin: 2px; min-width: 24px; }
QScrollBar::handle:hover { background-color: %SCROLLHOVER%; }
QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page {
    background: transparent; border: none; width: 0px; height: 0px;
}
QPushButton {
    background-color: %RAISED%; color: %TEXT%; padding: 6px; border-radius: %R%px;
    border: 1px solid %BORDER%; outline: none;
}
QPushButton:hover { background-color: %RAISEDHOVER%; }
QPushButton[tab_focus="true"] { background-color: %RAISEDHOVER%; }
QPushButton:pressed { background-color: %PRESSED%; }
QPushButton:checked { background-color: %RAISEDHOVER%; }
QPushButton:disabled { color: %DISABLEDTEXT%; background-color: %DISABLEDBG%; border-color: %BORDERSOFT%; }
QToolButton {
    background-color: %RAISED%; border: 1px solid %BORDER%; border-radius: %R%px; padding: 4px;
}
QToolButton:hover { background-color: %RAISEDHOVER%; }
QToolButton[tab_focus="true"] { background-color: %RAISEDHOVER%; }
QToolButton:pressed { background-color: %PRESSED%; }
QSplitter::handle { background: transparent; }
QSplitter::handle:hover { background: %BORDERSOFT%; }
QProgressBar {
    border: none; border-radius: 4px; background-color: %SURFACE%; text-align: left;
    padding: 0px; font-size: 11px; min-height: 18px; max-height: 18px;
}
QProgressBar::chunk { background-color: %GREEN%; border-radius: 4px; }
QMessageBox QLabel { font-size: 14px; }
QCheckBox { background: transparent; spacing: 6px; }
)")
               .replace(QLatin1String("%INPUTBORDER%"), kInputBorder)
               .replace(QLatin1String("%INPUTDISABLEDTEXT%"), kInputDisabledText)
               .replace(QLatin1String("%INPUTDISABLED%"), kInputDisabled)
               .replace(QLatin1String("%ACCENTTEXT%"), kAccentText)
               .replace(QLatin1String("%SCROLLHOVER%"), kScrollHandleHover)
               .replace(QLatin1String("%SCROLL%"), kScrollHandle)
               .replace(QLatin1String("%DISABLEDTEXT%"), kDisabledText)
               .replace(QLatin1String("%DISABLEDBG%"), kDisabledBg)
               .replace(QLatin1String("%BG%"), kBg)
               .replace(QLatin1String("%TEXT%"), kText)
               .replace(QLatin1String("%RAISEDHOVER%"), kRaisedHover)
               .replace(QLatin1String("%RAISED%"), kRaised)
               .replace(QLatin1String("%PRESSED%"), kRaisedPressed)
               .replace(QLatin1String("%BORDERSOFT%"), kBorderSoft)
               .replace(QLatin1String("%BORDER%"), kBorder)
               .replace(QLatin1String("%INPUTTEXT%"), kInputText)
               .replace(QLatin1String("%INPUT%"), kInput)
               .replace(QLatin1String("%ACCENT%"), kAccent)
               .replace(QLatin1String("%SURFACE%"), kSurface)
               .replace(QLatin1String("%GREEN%"), kGreen)
               .replace(QLatin1String("%R%"), QString::number(kRadius))
           + tooltipRule() + menuStyle();
}

namespace {
Scheme g_scheme = Scheme::Dark;
}

Scheme scheme() { return g_scheme; }

void setScheme(Scheme value)
{
    g_scheme = value;
    const bool light = value == Scheme::Light;
    auto set = [light](QString &target, const char *dark, const char *lightValue) {
        target = QString::fromLatin1(light ? lightValue : dark);
    };
    //   Rolle           dunkel      hell
    set(kBg,            "#2c3e50", "#e9eef3");
    set(kSurface,       "#34495e", "#ffffff");
    set(kSurfaceHover,  "#46627c", "#e4eef6");
    set(kRaised,        "#4a5f73", "#dde5ed");
    set(kRaisedHover,   "#62809c", "#cbd8e4");
    set(kRaisedPressed, "#7f8c8d", "#b4c4d3");
    set(kBorder,        "#566573", "#b9c5d0");
    set(kBorderSoft,    "#41576c", "#cfd8e1");
    set(kText,          "#ecf0f1", "#1f2d3a");
    set(kMuted,         "#95a5a6", "#6a7a89");
    set(kAccent,        "#3daee9", "#1f8fd6");
    set(kInput,         "#c3e3ed", "#ffffff");
    set(kInputText,     "#2c3e50", "#1f2d3a");
    set(kDanger,        "#e74c3c", "#d64533");
    set(kDangerHover,   "#c0392b", "#b53626");
    set(kYellow,        "#f1c40f", "#c99700");
    set(kGreen,         "#27ae60", "#239a55");
    set(kMenuBg,        "#1f2c39", "#ffffff");
    set(kMenuBorder,    "#4d6278", "#b9c5d0");
    set(kCard,          "#31465a", "#f6f8fa");
    set(kSelection,     "#3daee9", "#cfe8f9");
    set(kSelectionText, "#000000", "#10202e");
    set(kRowHover,      "#3d566e", "#edf3f8");
    set(kGrid,          "#41576c", "#e3e9ef");
    set(kHeaderBg,      "#3a5068", "#eef2f6");
    set(kHeaderText,    "#aebdca", "#5a6b7b");
    set(kFocusRing,     "#eef7fc", "#1f6fa8");
    set(kOnColor,       "#ecf0f1", "#ffffff");
    set(kAccentText,    "#000000", "#ffffff");
    set(kGreenHover,    "#2ecc71", "#2bb363");
    set(kGreenPressed,  "#58d68d", "#1d8548");
    set(kRedHover,      "#ec7063", "#e25a49");
    set(kRedPressed,    "#f1948a", "#b53626");
    set(kInactiveText,  "#7f8c8d", "#98a5b1");
    set(kInactiveBorder,"#3d566e", "#d5dde5");
    set(kDisabledBg,    "#37495b", "#e6ebf0");
    set(kDisabledText,  "#8798a6", "#98a5b1");
    set(kInputBorder,   "transparent", "#b9c5d0");
    set(kInputDisabled, "#8fa9b3", "#eef1f4");
    set(kInputDisabledText, "#51606b", "#8a97a3");
    set(kScrollHandle,  "#6b849c", "#b4c1cd");
    set(kScrollHandleHover, "#8aa3ba", "#8fa1b2");
    set(kCheckPartial,  "#6b849c", "#7b8fa3");
    set(kProgress,      "#738ea6", "#b5d2ea");
    set(kExclude,       "#7b4fd1", "#7b4fd1");
    set(kExcludeHover,  "#9468dd", "#9468dd");
    set(kTagChip,       "#2980b9", "#2980b9");
    set(kTagChipBorder, "#3498db", "#3498db");
    set(kHotkey,        "#f1c40f", "#9a6500");
    set(kReaderText,    "#c3e3ed", "#1f2d3a");
    set(kTabIdle,       "#2c3e50", "#e9eef3");
    set(kTabHover,      "#34495e", "#dde5ed");
    set(kTabSelected,   "#566573", "#c9d6e2");
}

void applyTo(QApplication &app)
{
    app.installEventFilter(new FocusTracker(&app));
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QPalette p;
    p.setColor(QPalette::Window, QColor(kBg));
    p.setColor(QPalette::WindowText, QColor(kText));
    p.setColor(QPalette::Base, QColor(kSurface));
    p.setColor(QPalette::AlternateBase, QColor(kSurface));
    p.setColor(QPalette::Text, QColor(kText));
    p.setColor(QPalette::Button, QColor(kRaised));
    p.setColor(QPalette::ButtonText, QColor(kText));
    p.setColor(QPalette::Highlight, QColor(kAccent));
    p.setColor(QPalette::HighlightedText, QColor(kSelectionText));
    p.setColor(QPalette::ToolTipBase, QColor(kMenuBg));
    p.setColor(QPalette::ToolTipText, QColor(kText));
    p.setColor(QPalette::PlaceholderText, QColor(kMuted));
    app.setPalette(p);
    QFont f = app.font();
    for (const QString &family : {QStringLiteral("Inter"), QStringLiteral("Segoe UI Variable"),
                                  QStringLiteral("Segoe UI"), QStringLiteral("Noto Sans")}) {
        if (QFontDatabase::hasFamily(family)) {
            f.setFamily(family);
            break;
        }
    }
    app.setFont(f);
    app.setStyleSheet(globalStyleSheet());
}

QString buttonStyle(const QString &background, const QString &hover, const QString &pressed,
                    const QString &color, const QString &disabledColor)
{
    // Rand eine Spur vom Grund abgesetzt: im dunklen Schema heller, im hellen dunkler.
    const QColor base(background);
    const QString border = base.alpha() == 0 ? QStringLiteral("transparent")
                                             : (isLight() ? base.darker(114) : base.lighter(118)).name();
    return QStringLiteral(
               "QPushButton { background-color: %1; color: %4; padding: 6px; border-radius: %6px;"
               " border: 1px solid %7; outline: none; }"
               "QPushButton[compact_button=\"true\"] { font-size: 12px; padding: 3px 4px; }"
               "QPushButton:hover { background-color: %2; }"
               "QPushButton[tab_focus=\"true\"] { background-color: %2; }"
               "QPushButton:pressed { background-color: %3; }"
               "QPushButton:disabled { background-color: %1; color: %5; border: 1px solid %7; }")
        .arg(background, hover, pressed, color, disabledColor.isEmpty() ? color : disabledColor)
        .arg(kRadius)
        .arg(border);
}

QString buttonStyle(ButtonRole role)
{
    switch (role) {
    case ButtonRole::Green:
        return buttonStyle(kGreen, kGreenHover, kGreenPressed, kOnColor);
    case ButtonRole::Red:
        return buttonStyle(kDanger, kRedHover, kRedPressed, kOnColor);
    case ButtonRole::Inactive: {
        // Ohne eigene Fläche, damit der Knopf auf jedem Grund (Fenster, Karte) gleich zurücktritt.
        const QString none = QStringLiteral("transparent");
        return buttonStyle(none, none, none, kInactiveText, kInactiveText)
               + QStringLiteral("QPushButton, QPushButton:disabled { border: 1px solid %1; }").arg(kInactiveBorder);
    }
    case ButtonRole::Neutral:
        break;
    }
    return buttonStyle(kRaised, kRaisedHover, kRaisedPressed);
}

QColor buttonTextColor(ButtonRole role)
{
    switch (role) {
    case ButtonRole::Green:
    case ButtonRole::Red:
        return QColor(kOnColor);
    case ButtonRole::Inactive:
        return QColor(kInactiveText);
    case ButtonRole::Neutral:
        break;
    }
    return QColor(kText);
}

void setButtonRole(QAbstractButton *button, ButtonRole role)
{
    if (!button || button->property("jv_role").toInt() == int(role) + 1)
        return;
    button->setProperty("jv_role", int(role) + 1);
    button->setStyleSheet(buttonStyle(role));
}

QString lineEditStyle()
{
    return QStringLiteral(
               "QLineEdit { background-color: %1; border: 1px solid %5; border-radius: %3px;"
               " color: %2; padding: 5px; } QLineEdit:focus { border: 1px solid %4; }")
        .arg(kInput, kInputText)
        .arg(kRadius)
        .arg(kAccent, kInputBorder);
}

QString menuStyle()
{
    return QStringLiteral(
               "QMenu { background-color: %1; color: %2; border: 1px solid %3; border-radius: 8px; padding: 5px; }"
               "QMenu::item { background: transparent; padding: 5px 22px 5px 10px; border-radius: 4px; margin: 0px 1px; }"
               "QMenu::item:selected { background-color: %4; color: %5; }"
               "QMenu::item:disabled { color: %6; background: transparent; }"
               "QMenu::separator { height: 1px; background: %3; margin: 5px 6px; }"
               "QMenu::icon { padding-left: 8px; }"
               "QMenu::right-arrow { width: 8px; height: 8px; margin-right: 6px; }")
        .arg(kMenuBg, kText, kMenuBorder, kSelection, kSelectionText, kInactiveText);
}

void styleMenu(QMenu *menu)
{
    if (!menu)
        return;
    // Abgerundete Ecken brauchen ein durchscheinendes Fenster ohne Systemrahmen.
    menu->setWindowFlag(Qt::FramelessWindowHint, true);
    menu->setWindowFlag(Qt::NoDropShadowWindowHint, true);
    menu->setAttribute(Qt::WA_TranslucentBackground, true);
    // Eigenes Stylesheet: sonst erbt das Menü Angaben seines Elternteils (etwa "background: transparent")
    // und stünde ohne Hintergrund über dem, was darunter liegt.
    if (menu->styleSheet().isEmpty())
        menu->setStyleSheet(menuStyle());
}

QString subControlStyle(const QString &textColor, int fontSize)
{
    QString extra;
    if (!textColor.isEmpty())
        extra += QStringLiteral(" color: %1;").arg(textColor);
    if (fontSize > 0)
        extra += QStringLiteral(" font-size: %1px;").arg(fontSize);
    // Unter der Maus: ein Hauch der Schriftfarbe des Eingabefelds.
    const QColor ink(kInputText);
    return QStringLiteral(
               "QToolButton { border: none; background: transparent; padding: 0px;%1 }"
               "QToolButton:hover { background: rgba(%3,%4,%5,0.10); border-radius: 3px; }"
               "QToolButton[tab_focus=\"true\"] { border: 1px dashed %2; border-radius: 2px; }")
        .arg(extra, kInactiveText)
        .arg(ink.red())
        .arg(ink.green())
        .arg(ink.blue());
}

QString tagChipStyle()
{
    return QStringLiteral(
               "#TagChip { background-color: %1; border: 1px solid %2; border-radius: 12px; }"
               "#TagChip QLabel { font-weight: bold; color: %3; background: transparent; border: none; }")
        .arg(kTagChip, kTagChipBorder, kOnColor);
}

QString processListStyle(bool dropActive)
{
    const QString bg = dropActive ? kSurfaceHover : kSurface;
    return QStringLiteral(
               "QListWidget { background-color: %1; border: none; border-radius: %2px; outline: none; }"
               "QListWidget::item { border: none; padding: 0px; }"
               "QListWidget::item:selected { background-color: %3; color: %4; }")
        .arg(bg)
        .arg(kRadius)
        .arg(kSelection, kSelectionText);
}

QPixmap trianglePixmap(const QString &direction, const QColor &color, int width, int height)
{
    QPixmap canvas(width, height);
    canvas.fill(Qt::transparent);
    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    QPolygonF points;
    if (direction == QLatin1String("up"))
        points << QPointF(width / 2.0, 0.5) << QPointF(0, height - 1.5) << QPointF(width, height - 1.5);
    else if (direction == QLatin1String("left"))
        points << QPointF(0.5, height / 2.0) << QPointF(width - 0.5, 0) << QPointF(width - 0.5, height);
    else if (direction == QLatin1String("right"))
        points << QPointF(width - 0.5, height / 2.0) << QPointF(0.5, 0) << QPointF(0.5, height);
    else
        points << QPointF(0, 1.5) << QPointF(width, 1.5) << QPointF(width / 2.0, height - 0.5);
    p.drawPolygon(points);
    return canvas;
}

static QPixmap canvas(int size, qreal dpr = 2.0)
{
    QPixmap pm(int(size * dpr), int(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    return pm;
}

QIcon clearIcon(int size, const QColor &color)
{
    QPixmap pm = canvas(size);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(3.5, 3.5), QPointF(size - 3.5, size - 3.5));
    p.drawLine(QPointF(size - 3.5, 3.5), QPointF(3.5, size - 3.5));
    return QIcon(pm);
}

QIcon tintedIcon(const QIcon &source, const QColor &color, int size)
{
    if (source.isNull())
        return {};
    QPixmap src = source.pixmap(size, size);
    if (src.isNull())
        return source;
    QPainter p(&src);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(src.rect(), color);
    p.end();
    return QIcon(src);
}

QIcon folderIcon(const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color.darker(125));
    p.drawRoundedRect(QRectF(1, 2.5, 7, 4), 1.2, 1.2);
    p.drawRoundedRect(QRectF(1, 4, 14, 9.5), 1.6, 1.6);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(1, 6, 14, 7.5), 1.6, 1.6);
    return QIcon(pm);
}

QIcon reloadIcon(const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(2.5, 2.5, 11, 11), 40 * 16, 280 * 16);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPolygon(QPolygonF() << QPointF(13.9, 1.2) << QPointF(14.4, 6.6) << QPointF(9.6, 5.0));
    return QIcon(pm);
}

QIcon saveIcon(const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    QPainterPath body;
    body.moveTo(2, 3.2);
    body.quadTo(2, 2, 3.2, 2);
    body.lineTo(11.4, 2);
    body.lineTo(14, 4.6);
    body.lineTo(14, 12.8);
    body.quadTo(14, 14, 12.8, 14);
    body.lineTo(3.2, 14);
    body.quadTo(2, 14, 2, 12.8);
    body.closeSubpath();
    p.drawPath(body);
    p.setCompositionMode(QPainter::CompositionMode_Clear);
    p.drawRect(QRectF(4.6, 2, 5.6, 3.6));
    p.drawRoundedRect(QRectF(4.4, 8.2, 7.2, 5.8), 0.8, 0.8);
    return QIcon(pm);
}

QIcon trashIcon(const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(QPointF(2.5, 4.2), QPointF(13.5, 4.2));
    p.drawLine(QPointF(6.2, 2.2), QPointF(9.8, 2.2));
    QPainterPath bin;
    bin.moveTo(3.8, 4.4);
    bin.lineTo(4.6, 13.6);
    bin.lineTo(11.4, 13.6);
    bin.lineTo(12.2, 4.4);
    p.drawPath(bin);
    p.drawLine(QPointF(6.6, 6.6), QPointF(6.8, 11.4));
    p.drawLine(QPointF(9.4, 6.6), QPointF(9.2, 11.4));
    return QIcon(pm);
}

QIcon broomIcon(const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(13.2, 2.2), QPointF(7.8, 8.0));
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPolygon(QPolygonF() << QPointF(6.2, 7.0) << QPointF(9.0, 9.6) << QPointF(5.6, 14.2)
                              << QPointF(1.6, 10.6));
    return QIcon(pm);
}

QIcon pencilIcon(const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPolygon(QPolygonF() << QPointF(10.6, 2.4) << QPointF(13.6, 5.4) << QPointF(6.0, 13.0)
                              << QPointF(3.0, 10.0));
    p.setBrush(color.darker(isLight() ? 170 : 300)); // Spitze: dunklere Spielart der Stiftfarbe
    p.drawPolygon(QPolygonF() << QPointF(2.6, 10.6) << QPointF(5.4, 13.4) << QPointF(1.8, 14.2));
    return QIcon(pm);
}

QIcon undoIcon(bool redo, const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    if (redo) {
        p.translate(16, 0);
        p.scale(-1, 1);
    }
    p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(3, 3.5, 10, 10), 110 * 16, -290 * 16);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPolygon(QPolygonF() << QPointF(1.4, 3.0) << QPointF(6.8, 2.4) << QPointF(5.2, 7.4));
    return QIcon(pm);
}

QIcon colorBarIcon(const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(5.5, 1, 5, 14), 2, 2);
    return QIcon(pm);
}

// Gleiches Bild für alle Zustände: Qt soll gesperrte Knöpfe nicht zusätzlich ausgrauen.
static QIcon solidIcon(const QPixmap &pm)
{
    QIcon icon;
    for (QIcon::Mode mode : {QIcon::Normal, QIcon::Disabled, QIcon::Active, QIcon::Selected})
        icon.addPixmap(pm, mode);
    return icon;
}

QIcon glyphIcon(Glyph glyph, const QColor &color)
{
    QPixmap pm = canvas(16);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    auto page = [&p](qreal l, qreal t, qreal r, qreal b, qreal fold) {
        QPainterPath outline;
        outline.moveTo(r - fold, t);
        outline.lineTo(l, t);
        outline.lineTo(l, b);
        outline.lineTo(r, b);
        outline.lineTo(r, t + fold);
        outline.closeSubpath();
        outline.moveTo(r - fold, t);
        outline.lineTo(r - fold, t + fold);
        outline.lineTo(r, t + fold);
        p.drawPath(outline);
    };
    switch (glyph) {
    case Glyph::Print: {
        QPainterPath top; // Blatt im Einzug
        top.moveTo(4.8, 5.6);
        top.lineTo(4.8, 2.2);
        top.lineTo(11.2, 2.2);
        top.lineTo(11.2, 5.6);
        p.drawPath(top);
        QPainterPath body; // Gehäuse, unten für das Ausgabeblatt offen
        body.moveTo(4.6, 11.4);
        body.lineTo(3.2, 11.4);
        body.quadTo(2.0, 11.4, 2.0, 10.2);
        body.lineTo(2.0, 6.9);
        body.quadTo(2.0, 5.7, 3.2, 5.7);
        body.lineTo(12.8, 5.7);
        body.quadTo(14.0, 5.7, 14.0, 6.9);
        body.lineTo(14.0, 10.2);
        body.quadTo(14.0, 11.4, 12.8, 11.4);
        body.lineTo(11.4, 11.4);
        p.drawPath(body);
        p.drawRect(QRectF(4.8, 9.2, 6.4, 4.6));
        break;
    }
    case Glyph::PdfConvert: {
        QPainterPath sheet; // Blatt mit Eselsohr, rechts unten offen für den Pfeil
        sheet.moveTo(6.4, 13.8);
        sheet.lineTo(2.6, 13.8);
        sheet.lineTo(2.6, 2.2);
        sheet.lineTo(8.2, 2.2);
        sheet.lineTo(11.4, 5.4);
        sheet.lineTo(11.4, 7.2);
        sheet.moveTo(8.2, 2.2);
        sheet.lineTo(8.2, 5.4);
        sheet.lineTo(11.4, 5.4);
        p.drawPath(sheet);
        p.drawLine(QPointF(8.2, 11.0), QPointF(14.0, 11.0));
        QPainterPath head;
        head.moveTo(11.8, 8.7);
        head.lineTo(14.1, 11.0);
        head.lineTo(11.8, 13.3);
        p.drawPath(head);
        break;
    }
    case Glyph::Scan: {
        QPainterPath corners; // Erfassungsrahmen
        const qreal a = 2.2, b = 13.8, k = 3.0;
        corners.moveTo(a, a + k); corners.lineTo(a, a); corners.lineTo(a + k, a);
        corners.moveTo(b - k, a); corners.lineTo(b, a); corners.lineTo(b, a + k);
        corners.moveTo(b, b - k); corners.lineTo(b, b); corners.lineTo(b - k, b);
        corners.moveTo(a + k, b); corners.lineTo(a, b); corners.lineTo(a, b - k);
        p.drawPath(corners);
        p.drawLine(QPointF(4.9, 6.2), QPointF(11.1, 6.2)); // Textzeilen
        p.drawLine(QPointF(4.9, 9.8), QPointF(9.0, 9.8));
        break;
    }
    case Glyph::Rename: {
        QPainterPath pencil;
        pencil.moveTo(10.5, 2.5);
        pencil.lineTo(13.5, 5.5);
        pencil.lineTo(5.7, 13.3);
        pencil.lineTo(2.3, 13.7);
        pencil.lineTo(2.7, 10.3);
        pencil.closeSubpath();
        p.drawPath(pencil);
        p.drawLine(QPointF(8.7, 4.3), QPointF(11.7, 7.3));
        break;
    }
    case Glyph::Delete: {
        p.drawLine(QPointF(2.5, 4.2), QPointF(13.5, 4.2));
        p.drawLine(QPointF(6.2, 2.2), QPointF(9.8, 2.2));
        QPainterPath bin;
        bin.moveTo(3.8, 4.4);
        bin.lineTo(4.6, 13.6);
        bin.lineTo(11.4, 13.6);
        bin.lineTo(12.2, 4.4);
        p.drawPath(bin);
        p.drawLine(QPointF(6.6, 6.6), QPointF(6.8, 11.4));
        p.drawLine(QPointF(9.4, 6.6), QPointF(9.2, 11.4));
        break;
    }
    case Glyph::Text:
        p.drawLine(QPointF(2.6, 3.8), QPointF(13.4, 3.8));
        p.drawLine(QPointF(2.6, 8.0), QPointF(13.4, 8.0));
        p.drawLine(QPointF(2.6, 12.2), QPointF(9.4, 12.2));
        break;
    case Glyph::Preview: {
        page(3.2, 2.2, 12.8, 13.8, 3.4);
        // angedeutetes Bild auf dem Blatt
        QPainterPath hills;
        hills.moveTo(5.4, 11.4);
        hills.lineTo(7.4, 8.6);
        hills.lineTo(8.8, 10.2);
        hills.lineTo(9.8, 9.2);
        hills.lineTo(10.8, 11.4);
        p.setPen(QPen(color, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(hills);
        break;
    }
    case Glyph::Sun: {
        p.drawEllipse(QPointF(8, 8), 2.9, 2.9);
        for (int i = 0; i < 8; ++i) {
            p.save();
            p.translate(8, 8);
            p.rotate(i * 45);
            p.drawLine(QPointF(0, -5.2), QPointF(0, -6.6));
            p.restore();
        }
        break;
    }
    case Glyph::Moon: {
        QPainterPath disc, bite;
        disc.addEllipse(QPointF(7.6, 8.4), 5.6, 5.6);
        bite.addEllipse(QPointF(11.0, 5.4), 5.0, 5.0);
        p.drawPath(disc.subtracted(bite));
        break;
    }
    }
    p.end();
    return solidIcon(pm);
}

void setButtonGlyph(QAbstractButton *button, Glyph glyph, ButtonRole role)
{
    if (!button)
        return;
    const QColor color = buttonTextColor(role);
    const QString key = QString::number(int(glyph)) + color.name();
    if (button->property("jv_glyph").toString() == key)
        return;
    button->setProperty("jv_glyph", key);
    button->setIcon(glyphIcon(glyph, color));
    button->setIconSize(QSize(16, 16));
}

namespace {

// Liegt über dem Inhalt der Karte: deckt die Ecken in der Farbe des Fensters ab und zieht den Rand.
class CardEdge : public QWidget
{
public:
    explicit CardEdge(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath outer, inner;
        outer.addRect(rect());
        inner.addRoundedRect(frame, kCardRadius, kCardRadius);
        p.fillPath(outer.subtracted(inner), QColor(kBg));
        p.setPen(QPen(QColor(kBorderSoft), 1));
        p.drawPath(inner);
    }
};

class Card : public QWidget
{
public:
    Card(bool sunken, QWidget *parent) : QWidget(parent), m_sunken(sunken) { m_edge = new CardEdge(this); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(m_sunken ? kBg : kCard));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), kCardRadius, kCardRadius);
    }
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        m_edge->setGeometry(rect());
        m_edge->raise();
    }
    void childEvent(QChildEvent *event) override
    {
        QWidget::childEvent(event);
        // Später hinzugekommener Inhalt läge sonst über dem Rand.
        if (m_edge && event->added() && event->child() != m_edge)
            QMetaObject::invokeMethod(m_edge, [edge = m_edge] { edge->raise(); }, Qt::QueuedConnection);
    }

private:
    CardEdge *m_edge = nullptr;
    bool m_sunken = false;
};

} // namespace

QWidget *makeCard(bool sunken, QWidget *parent) { return new Card(sunken, parent); }

void paintRemoveButton(QPainter *painter, const QRect &rect, bool hovered)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(hovered ? kDangerHover : kDanger));
    painter->drawEllipse(rect);
    painter->setPen(QPen(Qt::white, 1.4, Qt::SolidLine, Qt::RoundCap));
    const QRectF r = QRectF(rect).adjusted(5, 5, -5, -5);
    painter->drawLine(r.topLeft(), r.bottomRight());
    painter->drawLine(r.topRight(), r.bottomLeft());
    painter->restore();
}

void paintCheckBox(QPainter *painter, const QRect &rect, int state, const QColor &frame)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
    if (state == 0) {
        painter->setPen(QPen(frame, 1.2));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(r, 3, 3);
    } else {
        painter->setPen(Qt::NoPen);
        painter->setBrush(state == 2 ? QColor(kCheckPartial) : QColor(kAccent));
        painter->drawRoundedRect(r, 3, 3);
        painter->setPen(QPen(QColor(state == 2 ? kOnColor : kAccentText), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (state == 2) {
            painter->drawLine(QPointF(r.left() + 3.5, r.center().y()), QPointF(r.right() - 3.5, r.center().y()));
        } else {
            QPainterPath tick;
            tick.moveTo(r.left() + r.width() * 0.24, r.top() + r.height() * 0.54);
            tick.lineTo(r.left() + r.width() * 0.43, r.top() + r.height() * 0.72);
            tick.lineTo(r.left() + r.width() * 0.77, r.top() + r.height() * 0.30);
            painter->drawPath(tick);
        }
    }
    painter->restore();
}

void paintPlaceholder(QPainter *painter, const QRect &rect, const QString &text)
{
    painter->save();
    painter->setPen(QColor(kMuted));
    QFont f = painter->font();
    f.setItalic(true);
    painter->setFont(f);
    painter->drawText(rect, Qt::AlignCenter | Qt::TextWordWrap, text);
    painter->restore();
}

void paintFocusFrame(QPainter *painter, const QRect &rect)
{
    if (rect.width() <= 4 || rect.height() <= 4)
        return;
    // Heller, durchgezogener Ring: auf dunklen wie auf farbigen Knöpfen gleich gut zu sehen.
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(QPen(QColor(kFocusRing), 1.6));
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(QRectF(rect).adjusted(0.8, 0.8, -0.8, -0.8), 4, 4);
    painter->restore();
}

QPushButton *makeRemoveButton(QWidget *parent, const QString &tooltip)
{
    auto *b = new QPushButton(QStringLiteral("✕"), parent);
    b->setFixedSize(16, 16);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::NoFocus);
    b->setStyleSheet(QStringLiteral(
                         "QPushButton { background-color: %1; color: white; font-weight: bold; border: none;"
                         " border-radius: 8px; font-size: 9px; padding: 0px; }"
                         "QPushButton:hover { background-color: %2; }")
                         .arg(kDanger, kDangerHover));
    if (!tooltip.isEmpty())
        b->setToolTip(tooltip);
    return b;
}

namespace {
class ClearButtonPlacer : public QObject
{
public:
    ClearButtonPlacer(QLineEdit *edit, QToolButton *button) : QObject(edit), m_edit(edit), m_button(button)
    {
        edit->installEventFilter(this);
        place();
    }
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::Resize || e->type() == QEvent::Show)
            place();
        return QObject::eventFilter(o, e);
    }

private:
    void place()
    {
        const int size = 16, left = 6;
        m_button->setGeometry(left, qMax(0, (m_edit->height() - size) / 2), size, size);
    }
    QLineEdit *m_edit;
    QToolButton *m_button;
};
} // namespace

QToolButton *attachClearButton(QLineEdit *edit)
{
    auto *button = new QToolButton(edit);
    button->setIcon(clearIcon());
    button->setToolTip(QStringLiteral("Clear"));
    button->setCursor(Qt::ArrowCursor);
    button->setFocusPolicy(Qt::TabFocus);
    button->setStyleSheet(subControlStyle());
    QObject::connect(button, &QToolButton::clicked, edit, &QLineEdit::clear);
    edit->setTextMargins(16 + 6 + 6, 0, 4, 0);
    new ClearButtonPlacer(edit, button);
    return button;
}

} // namespace jv::theme
