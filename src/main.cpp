#include "app/MainWindow.h"
#include "core/Paths.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QFile>
#include <QIcon>
#include <QDropEvent>
#include <QKeySequence>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QWindow>

namespace {

// Entwicklerhilfe: JV_TEST_SCRIPT=<Datei> spielt Zeilen wie "wait 500", "key Ctrl+T", "text abc",
// "click 120 300", "dclick 120 300", "rclick 120 300", "resize 1400 900", "shot /pfad.png", "quit" ab.
// Ziel der Mausbefehle ist das Hauptfenster, bei offenem Dialog oder Menü dieses.
class ScriptRunner : public QObject
{
public:
    ScriptRunner(QWidget *window, const QString &file) : m_window(window)
    {
        QFile f(file);
        if (f.open(QIODevice::ReadOnly))
            m_lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        QTimer::singleShot(600, this, [this] { step(); });
    }

private:
    QWidget *target() const
    {
        if (QWidget *popup = QApplication::activePopupWidget())
            return popup;
        if (QWidget *modal = QApplication::activeModalWidget())
            return modal;
        return m_window;
    }
    void mouse(const QPoint &pos, Qt::MouseButton button, bool dbl)
    {
        QWidget *top = target();
        QWidget *w = top->childAt(pos);
        if (!w)
            w = top;
        if (qEnvironmentVariableIsSet("JV_TEST_VERBOSE"))
            qWarning() << "click" << pos << "->" << top << w;
        const QPointF local = w->mapFrom(top, pos);
        const QPointF global = top->mapToGlobal(pos);
        auto send = [&](QEvent::Type type, Qt::MouseButtons buttons) {
            QMouseEvent e(type, local, global, button, buttons, Qt::NoModifier);
            QApplication::sendEvent(w, &e);
        };
        // Wie bei echten Klicks: der Klick gibt dem ersten dafür empfänglichen Widget den Fokus.
        for (QWidget *f = w; f; f = f->parentWidget()) {
            if (f->isEnabled() && (f->focusPolicy() & Qt::ClickFocus)) {
                f->setFocus(Qt::MouseFocusReason);
                break;
            }
            if (f->isWindow())
                break;
        }
        send(QEvent::MouseButtonPress, button);
        send(QEvent::MouseButtonRelease, Qt::NoButton);
        if (dbl) {
            send(QEvent::MouseButtonDblClick, button);
            send(QEvent::MouseButtonRelease, Qt::NoButton);
        }
        if (button == Qt::RightButton) {
            QContextMenuEvent c(QContextMenuEvent::Mouse, local.toPoint(), global.toPoint());
            QApplication::sendEvent(w, &c);
        }
    }
    void step()
    {
        if (m_lines.isEmpty())
            return;
        // Die Offscreen-Plattform aktiviert das Hauptfenster nach einem Dialog nicht von selbst wieder.
        if (!QApplication::activeWindow() && m_window->windowHandle())
            m_window->windowHandle()->requestActivate();
        const QString line = m_lines.takeFirst().trimmed();
        if (qEnvironmentVariableIsSet("JV_TEST_VERBOSE"))
            qWarning() << "step" << line << "active" << QApplication::activeWindow() << "focus" << QApplication::focusWidget();
        const QString cmd = line.section(QLatin1Char(' '), 0, 0);
        const QString arg = line.section(QLatin1Char(' '), 1);
        const QStringList args = arg.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        int delay = 150;
        if (cmd == QLatin1String("wait")) {
            delay = arg.toInt();
        } else if (cmd == QLatin1String("key")) {
            const QKeyCombination combo = QKeySequence(arg)[0];
            QWidget *w = QApplication::activePopupWidget() ? QApplication::activePopupWidget()
                         : QApplication::focusWidget() ? QApplication::focusWidget() : target();
            // Erst als Kürzel anbieten, dann als Tastendruck – so wie Qt es bei echter Eingabe tut.
            QKeyEvent so(QEvent::ShortcutOverride, combo.key(), combo.keyboardModifiers());
            QApplication::sendEvent(w, &so);
            QTimer::singleShot(0, this, [w = QPointer<QWidget>(w), combo] {
                if (!w)
                    return;
                QKeyEvent press(QEvent::KeyPress, combo.key(), combo.keyboardModifiers());
                QApplication::sendEvent(w, &press);
                QKeyEvent release(QEvent::KeyRelease, combo.key(), combo.keyboardModifiers());
                if (w)
                    QApplication::sendEvent(w, &release);
            });
        } else if (cmd == QLatin1String("text")) {
            if (QWidget *w = QApplication::focusWidget()) {
                QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, arg);
                QApplication::sendEvent(w, &press);
            }
        } else if (cmd == QLatin1String("click") && args.size() == 2) {
            QTimer::singleShot(0, this, [this, args] { mouse({args[0].toInt(), args[1].toInt()}, Qt::LeftButton, false); });
        } else if (cmd == QLatin1String("dclick") && args.size() == 2) {
            QTimer::singleShot(0, this, [this, args] { mouse({args[0].toInt(), args[1].toInt()}, Qt::LeftButton, true); });
        } else if (cmd == QLatin1String("rclick") && args.size() == 2) {
            QTimer::singleShot(0, this, [this, args] { mouse({args[0].toInt(), args[1].toInt()}, Qt::RightButton, false); });
        } else if (cmd == QLatin1String("drop") && args.size() >= 3) {
            // drop x y /pfad/zur/datei  – legt eine Datei wie per Ziehen und Ablegen ab
            const QPoint pos(args[0].toInt(), args[1].toInt());
            const QString file = arg.section(QLatin1Char(' '), 2);
            QTimer::singleShot(0, this, [this, pos, file] {
                QWidget *top = target();
                QWidget *w = top->childAt(pos);
                QMimeData mime;
                mime.setUrls({QUrl::fromLocalFile(file)});
                for (; w; w = w->parentWidget()) {
                    if (!w->acceptDrops())
                        continue;
                    const QPoint local = w->mapFrom(top, pos);
                    QDragEnterEvent enter(local, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(w, &enter);
                    QDropEvent drop(QPointF(local), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(w, &drop);
                    break;
                }
            });
        } else if (cmd == QLatin1String("resize") && args.size() == 2) {
            m_window->resize(args[0].toInt(), args[1].toInt());
        } else if (cmd == QLatin1String("geom")) {
            qWarning() << "GEOM" << arg << m_window->frameGeometry() << m_window->geometry() << "max" << m_window->isMaximized();
        } else if (cmd == QLatin1String("maximize")) {
            m_window->showMaximized();
        } else if (cmd == QLatin1String("shot")) {
            target()->grab().save(arg);
        } else if (cmd == QLatin1String("quit")) {
            QTimer::singleShot(0, m_window, [w = m_window] { w->close(); QApplication::quit(); });
            return;
        }
        QTimer::singleShot(delay, this, [this] { step(); });
    }

    QWidget *m_window;
    QStringList m_lines;
};

} // namespace

int main(int argc, char **argv)
{
#ifdef Q_OS_LINUX
    // Unter Wayland darf ein Programm sein Fenster nicht selbst platzieren; beim Einklappen der Vorschau
    // rutschte die Liste deshalb in die Mitte. Über XWayland bleibt sie an ihrem Platz.
    // Abschalten mit JV_NATIVE_WAYLAND=1; eine ausdrücklich gesetzte QT_QPA_PLATFORM hat Vorrang.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM") && !qEnvironmentVariableIsSet("JV_NATIVE_WAYLAND")
        && qEnvironmentVariableIsSet("WAYLAND_DISPLAY") && qEnvironmentVariableIsSet("DISPLAY"))
        qputenv("QT_QPA_PLATFORM", "xcb");
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationDisplayName(QStringLiteral("JusticeViewer"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icon.png")));
    // Farbschema aus der Konfiguration; es gilt für die ganze Sitzung (Umschalten startet das Programm neu).
    const bool light = jv::loadConfig().value(QStringLiteral("color_scheme")).toString() == QLatin1String("light");
    jv::theme::setScheme(light ? jv::theme::Scheme::Light : jv::theme::Scheme::Dark);
    jv::theme::applyTo(app);

    jv::MainWindow window;
    window.show();
    const QString script = qEnvironmentVariable("JV_TEST_SCRIPT");
    if (!script.isEmpty())
        new ScriptRunner(&window, script);
    return app.exec();
}
