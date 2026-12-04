// Alle Dialoge der Anwendung an einer Stelle: einheitliche Knöpfe (OK / Cancel / Yes / No)
// und einheitliches Aussehen.
#pragma once

#include <QString>
#include <QStringList>

class QWidget;

namespace jv::dialogs {

void info(QWidget *parent, const QString &title, const QString &text, bool richText = false);
void warning(QWidget *parent, const QString &title, const QString &text, bool richText = false);
void critical(QWidget *parent, const QString &title, const QString &text);
// Yes / No, Vorgabe No.
bool question(QWidget *parent, const QString &title, const QString &text, bool richText = false);
// Yes / Cancel, Vorgabe Cancel (Symbol Information).
bool confirmYesCancel(QWidget *parent, const QString &title, const QString &text);

struct OverwriteAnswer {
    enum Action { Overwrite, Skip, Cancel } action = Cancel;
    bool applyAll = false;
};
// "Overwrite?" – Datei existiert bereits.
OverwriteAnswer askOverwrite(QWidget *parent, const QString &targetPath, bool allowApplyAll);
// "Duplicate File Detected" beim Import (immer mit "all").
OverwriteAnswer askDuplicate(QWidget *parent, const QString &newName, const QString &existingName);

// Einzeiliges Eingabefeld (800x200, X-Knopf im Feld). true bei OK; *text enthält die Eingabe.
bool getText(QWidget *parent, const QString &title, const QString &label, QString *text);

// "<intro>" und darunter fett die Dateinamen (höchstens 10, sonst nur intro).
QString successHtml(const QString &intro, const QStringList &paths);
// Informationsdialog mit zusätzlichen Aktionsknöpfen vor OK.
// Rückgabe: Index des gedrückten Aktionsknopfs, -1 bei OK / Schließen.
int actionBox(QWidget *parent, const QString &title, const QString &html, const QStringList &actionButtons);

} // namespace jv::dialogs
