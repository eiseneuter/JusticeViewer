#include "Toast.h"

#include "Theme.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace jv {

namespace {

constexpr int kShadowPad = 12;   // durchsichtiger Rand um die Karte, in dem der Schatten liegt
constexpr int kStripe = 4;       // Farbstreifen links
constexpr int kCardWidth = 380;   // übliche Breite
constexpr int kCardWidthMax = 520; // nur wenn die Aktionsknöpfe sonst nicht passen
constexpr int kMargin = 16;      // Abstand zum Fensterrand bzw. zur Statuszeile
constexpr int kGap = 8;          // Abstand zwischen gestapelten Karten
constexpr int kMaxToasts = 4;
constexpr int kMaxActions = 3;
constexpr int kNameWidth = 300;  // längere Dateinamen werden in der Mitte gekürzt

QColor kindColor(ToastKind kind)
{
    return QColor(kind == ToastKind::Success ? theme::kGreen : theme::kAccent);
}

// Runder Punkt mit Haken (Erfolg) bzw. "i" (Info).
QPixmap kindPixmap(ToastKind kind, int size, qreal dpr)
{
    QPixmap pixmap(QSize(size, size) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(kindColor(kind));
    painter.drawEllipse(QRectF(0, 0, size, size));
    QPen pen(Qt::white, size / 9.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    const qreal s = size;
    if (kind == ToastKind::Success) {
        QPainterPath check;
        check.moveTo(s * 0.28, s * 0.52);
        check.lineTo(s * 0.44, s * 0.68);
        check.lineTo(s * 0.73, s * 0.35);
        painter.drawPath(check);
    } else {
        painter.drawLine(QPointF(s * 0.5, s * 0.46), QPointF(s * 0.5, s * 0.73));
        painter.drawPoint(QPointF(s * 0.5, s * 0.28));
    }
    return pixmap;
}

} // namespace

// ------------------------------------------------------------------------ Toast --

class Toast : public QWidget
{
public:
    Toast(QWidget *parent, ToastKind kind, const QString &title, const QString &html, const QList<ToastAction> &actions,
          int timeoutMs)
        : QWidget(parent), m_kind(kind), m_remaining(timeoutMs)
    {
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::ArrowCursor);

        const bool light = theme::isLight();
        const QString hover = light ? theme::kSurfaceHover : theme::kRaised;
        const QString pressed = light ? theme::kRaisedPressed : theme::kRaisedHover;

        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(kShadowPad + kStripe + 12, kShadowPad + 10, kShadowPad + 8, kShadowPad + 9);
        outer->setSpacing(6);

        auto *top = new QHBoxLayout;
        top->setSpacing(10);
        auto *icon = new QLabel(this);
        icon->setPixmap(kindPixmap(kind, 20, devicePixelRatioF()));
        icon->setFixedSize(20, 20);
        icon->setStyleSheet(QStringLiteral("background: transparent;"));
        top->addWidget(icon, 0, Qt::AlignTop);

        auto *texts = new QVBoxLayout;
        texts->setSpacing(3);
        texts->setContentsMargins(0, 1, 0, 0);
        if (!title.isEmpty()) {
            auto *titleLabel = new QLabel(title, this);
            titleLabel->setTextFormat(Qt::PlainText);
            titleLabel->setStyleSheet(
                QStringLiteral("background: transparent; color: %1; font-weight: bold;").arg(theme::kText));
            texts->addWidget(titleLabel);
        }
        if (!html.isEmpty()) {
            auto *message = new QLabel(html, this);
            message->setTextFormat(Qt::RichText);
            message->setWordWrap(true);
            message->setTextInteractionFlags(Qt::NoTextInteraction);
            message->setStyleSheet(QStringLiteral("background: transparent; color: %1;").arg(theme::kText));
            texts->addWidget(message);
        }
        top->addLayout(texts, 1);

        auto *close = new QToolButton(this);
        close->setText(QStringLiteral("✕"));
        close->setToolTip(QStringLiteral("Dismiss"));
        close->setFocusPolicy(Qt::NoFocus);
        close->setCursor(Qt::PointingHandCursor);
        close->setFixedSize(22, 22);
        close->setStyleSheet(QStringLiteral("QToolButton { background: transparent; border: none; border-radius: 4px;"
                                            " color: %1; font-size: 11px; padding: 0; }"
                                            "QToolButton:hover { background: %2; color: %3; }")
                                 .arg(theme::kMuted, hover, theme::kText));
        connect(close, &QToolButton::clicked, this, [this] { dismiss(); });
        top->addWidget(close, 0, Qt::AlignTop);
        outer->addLayout(top);

        if (!actions.isEmpty()) {
            auto *row = new QHBoxLayout;
            row->setSpacing(2);
            row->setContentsMargins(20 + 10 - 8, 0, 0, 0); // bündig mit dem Text (Knopf hat 8 px Innenrand)
            const QString style = QStringLiteral("QPushButton { background: transparent; border: none; border-radius: 4px;"
                                                 " color: %1; padding: 4px 8px; min-width: 0; }"
                                                 "QPushButton:hover { background: %2; }"
                                                 "QPushButton:pressed { background: %3; }")
                                      .arg(light ? QColor(theme::kAccent).darker(125).name() : theme::kAccent, hover, pressed);
            for (int i = 0; i < actions.size() && i < kMaxActions; ++i) {
                const ToastAction action = actions.at(i);
                auto *button = new QPushButton(action.label, this);
                button->setFocusPolicy(Qt::NoFocus);
                button->setAutoDefault(false);
                button->setCursor(Qt::PointingHandCursor);
                // Fett über die Schrift statt über das Stylesheet, damit die Größenangabe des Knopfs stimmt.
                QFont bold = button->font();
                bold.setBold(true);
                button->setFont(bold);
                button->setStyleSheet(style);
                button->ensurePolished();
                button->setMinimumWidth(button->sizeHint().width()); // nie kürzen, lieber die Karte verbreitern
                connect(button, &QPushButton::clicked, this, [this, callback = action.callback] {
                    // Erst schließen, dann handeln: der Rückruf darf selbst Dialoge öffnen.
                    dismiss();
                    if (callback)
                        callback();
                });
                row->addWidget(button);
            }
            row->addStretch(1);
            outer->addLayout(row);
        }

        m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this, [this] { dismiss(); });

        m_move = new QPropertyAnimation(this, "pos", this);
        m_move->setDuration(180);
        m_move->setEasingCurve(QEasingCurve::OutCubic);
    }

