#include "UndoStack.h"

#include "core/Paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

namespace jv {

UndoStack::UndoStack(QObject *parent) : QObject(parent) {}

UndoStack::~UndoStack() { discardAll(); }

void UndoStack::push(const QString &description, std::function<void()> undoFn, std::function<void()> cleanup)
{
    m_entries.append({description, std::move(undoFn), std::move(cleanup)});
    while (m_entries.size() > kLimit) {
        const Entry dropped = m_entries.takeFirst();
        if (dropped.cleanup) {
            try {
                dropped.cleanup();
            } catch (...) {
            }
        }
    }
    emit changed();
}

QString UndoStack::topDescription() const { return m_entries.isEmpty() ? QString() : m_entries.last().description; }

QStringList UndoStack::descriptions() const
{
    QStringList list;
    for (const Entry &e : m_entries)
        list << e.description;
    return list;
}

bool UndoStack::undoLast(QString *error)
{
    if (m_entries.isEmpty())
        return true;
    const Entry entry = m_entries.takeLast();
    bool ok = true;
    try {
        if (entry.undo)
            entry.undo();
    } catch (const std::exception &e) {
        ok = false;
        if (error)
            *error = QString::fromStdString(e.what());
    }
    emit changed();
    return ok;
}

void UndoStack::discardAll()
{
    const QList<Entry> entries = m_entries;
    m_entries.clear();
    for (const Entry &e : entries) {
        if (e.cleanup) {
            try {
                e.cleanup();
            } catch (...) {
            }
        }
    }
    emit changed();
}

namespace undo {

QString makeCacheDir(const QString &prefix)
{
    const QString base = undoCacheDir();
    QDir().mkpath(base);
    QTemporaryDir dir(base + QLatin1Char('/') + prefix + QStringLiteral("_XXXXXX"));
    dir.setAutoRemove(false);
    return dir.isValid() ? dir.path() : QString();
}

bool copyFileKeepingTimes(const QString &from, const QString &to)
{
    QFile::remove(to);
    if (!QFile::copy(from, to))
        return false;
    const QFileInfo info(from);
    QFile target(to);
    if (target.open(QIODevice::ReadWrite)) {
        target.setFileTime(info.lastModified(), QFileDevice::FileModificationTime);
        target.setFileTime(info.lastRead(), QFileDevice::FileAccessTime);
    }
    return true;
}

QString backupInto(const QString &dir, const QString &file)
{
    const QFileInfo info(file);
    QString target = dir + QLatin1Char('/') + info.fileName();
    const QString suffix = info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix();
    const QString stem = info.suffix().isEmpty() ? info.fileName() : info.completeBaseName();
    for (int n = 2; QFileInfo::exists(target); ++n)
        target = QStringLiteral("%1/%2 (%3)%4").arg(dir, stem).arg(n).arg(suffix);
    if (dir.isEmpty() || !copyFileKeepingTimes(file, target))
        throw ActionError(QStringLiteral("Could not create a backup of '%1'.").arg(info.fileName()));
    return target;
}

void copyBack(const QString &backup, const QString &original)
{
    if (!copyFileKeepingTimes(backup, original))
        throw ActionError(QStringLiteral("Could not restore '%1'.").arg(QFileInfo(original).fileName()));
}

void moveToTrash(const QString &path)
{
    if (!QFile::moveToTrash(path) || QFileInfo::exists(path))
        throw ActionError(QStringLiteral("Could not move '%1' to the system trash.").arg(QFileInfo(path).fileName()));
}

void removeDir(const QString &dir)
{
    // Nur eigene Ordner im undo_cache anfassen.
    if (!dir.isEmpty() && QFileInfo(dir).absoluteFilePath().startsWith(undoCacheDir() + QLatin1Char('/')))
        QDir(dir).removeRecursively();
}

} // namespace undo
} // namespace jv
