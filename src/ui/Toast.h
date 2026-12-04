// Kurze, nicht modale Hinweise ("Toasts") unten rechts im Hauptfenster.
// Erfolgsmeldungen blockieren damit nicht mehr; Fragen, Warnungen und Fehler bleiben Dialoge.
#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

class QWidget;

namespace jv {

enum class ToastKind { Success, Info };

// Textknopf auf dem Toast: Klick führt callback aus und schließt den Toast.
struct ToastAction {
    QString label;
    std::function<void()> callback;
};

class Toast;

// Verwaltet die Toasts eines Fensters: Stapeln, Platzieren, Nachführen bei Größenänderung.
// Die Toasts sind Kindwidgets des Fensters, nehmen nie den Tastaturfokus und liegen über allem.
class ToastHost : public QObject
{
    Q_OBJECT
public:
    // bottomAnchor (optional): Widget am unteren Fensterrand (Statuszeile), über dem die Toasts bleiben.
    explicit ToastHost(QWidget *window, QWidget *bottomAnchor = nullptr);

    // html ist Rich-Text (Dateinamen fett); höchstens drei Aktionen werden gezeigt.
    // timeoutMs <= 0: bleibt bis zum Schließen stehen.
    void showToast(ToastKind kind, const QString &title, const QString &html,
                   const QList<ToastAction> &actions = {}, int timeoutMs = 6000);

    // Einleitung plus die ersten maxNames Dateinamen (fett, bei Überlänge gekürzt) und "… and N more".
    static QString fileListHtml(const QString &intro, const QStringList &paths, int maxNames = 3);

    int count() const { return int(m_toasts.size()); }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void relayout(bool animate);
    void remove(Toast *toast);

    QPointer<QWidget> m_window, m_anchor;
    QList<Toast *> m_toasts; // ältester zuerst; der neueste sitzt ganz unten
};

} // namespace jv