    std::function<void(Toast *)> onClosing; // vom Host gesetzt

    // Breite, die die Karte braucht, damit alle Aktionsknöpfe ungekürzt nebeneinander passen.
    int wantedCardWidth() const { return layout()->minimumSize().width() - 2 * kShadowPad; }

    QSize sizeForCardWidth(int cardWidth) const
    {
        const int width = cardWidth + 2 * kShadowPad;
        const int height = layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width)
                                                         : layout()->totalSizeHint().height();
        return {width, height};
    }

    void placeAt(const QPoint &target, bool animate)
    {
        m_move->stop();
        if (!animate || !isVisible() || pos() == target) {
            move(target);
            return;
        }
        m_move->setStartValue(pos());
        m_move->setEndValue(target);
        m_move->start();
    }

    // Einblenden: kurz von unten hereingleiten und dabei deckend werden.
    void appear(const QPoint &target)
    {
        move(target + QPoint(0, 14));
        show();
        raise();
        fade(0.0, 1.0, 160, false);
        placeAt(target, true);
        startTimer();
    }

    void dismiss()
    {
        if (m_closing)
            return;
        m_closing = true;
        m_timer.stop();
        setAttribute(Qt::WA_TransparentForMouseEvents);
        if (onClosing)
            onClosing(this);
        fade(1.0, 0.0, 140, true);
    }

    bool closing() const { return m_closing; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF card = QRectF(rect()).adjusted(kShadowPad, kShadowPad, -kShadowPad, -kShadowPad);
        const qreal radius = theme::kRadius + 2;
        const bool light = theme::isLight();

        // Weicher Schatten: mehrere, nach außen blasser werdende Ringe, leicht nach unten versetzt.
        painter.setPen(Qt::NoPen);
        const int steps = kShadowPad - 2;
        const qreal strength = light ? 5.0 : 9.0;
        for (int i = steps; i >= 1; --i) {
            const qreal fall = 1.0 - qreal(i) / (steps + 1);
            painter.setBrush(QColor(0, 0, 0, int(strength * fall * fall + 1)));
            painter.drawRoundedRect(card.adjusted(-i, -i + 2, i, i + 2), radius + i, radius + i);
        }

        QPainterPath shape;
        shape.addRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        painter.fillPath(shape, QColor(light ? QStringLiteral("#ffffff") : theme::kMenuBg));
        painter.save();
        painter.setClipPath(shape);
        painter.fillRect(QRectF(card.left(), card.top(), kStripe, card.height()), kindColor(m_kind));
        painter.restore();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(light ? theme::kBorder : theme::kMenuBorder), 1));
        painter.drawPath(shape);
    }

    void enterEvent(QEnterEvent *) override
    {
        // Solange die Maus darauf ruht, läuft die Zeit nicht ab.
        if (m_timer.isActive()) {
            m_remaining = qMax(1500, m_remaining - int(m_clock.elapsed()));
            m_timer.stop();
        }
    }
    void leaveEvent(QEvent *) override { startTimer(); }
    // Klicks nicht an die Widgets darunter durchreichen.
    void mousePressEvent(QMouseEvent *event) override { event->accept(); }
    void mouseReleaseEvent(QMouseEvent *event) override { event->accept(); }
    void mouseDoubleClickEvent(QMouseEvent *event) override { event->accept(); }

