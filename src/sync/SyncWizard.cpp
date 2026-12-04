#include "SyncWizard.h"

#include "SyncSettings.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace jv::sync {

namespace {

QLabel *textLabel(const QString &text, QWidget *parent, const QString &color = QString())
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setTextFormat(Qt::RichText);
    label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    if (!color.isEmpty())
        label->setStyleSheet(QStringLiteral("color: %1;").arg(color));
    return label;
}

QVBoxLayout *cardLayout(QWidget *card)
{
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);
    return layout;
}

const QStringList kTitles{QStringLiteral("Synchronize two computers"), QStringLiteral("Choose a sync password"),
                          QStringLiteral("Allow sync in the firewall")};

} // namespace

SyncWizard::SyncWizard(QWidget *parent, Mode mode) : QDialog(parent), m_mode(mode)
{
    setWindowTitle(mode == Mode::PasswordOnly ? QStringLiteral("Sync Password") : QStringLiteral("Set Up Sync"));
    setModal(true);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(12);

    auto *head = new QHBoxLayout;
    m_title = new QLabel(this);
    m_title->setStyleSheet(QStringLiteral("font-size: 19px; font-weight: 600;"));
    m_step = new QLabel(this);
    m_step->setStyleSheet(QStringLiteral("color: %1;").arg(theme::kMuted));
    head->addWidget(m_title, 1);
    head->addWidget(m_step, 0, Qt::AlignBottom);
    layout->addLayout(head);

    m_stack = new QStackedWidget(this);
    if (mode != Mode::PasswordOnly)
        m_stack->addWidget(buildIntroPage());
    m_stack->addWidget(buildPasswordPage());
    if (mode != Mode::PasswordOnly)
        m_stack->addWidget(buildFirewallPage());
    layout->addWidget(m_stack, 1);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    m_cancel = new QPushButton(QStringLiteral("Cancel"), this);
    m_back = new QPushButton(QStringLiteral("Back"), this);
    m_next = new QPushButton(QStringLiteral("Next"), this);
    for (QPushButton *button : {m_cancel, m_back, m_next})
        button->setMinimumWidth(96);
    m_next->setDefault(true);
    m_cancel->setAutoDefault(false);
    m_back->setAutoDefault(false);
    buttons->addStretch(1);
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_back);
    buttons->addWidget(m_next);
    layout->addLayout(buttons);

    connect(m_cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_back, &QPushButton::clicked, this, [this] { showPage(m_stack->currentIndex() - 1); });
    connect(m_next, &QPushButton::clicked, this, [this] { next(); });

    resize(640, mode == Mode::PasswordOnly ? 340 : 500);
    showPage(0);
}

int SyncWizard::pageCount() const { return m_stack->count(); }

QWidget *SyncWizard::buildIntroPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    layout->addWidget(textLabel(
        QStringLiteral("Sync keeps the same document database identical on two computers in your home network. "
                       "JusticeViewer compares both sides, shows you every difference and only changes what you confirm. "
                       "Nothing is ever deleted for good – removed documents go to the system trash."),
        page));

    auto *card = theme::makeCard(false, page);
    auto *box = cardLayout(card);
    box->addWidget(textLabel(QStringLiteral("<b>What you need</b>"), card));
    box->addWidget(textLabel(
        QStringLiteral("1.&nbsp; JusticeViewer running on both computers, connected to the same network.<br>"
                       "2.&nbsp; The same <b>sync password</b> on both computers (next step).<br>"
                       "3.&nbsp; The firewall of each computer must let the other one in (last step).<br>"
                       "4.&nbsp; On both computers the database folder must have the <b>same folder name</b>."),
        card));
    layout->addWidget(card);

    layout->addWidget(textLabel(
        QStringLiteral("The connection is encrypted with your sync password and stays inside your home network; "
                       "nothing is sent to the internet. Run this setup once on each computer."),
        page, theme::kMuted));
    layout->addStretch(1);
    return page;
}

