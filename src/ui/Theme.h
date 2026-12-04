// Farben, Stylesheets und kleine Malhelfer – die einzige Stelle, an der das
// Aussehen der Anwendung festgelegt wird.
#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

class QAbstractButton;
class QApplication;
class QLineEdit;
class QMenu;
class QPainter;
class QPushButton;
class QRect;
class QToolButton;
class QWidget;

namespace jv::theme {

// Grundpalette. Die Werte gehören zum gewählten Farbschema und werden von setScheme() gesetzt,
// bevor das erste Fenster entsteht – deshalb nie in statischen Variablen zwischenspeichern.
inline QString kBg = QStringLiteral("#2c3e50");
inline QString kSurface = QStringLiteral("#34495e");
inline QString kSurfaceHover = QStringLiteral("#46627c");
inline QString kRaised = QStringLiteral("#4a5f73");
inline QString kRaisedHover = QStringLiteral("#62809c");
inline QString kRaisedPressed = QStringLiteral("#7f8c8d");
inline QString kBorder = QStringLiteral("#566573");
inline QString kBorderSoft = QStringLiteral("#41576c");
inline QString kText = QStringLiteral("#ecf0f1");
inline QString kMuted = QStringLiteral("#95a5a6");
inline QString kAccent = QStringLiteral("#3daee9");
inline QString kInput = QStringLiteral("#c3e3ed");
inline QString kInputText = QStringLiteral("#2c3e50");
inline QString kDanger = QStringLiteral("#e74c3c");
inline QString kDangerHover = QStringLiteral("#c0392b");
inline QString kYellow = QStringLiteral("#f1c40f");
inline QString kGreen = QStringLiteral("#27ae60");
inline QString kMenuBg = QStringLiteral("#1f2c39");
inline QString kMenuBorder = QStringLiteral("#4d6278");
// Zusätzliche Rollen für beide Schemata
inline QString kCard = QStringLiteral("#31465a");        // abgesetzte Fläche (Karten)
inline QString kSelection = QStringLiteral("#3daee9");   // Auswahl in Listen
inline QString kSelectionText = QStringLiteral("#000000");
inline QString kRowHover = QStringLiteral("#3d566e");
inline QString kGrid = QStringLiteral("#41576c");        // Trennlinien in Listen
inline QString kHeaderBg = QStringLiteral("#3a5068");
inline QString kHeaderText = QStringLiteral("#aebdca");
inline QString kFocusRing = QStringLiteral("#eef7fc");
// Schrift auf farbigen Flächen (grün, rot, Reiterfarben) und auf der Akzentfarbe
inline QString kOnColor = QStringLiteral("#ecf0f1");
inline QString kAccentText = QStringLiteral("#000000");
// Farbige Knöpfe: unter der Maus / gedrückt
inline QString kGreenHover = QStringLiteral("#2ecc71");
inline QString kGreenPressed = QStringLiteral("#58d68d");
inline QString kRedHover = QStringLiteral("#ec7063");
inline QString kRedPressed = QStringLiteral("#f1948a");
// Knöpfe ohne Wirkung (ButtonRole::Inactive) und gesperrte Bedienelemente
inline QString kInactiveText = QStringLiteral("#7f8c8d");
inline QString kInactiveBorder = QStringLiteral("#3d566e");
inline QString kDisabledBg = QStringLiteral("#37495b");
inline QString kDisabledText = QStringLiteral("#8798a6");
inline QString kInputBorder = QStringLiteral("transparent");
inline QString kInputDisabled = QStringLiteral("#8fa9b3");
inline QString kInputDisabledText = QStringLiteral("#51606b");
inline QString kScrollHandle = QStringLiteral("#6b849c");
inline QString kScrollHandleHover = QStringLiteral("#8aa3ba");
inline QString kCheckPartial = QStringLiteral("#6b849c");  // teilweise angekreuzt
inline QString kProgress = QStringLiteral("#738ea6");      // Fortschrittsbalken der Statuszeile
inline QString kExclude = QStringLiteral("#7b4fd1");       // ausschließender Tag-Filter
inline QString kExcludeHover = QStringLiteral("#9468dd");
inline QString kTagChip = QStringLiteral("#2980b9");
inline QString kTagChipBorder = QStringLiteral("#3498db");
inline QString kHotkey = QStringLiteral("#f1c40f");        // Tastenkürzel auf der Info-Seite
inline QString kReaderText = QStringLiteral("#c3e3ed");    // Fließtext der schlichten Textvorschau
inline QString kTabIdle = QStringLiteral("#2c3e50");       // nicht gewählter Werkzeugreiter
inline QString kTabHover = QStringLiteral("#34495e");
inline QString kTabSelected = QStringLiteral("#566573");

enum class Scheme { Dark, Light };
// Vor theme::applyTo() und vor dem Bau des ersten Fensters aufrufen.
void setScheme(Scheme scheme);
Scheme scheme();
inline bool isLight() { return scheme() == Scheme::Light; }

inline constexpr int kRadius = 6;

void applyTo(QApplication &app);
QString globalStyleSheet();

enum class ButtonRole { Neutral, Green, Red, Inactive };
QString buttonStyle(const QString &background, const QString &hover, const QString &pressed,
                    const QString &color = kText, const QString &disabledColor = QString());
QString buttonStyle(ButtonRole role);
// Schriftfarbe, die buttonStyle(role) setzt – für Symbole, die der Beschriftung folgen sollen.
QColor buttonTextColor(ButtonRole role);
void setButtonRole(QAbstractButton *button, ButtonRole role);

QString lineEditStyle();
QString menuStyle();
void styleMenu(QMenu *menu);
QString subControlStyle(const QString &textColor = QString(), int fontSize = 0);
QString tagChipStyle();
QString processListStyle(bool dropActive = false);

QPixmap trianglePixmap(const QString &direction, const QColor &color, int width = 7, int height = 8);
QIcon clearIcon(int size = 14, const QColor &color = QColor(kDangerHover));
QIcon tintedIcon(const QIcon &source, const QColor &color, int size = 16);
QIcon folderIcon(const QColor &color = QColor(0x5d, 0xad, 0xe2));
QIcon reloadIcon(const QColor &color = QColor(kText));
QIcon saveIcon(const QColor &color = QColor(kText));
QIcon trashIcon(const QColor &color = QColor(kText));
QIcon broomIcon(const QColor &color = QColor(kText));
QIcon pencilIcon(const QColor &color = QColor(kYellow));
QIcon undoIcon(bool redo, const QColor &color = QColor(kText));
QIcon colorBarIcon(const QColor &color);

// Liniensymbole für beschriftete Knöpfe. Anders als die Symbole oben sehen sie im gesperrten Zustand
// genauso aus – die Farbe gibt der Aufrufer passend zur Schrift des Knopfes vor.
enum class Glyph { Print, PdfConvert, Scan, Rename, Delete, Text, Preview, Sun, Moon };
QIcon glyphIcon(Glyph glyph, const QColor &color = QColor(kText));
// Setzt das Symbol in der Schriftfarbe der Rolle; ohne Änderung geschieht nichts.
void setButtonGlyph(QAbstractButton *button, Glyph glyph, ButtonRole role = ButtonRole::Neutral);

// Karte: abgesetzte Fläche (kCard) mit runden Ecken und feinem Rand. Der Inhalt darf bis an den Rand
// reichen; die Ecken werden über ihm nachgezeichnet. Das Layout legt der Aufrufer an.
// sunken = true: nur umrandete Fläche in der Fensterfarbe, für Inhalte, die selbst auf kBg malen (Vorschau).
QWidget *makeCard(bool sunken = false, QWidget *parent = nullptr);
inline constexpr int kCardRadius = 8;
inline constexpr int kCardGap = 8; // Luft zwischen zwei Karten
void paintRemoveButton(QPainter *painter, const QRect &rect, bool hovered);
void paintCheckBox(QPainter *painter, const QRect &rect, int state /*0 aus, 1 an, 2 teilweise*/,
                   const QColor &frame = QColor(kMuted));
void paintPlaceholder(QPainter *painter, const QRect &rect, const QString &text);
void paintFocusFrame(QPainter *painter, const QRect &rect);

QPushButton *makeRemoveButton(QWidget *parent, const QString &tooltip = QString());
// X-Knopf links im Eingabefeld; hält Geometrie und Textränder selbst aktuell.
QToolButton *attachClearButton(QLineEdit *edit);

QString withShortcut(const QString &shortcut, const QString &text);

} // namespace jv::theme