private:
    void startTimer()
    {
        if (m_closing || m_remaining <= 0)
            return;
        m_clock.start();
        m_timer.start(m_remaining);
    }

    void fade(qreal from, qreal to, int duration, bool thenDelete)
    {
        // Der Effekt lebt nur während der Blende, damit die Karte sonst unverändert scharf gemalt wird.
        auto *effect = new QGraphicsOpacityEffect(this);
        effect->setOpacity(from);
        setGraphicsEffect(effect); // ersetzt (und löscht) einen noch laufenden Effekt samt Animation
        auto *animation = new QPropertyAnimation(effect, "opacity", effect);
        animation->setDuration(duration);
        animation->setStartValue(from);
        animation->setEndValue(to);
        connect(animation, &QPropertyAnimation::finished, this, [this, effect, thenDelete] {
            if (thenDelete) {
                hide();
                deleteLater();
            } else if (graphicsEffect() == effect) {
                QTimer::singleShot(0, this, [this, effect] {
                    if (graphicsEffect() == effect)
                        setGraphicsEffect(nullptr);
                });
            }
        });
        animation->start();
    }

    ToastKind m_kind;
    int m_remaining;
    bool m_closing = false;
    QTimer m_timer;
    QElapsedTimer m_clock;
    QPropertyAnimation *m_move = nullptr;
};

// -------------------------------------------------------------------- ToastHost --

ToastHost::ToastHost(QWidget *window, QWidget *bottomAnchor) : QObject(window), m_window(window), m_anchor(bottomAnchor)
{
    window->installEventFilter(this);
    if (bottomAnchor)
        bottomAnchor->installEventFilter(this);
}

void ToastHost::showToast(ToastKind kind, const QString &title, const QString &html, const QList<ToastAction> &actions,
                          int timeoutMs)
{
    if (!m_window)
        return;
    while (m_toasts.size() >= kMaxToasts)
        m_toasts.first()->dismiss(); // nimmt sich über onClosing selbst aus der Liste
    auto *toast = new Toast(m_window, kind, title, html, actions, timeoutMs);
    toast->onClosing = [this](Toast *closing) { remove(closing); };
    m_toasts << toast;
    relayout(true);
}

QString ToastHost::fileListHtml(const QString &intro, const QStringList &paths, int maxNames)
{
    QString html = intro.toHtmlEscaped();
    if (paths.isEmpty() || maxNames <= 0)
        return html;
    QFont bold = QApplication::font();
    bold.setBold(true);
    const QFontMetrics metrics(bold);
    QStringList lines;
    for (int i = 0; i < paths.size() && i < maxNames; ++i) {
        const QString name = metrics.elidedText(QFileInfo(paths.at(i)).fileName(), Qt::ElideMiddle, kNameWidth);
        lines << QStringLiteral("<b>%1</b>").arg(name.toHtmlEscaped());
    }
    if (paths.size() > maxNames)
        lines << QStringLiteral("… and %1 more").arg(paths.size() - maxNames);
    return html + QStringLiteral("<br>") + lines.join(QStringLiteral("<br>"));
}

bool ToastHost::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type()) {
    case QEvent::Resize:
    case QEvent::Show:
    case QEvent::Hide:
        if (!m_toasts.isEmpty())
            relayout(false);
        break;
    case QEvent::Move:
        if (watched == m_anchor && !m_toasts.isEmpty())
            relayout(false);
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

void ToastHost::relayout(bool animate)
{
    if (!m_window)
        return;
    int bottom = m_window->height();
    if (m_anchor && m_anchor->isVisibleTo(m_window))
        bottom = m_anchor->mapTo(m_window.data(), QPoint(0, 0)).y();
    bottom -= kMargin;
    const int available = qMax(200, m_window->width() - 2 * kMargin);
    const int right = m_window->width() - kMargin;

    for (int i = int(m_toasts.size()) - 1; i >= 0; --i) {
        Toast *toast = m_toasts.at(i);
        const int cardWidth = qMin(available, qBound(kCardWidth, toast->wantedCardWidth(), kCardWidthMax));
        const QSize size = toast->sizeForCardWidth(cardWidth);
        if (toast->size() != size)
            toast->resize(size);
        const QPoint target(right - cardWidth - kShadowPad, bottom - size.height() + kShadowPad);
        if (toast->isHidden())
            toast->appear(target);
        else
            toast->placeAt(target, animate);
        toast->raise();
        bottom -= size.height() - 2 * kShadowPad + kGap;
    }
}

void ToastHost::remove(Toast *toast)
{
    if (m_toasts.removeOne(toast))
        relayout(true);
}

} // namespace jv