QWidget *SyncWizard::buildPasswordPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    layout->addWidget(textLabel(
        m_mode == Mode::PasswordOnly
            ? QStringLiteral("Enter the sync password that is set on the other computer. "
                             "Both computers must use exactly the same password.")
            : QStringLiteral("The sync password protects the connection between your two computers. "
                             "<b>Use the same password on the other computer.</b> You only have to type it once per computer."),
        page));

    auto *card = theme::makeCard(false, page);
    auto *box = cardLayout(card);
    auto addField = [&](const QString &caption, const char *objectName) {
        box->addWidget(new QLabel(caption, card));
        auto *edit = new QLineEdit(card);
        edit->setObjectName(QLatin1String(objectName));
        edit->setEchoMode(QLineEdit::Password);
        edit->setStyleSheet(theme::lineEditStyle());
        edit->setMinimumHeight(32);
        box->addWidget(edit);
        return edit;
    };
    m_password = addField(QStringLiteral("Sync password (at least %1 characters)").arg(kMinPasswordLength), "syncPassword");
    box->addSpacing(4);
    m_repeat = addField(QStringLiteral("Repeat the password"), "syncPasswordRepeat");
    layout->addWidget(card);

    m_passwordError = textLabel(QString(), page, theme::kDanger);
    m_passwordError->setMinimumHeight(22);
    layout->addWidget(m_passwordError);
    m_passwordNote = textLabel(QString(), page, theme::kMuted);
    layout->addWidget(m_passwordNote);
    layout->addStretch(1);

    m_passwordNote->setText(isConfigured() && m_mode != Mode::PasswordOnly
                                ? QStringLiteral("A sync password is already set on this computer. "
                                                 "Leave both fields empty to keep it.")
                                : QStringLiteral("The password itself is not stored – only a key derived from it. "
                                                 "If you forget it, simply set a new one on both computers."));
    for (QLineEdit *edit : {m_password, m_repeat})
        connect(edit, &QLineEdit::textEdited, this, [this] { m_passwordError->clear(); });
    return page;
}

QWidget *SyncWizard::buildFirewallPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    m_firewallText = textLabel(QString(), page);
    layout->addWidget(m_firewallText);

    auto *card = theme::makeCard(false, page);
    auto *box = cardLayout(card);
    m_firewallButton = new QPushButton(QStringLiteral("Allow JusticeViewer sync in the firewall"), card);
    m_firewallButton->setObjectName(QStringLiteral("syncFirewallButton"));
    m_firewallButton->setStyleSheet(theme::buttonStyle(theme::ButtonRole::Green));
    m_firewallButton->setMinimumHeight(36);
    m_firewallButton->setAutoDefault(false);
    m_firewallDetail = textLabel(QString(), card, theme::kMuted);
    m_firewallResult = textLabel(QString(), card);
    m_firewallResult->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->addWidget(m_firewallButton, 0, Qt::AlignLeft);
    box->addWidget(m_firewallDetail);
    box->addWidget(m_firewallResult);
    layout->addWidget(card);

    const QStringList addresses = firewall::localAddresses();
    layout->addWidget(textLabel(
        QStringLiteral("This computer is called <b>%1</b>%2. Now repeat the setup on the other computer, "
                       "then choose Sync there or here.")
            .arg(localHostName().toHtmlEscaped(),
                 addresses.isEmpty() ? QString()
                                     : QStringLiteral(" (address %1)").arg(addresses.join(QStringLiteral(", ")))),
        page, theme::kMuted));
    layout->addStretch(1);

    m_opener = new firewall::Opener(this);
    connect(m_firewallButton, &QPushButton::clicked, this, [this] { openFirewall(); });
    connect(m_opener, &firewall::Opener::finished, this, [this](bool ok, const QString &message) {
        m_firewallButton->setEnabled(true);
        m_next->setEnabled(true);
        m_back->setEnabled(true);
        m_firewallOpened = m_firewallOpened || ok;
        if (ok)
            setFirewallDone(true);
        m_firewallResult->setStyleSheet(QStringLiteral("color: %1;").arg(ok ? theme::kGreen : theme::kDanger));
        m_firewallResult->setText((ok ? QStringLiteral("✓ ") : QString()) + message.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
        m_firewallResult->setVisible(true);
    });
    return page;
}

void SyncWizard::refreshFirewallPage()
{
    if (!m_firewallText)
        return;
    m_firewall = firewall::detect();
    const int tcp = tcpPort(), udp = discoveryPort();
    const QString ports = tcp == udp ? QStringLiteral("port %1 (TCP and UDP)").arg(tcp)
                                     : QStringLiteral("ports %1 (TCP) and %2 (UDP)").arg(tcp).arg(udp);
    m_firewallResult->setVisible(!m_firewallResult->text().isEmpty());
    switch (m_firewall.kind) {
    case firewall::Kind::None:
        m_firewallText->setText(QStringLiteral(
            "<b>No change is needed.</b> No active firewall (ufw or firewalld) was found on this computer, "
            "so the other computer can already reach JusticeViewer."));
        m_firewallButton->setVisible(false);
        m_firewallDetail->setText(QStringLiteral("If you use a different firewall, allow incoming %1 from your home network yourself.").arg(ports));
        break;
    case firewall::Kind::Windows:
        m_firewallText->setText(QStringLiteral(
            "Windows asks “Allow access?” the first time JusticeViewer listens for the other computer – choose "
            "<b>Private networks</b> there. If that question did not appear or was declined, add the rule here:"));
        m_firewallDetail->setText(QStringLiteral("Adds a Windows Firewall rule for %1 in private networks. "
                                                 "Windows will ask for permission.").arg(ports));
        break;
    case firewall::Kind::Ufw:
    case firewall::Kind::Firewalld: {
        m_firewallText->setText(
            QStringLiteral("This computer is protected by the firewall <b>%1</b>. It blocks incoming connections, so the "
                           "other computer cannot reach JusticeViewer until sync is allowed.").arg(m_firewall.name));
        QString scope = m_firewall.kind == firewall::Kind::Firewalld || m_firewall.subnets.isEmpty()
                            ? QString()
                            : QStringLiteral(" for your home network (%1) only").arg(m_firewall.subnets.join(QStringLiteral(", ")));
        m_firewallDetail->setText(QStringLiteral("Opens %1%2. You will be asked for your administrator password; "
                                                 "no terminal is needed.").arg(ports, scope));
        break;
    }
    }
    if (firewallDone() && m_firewall.kind != firewall::Kind::None && m_firewallResult->text().isEmpty()) {
        m_firewallResult->setStyleSheet(QStringLiteral("color: %1;").arg(theme::kGreen));
        m_firewallResult->setText(QStringLiteral("✓ Already done on this computer. You can do it again, for example after joining a different network."));
        m_firewallResult->setVisible(true);
    }
}

