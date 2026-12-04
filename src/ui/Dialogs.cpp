#include "Dialogs.h"

#include "Theme.h"

#include <QCheckBox>
#include <QDialog>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

namespace jv::dialogs {

namespace {

constexpr int kWrapWidth = 560;       // ab dieser Breite wird der Meldungstext umbrochen
constexpr int kButtonMinWidth = 88;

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
        return QSize(kPad + kBox + kGap + fm.horizontalAdvance(text()) + kPad + 2, qMax(kBox, fm.height()) + 6);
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
        p.setPen(QColor(theme::kText));
        p.drawText(QRect(box.right() + 1 + kGap, 0, width(), height()), Qt::AlignLeft | Qt::AlignVCenter, text());
        if (hasFocus() && m_keyboardFocus)
            theme::paintFocusFrame(&p, rect().adjusted(0, 0, -1, -1));
    }

private:
    static constexpr int kBox = 14, kGap = 6, kPad = 3;
    bool m_keyboardFocus = false;
};

struct BoxSpec {
    QStyle::StandardPixmap icon = QStyle::SP_MessageBoxInformation;
    QString title;
    QString text;
    bool richText = false;
    QStringList buttons;
    int defaultButton = 0;
    int escapeButton = 0;            // Ergebnis bei Esc / Schließen
    int buttonMinWidth = kButtonMinWidth;
    int iconSize = 40;
    QSize size;                      // leer: Größe folgt dem Inhalt
    QString checkBoxText;            // leer: kein Kästchen
    bool *checked = nullptr;
};

// Gemeinsamer Aufbau aller Meldungen: Symbol und Text, darunter rechtsbündig die Knöpfe
// in genau der angegebenen Reihenfolge. Rückgabe: Index des gedrückten Knopfs.
int runBox(QWidget *parent, const BoxSpec &spec)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(spec.title);
    dialog.setModal(true);

    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 18, 18, 14);
    layout->setSpacing(14);

    auto *top = new QHBoxLayout;
    top->setSpacing(14);
    auto *icon = new QLabel(&dialog);
    icon->setPixmap(dialog.style()->standardIcon(spec.icon, nullptr, &dialog).pixmap(spec.iconSize, spec.iconSize));
    icon->setFixedSize(spec.iconSize, spec.iconSize);
    top->addWidget(icon, 0, Qt::AlignTop);
    auto *label = new QLabel(&dialog);
    label->setTextFormat(spec.richText ? Qt::RichText : Qt::PlainText);
    label->setText(spec.text);
    label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    label->setMinimumHeight(spec.iconSize);
    if (spec.size.isValid()) {
        label->setWordWrap(true);
    } else if (label->sizeHint().width() > kWrapWidth) {
        label->setWordWrap(true);
        label->setMinimumWidth(kWrapWidth);
    }
    top->addWidget(label, 1);
    layout->addLayout(top, 1);

    auto *bottom = new QHBoxLayout;
    bottom->setSpacing(8);
    bottom->addStretch(1);
    CheckLabel *check = nullptr;
    if (!spec.checkBoxText.isEmpty()) {
        check = new CheckLabel(spec.checkBoxText, &dialog);
        bottom->addWidget(check);
        bottom->addSpacing(4);
    }
    int clicked = -1;
    QPushButton *defaultButton = nullptr;
    for (int i = 0; i < spec.buttons.size(); ++i) {
        auto *button = new QPushButton(spec.buttons.at(i), &dialog);
        button->setMinimumWidth(spec.buttonMinWidth);
        button->setAutoDefault(true);
        QObject::connect(button, &QPushButton::clicked, &dialog, [&dialog, &clicked, i] {
            clicked = i;
            dialog.accept();
        });
        bottom->addWidget(button);
        if (i == spec.defaultButton)
            defaultButton = button;
    }
    layout->addLayout(bottom);

    if (defaultButton) {
        defaultButton->setDefault(true);
        defaultButton->setFocus();
    }
    if (spec.size.isValid())
        dialog.resize(spec.size);
    else
        layout->setSizeConstraint(QLayout::SetFixedSize);

    dialog.exec();
    if (spec.checked)
        *spec.checked = clicked >= 0 && check && check->isChecked();
    return clicked >= 0 ? clicked : spec.escapeButton;
}

void message(QWidget *parent, QStyle::StandardPixmap icon, const QString &title, const QString &text, bool richText)
{
    BoxSpec spec;
    spec.icon = icon;
    spec.title = title;
    spec.text = text;
    spec.richText = richText;
    spec.buttons = {QStringLiteral("OK")};
    runBox(parent, spec);
}

OverwriteAnswer askOverwriteLike(QWidget *parent, const QString &title, const QString &html, const QSize &size,
                                 bool allowApplyAll)
{
    BoxSpec spec;
    spec.icon = QStyle::SP_MessageBoxWarning;
    spec.iconSize = 36;
    spec.title = title;
    spec.text = html;
    spec.richText = true;
    spec.buttons = {QStringLiteral("Overwrite"), QStringLiteral("No"), QStringLiteral("Cancel")};
    spec.defaultButton = 2;
    spec.escapeButton = 2;
    spec.buttonMinWidth = 120;
    spec.size = size;
    if (allowApplyAll)
        spec.checkBoxText = QStringLiteral("all");
    bool all = false;
    spec.checked = &all;

    OverwriteAnswer answer;
    switch (runBox(parent, spec)) {
    case 0:
        answer.action = OverwriteAnswer::Overwrite;
        answer.applyAll = all;
        break;
    case 1:
        answer.action = OverwriteAnswer::Skip;
        answer.applyAll = all;
        break;
    default:
        break;   // Cancel oder geschlossen: applyAll bleibt false
    }
    return answer;
}

