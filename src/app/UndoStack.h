// Rückgängig-Stapel (ohne Wiederholen) und die Dateihelfer dafür: Sicherungskopien
// im undo_cache und das Verschieben in den Papierkorb.
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <stdexcept>

namespace jv {

// Fehler einer Dateiaktion; die Meldung wird dem Benutzer gezeigt.
struct ActionError : std::runtime_error {
    explicit ActionError(const QString &message) : std::runtime_error(message.toStdString()) {}
    QString message() const { return QString::fromStdString(what()); }
};

class UndoStack : public QObject
{
    Q_OBJECT
public:
    static constexpr int kLimit = 50;
    explicit UndoStack(QObject *parent = nullptr);
    ~UndoStack() override;

    // undo darf ActionError werfen; cleanup räumt Sicherungen weg, wenn der Eintrag verfällt.
    void push(const QString &description, std::function<void()> undo, std::function<void()> cleanup = {});
    bool isEmpty() const { return m_entries.isEmpty(); }
    int count() const { return int(m_entries.size()); }
    QString topDescription() const;
    QStringList descriptions() const;      // ältester zuerst
    // Neuesten Eintrag ausführen. Er ist danach in jedem Fall entfernt; false + *error bei Fehler.
    bool undoLast(QString *error = nullptr);
    void discardAll();                     // alle Einträge verwerfen und ihre Sicherungen löschen

signals:
    void changed();

private:
    struct Entry {
        QString description;
        std::function<void()> undo;
        std::function<void()> cleanup;
    };
    QList<Entry> m_entries;
};

namespace undo {

QString makeCacheDir(const QString &prefix);                       // undo_cache/<prefix>_XXXXXX, leer bei Fehler
// Datei in den Ordner kopieren (Name bleibt; bei Gleichheit "stem (2).ext"), Zeitstempel bleiben erhalten.
QString backupInto(const QString &dir, const QString &file);       // wirft ActionError
void copyBack(const QString &backup, const QString &original);     // wirft ActionError
void moveToTrash(const QString &path);                             // wirft ActionError
void removeDir(const QString &dir);
bool copyFileKeepingTimes(const QString &from, const QString &to); // wie shutil.copy2

} // namespace undo
} // namespace jv