void SyncWizard::openFirewall()
{
    if (m_opener->isRunning())
        return;
    m_firewallButton->setEnabled(false);
    m_next->setEnabled(false);
    m_back->setEnabled(false);
    m_firewallResult->setStyleSheet(QStringLiteral("color: %1;").arg(theme::kMuted));
    m_firewallResult->setText(QStringLiteral("Waiting for the password prompt…"));
    m_firewallResult->setVisible(true);
    m_opener->open(m_firewall);
}

bool SyncWizard::validatePassword(bool commit)
{
    const QString password = m_password->text(), repeat = m_repeat->text();
    const bool keepExisting = password.isEmpty() && repeat.isEmpty() && isConfigured() && m_mode != Mode::PasswordOnly;
    if (keepExisting)
        return true;
    QString error;
    if (password.size() < kMinPasswordLength)
        error = QStringLiteral("The password needs at least %1 characters.").arg(kMinPasswordLength);
    else if (m_mode != Mode::PasswordOnly && password != repeat)
        error = QStringLiteral("The two passwords are not the same.");
    else if (m_mode == Mode::PasswordOnly && !repeat.isEmpty() && password != repeat)
        error = QStringLiteral("The two passwords are not the same.");
    m_passwordError->setText(error);
    if (!error.isEmpty()) {
        (password.size() < kMinPasswordLength ? m_password : m_repeat)->setFocus();
        return false;
    }
    if (commit) {
        // Die Schlüsselableitung ist absichtlich langsam.
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const QByteArray before = syncKey();
        storePassword(password);
        m_passwordChanged = m_passwordChanged || before != syncKey();
        QApplication::restoreOverrideCursor();
        m_password->clear();
        m_repeat->clear();
        m_passwordNote->setText(QStringLiteral("A sync password is already set on this computer. "
                                               "Leave both fields empty to keep it."));
    }
    return true;
}

void SyncWizard::next()
{
    QWidget *current = m_stack->currentWidget();
    const bool onPassword = current == m_password->parentWidget()->parentWidget();
    if (onPassword && !validatePassword(true))
        return;
    if (m_stack->currentIndex() + 1 < m_stack->count()) {
        showPage(m_stack->currentIndex() + 1);
        return;
    }
    if (m_firewallText && m_firewall.kind == firewall::Kind::None)
        setFirewallDone(true);
    accept();
}

void SyncWizard::showPage(int page)
{
    page = qBound(0, page, m_stack->count() - 1);
    m_stack->setCurrentIndex(page);
    const bool passwordOnly = m_mode == Mode::PasswordOnly;
    m_title->setText(passwordOnly ? QStringLiteral("Re-enter the sync password") : kTitles.value(page));
    m_step->setText(passwordOnly ? QString() : QStringLiteral("Step %1 of %2").arg(page + 1).arg(m_stack->count()));
    if (m_firewallText && page == m_stack->count() - 1)
        refreshFirewallPage();
    if (m_stack->currentWidget() == m_password->parentWidget()->parentWidget())
        m_password->setFocus();
    updateButtons();
}

void SyncWizard::updateButtons()
{
    const int page = m_stack->currentIndex();
    const bool last = page == m_stack->count() - 1;
    m_back->setVisible(page > 0);
    m_next->setText(last ? (m_mode == Mode::PasswordOnly ? QStringLiteral("OK") : QStringLiteral("Finish"))
                         : QStringLiteral("Next"));
    m_next->setStyleSheet(last ? theme::buttonStyle(theme::ButtonRole::Green) : QString());
}

} // namespace jv::sync