QString baseName(const QString &path)
{
    return QFileInfo(path).fileName();
}

} // namespace

void info(QWidget *parent, const QString &title, const QString &text, bool richText)
{
    message(parent, QStyle::SP_MessageBoxInformation, title, text, richText);
}

void warning(QWidget *parent, const QString &title, const QString &text, bool richText)
{
    message(parent, QStyle::SP_MessageBoxWarning, title, text, richText);
}

void critical(QWidget *parent, const QString &title, const QString &text)
{
    message(parent, QStyle::SP_MessageBoxCritical, title, text, false);
}

bool question(QWidget *parent, const QString &title, const QString &text, bool richText)
{
    BoxSpec spec;
    spec.icon = QStyle::SP_MessageBoxQuestion;
    spec.title = title;
    spec.text = text;
    spec.richText = richText;
    spec.buttons = {QStringLiteral("Yes"), QStringLiteral("No")};
    spec.defaultButton = 1;
    spec.escapeButton = 1;
    return runBox(parent, spec) == 0;
}

bool confirmYesCancel(QWidget *parent, const QString &title, const QString &text)
{
    BoxSpec spec;
    spec.icon = QStyle::SP_MessageBoxInformation;
    spec.title = title;
    spec.text = text;
    spec.buttons = {QStringLiteral("Yes"), QStringLiteral("Cancel")};
    spec.defaultButton = 1;
    spec.escapeButton = 1;
    return runBox(parent, spec) == 0;
}

OverwriteAnswer askOverwrite(QWidget *parent, const QString &targetPath, bool allowApplyAll)
{
    return askOverwriteLike(parent, QStringLiteral("Overwrite?"),
                            QStringLiteral("File already exists:<br><br><b>%1</b><br><br>Overwrite?")
                                .arg(baseName(targetPath).toHtmlEscaped()),
                            QSize(470, 198), allowApplyAll);
}

OverwriteAnswer askDuplicate(QWidget *parent, const QString &newName, const QString &existingName)
{
    return askOverwriteLike(parent, QStringLiteral("Duplicate File Detected"),
                            QStringLiteral("The file to import<br><b>%1</b><br><br>seems to be a duplicate of<br>"
                                           "<b>%2</b><br><br>Overwrite?")
                                .arg(baseName(newName).toHtmlEscaped(), baseName(existingName).toHtmlEscaped()),
                            QSize(500, 220), true);
}

bool getText(QWidget *parent, const QString &title, const QString &label, QString *text)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setModal(true);

    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 18, 18, 14);
    layout->setSpacing(8);
    layout->addWidget(new QLabel(label, &dialog));
    auto *edit = new QLineEdit(&dialog);
    if (text)
        edit->setText(*text);
    QToolButton *clear = theme::attachClearButton(edit);
    layout->addWidget(edit);
    layout->addStretch(1);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addStretch(1);
    auto *ok = new QPushButton(QStringLiteral("OK"), &dialog);
    auto *cancel = new QPushButton(QStringLiteral("Cancel"), &dialog);
    for (QPushButton *button : {ok, cancel}) {
        button->setMinimumWidth(kButtonMinWidth);
        buttons->addWidget(button);
    }
    layout->addLayout(buttons);

    // Enter im Feld bestätigt immer – auch wenn zuletzt Cancel den Fokus hatte.
    cancel->setAutoDefault(false);
    cancel->setDefault(false);
    ok->setAutoDefault(true);
    ok->setDefault(true);
    QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(clear, &QToolButton::clicked, edit, [edit] { edit->setFocus(); });
    QWidget::setTabOrder(edit, clear);
    QWidget::setTabOrder(clear, ok);
    QWidget::setTabOrder(ok, cancel);

    dialog.resize(800, 200);
    edit->setFocus();
    edit->selectAll();

    if (dialog.exec() != QDialog::Accepted)
        return false;
    if (text)
        *text = edit->text();
    return true;
}

QString successHtml(const QString &intro, const QStringList &paths)
{
    QString html = intro.toHtmlEscaped();
    if (paths.isEmpty() || paths.size() > 10)
        return html;
    QStringList names;
    for (const QString &path : paths)
        names << QStringLiteral("<b>%1</b>").arg(baseName(path).toHtmlEscaped());
    return html + QStringLiteral("<br><br>") + names.join(QStringLiteral("<br>"));
}

int actionBox(QWidget *parent, const QString &title, const QString &html, const QStringList &actionButtons)
{
    BoxSpec spec;
    spec.icon = QStyle::SP_MessageBoxInformation;
    spec.title = title;
    spec.text = html;
    spec.richText = true;
    spec.buttons = actionButtons;
    spec.buttons << QStringLiteral("OK");
    spec.defaultButton = int(actionButtons.size());
    spec.escapeButton = spec.defaultButton;
    const int result = runBox(parent, spec);
    return result == spec.defaultButton ? -1 : result;
}

} // namespace jv::dialogs
