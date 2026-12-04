// Einrichtung des Abgleichs in drei Schritten: Erklärung, Sync-Passwort, Firewall.
// Dient auch als "Settings…" (alles erneut) und – verkürzt – zum Neueingeben des Passworts.
#pragma once

#include "SyncFirewall.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;

namespace jv::sync {

class SyncWizard : public QDialog
{
    Q_OBJECT
public:
    enum class Mode { FirstRun, Settings, PasswordOnly };

    explicit SyncWizard(QWidget *parent, Mode mode = Mode::FirstRun);

    bool passwordChanged() const { return m_passwordChanged; }
    // Für Bildschirmfotos und Tests.
    void showPage(int page);
    int pageCount() const;

private:
    QWidget *buildIntroPage();
    QWidget *buildPasswordPage();
    QWidget *buildFirewallPage();
    void updateButtons();
    void next();
    bool validatePassword(bool commit);
    void refreshFirewallPage();
    void openFirewall();

    Mode m_mode;
    QStackedWidget *m_stack = nullptr;
    QLabel *m_title = nullptr, *m_step = nullptr;
    QPushButton *m_back = nullptr, *m_next = nullptr, *m_cancel = nullptr;
    // Passwort
    QLineEdit *m_password = nullptr, *m_repeat = nullptr;
    QLabel *m_passwordNote = nullptr, *m_passwordError = nullptr;
    bool m_passwordChanged = false;
    // Firewall
    firewall::Status m_firewall;
    firewall::Opener *m_opener = nullptr;
    QLabel *m_firewallText = nullptr, *m_firewallDetail = nullptr, *m_firewallResult = nullptr;
    QPushButton *m_firewallButton = nullptr;
    bool m_firewallOpened = false;
};

} // namespace jv::sync
