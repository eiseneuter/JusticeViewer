#include "Paths.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace jv {

QString configDir()
{
    static const QString dir = [] {
#ifdef Q_OS_WIN
        QString base = qEnvironmentVariable("LOCALAPPDATA");
        if (base.isEmpty())
            base = QDir::homePath() + QStringLiteral("/AppData/Local");
        const QString d = QDir(base).filePath(QStringLiteral("JusticeViewer"));
#else
        const QString d = QDir::homePath() + QStringLiteral("/.local/share/JusticeViewer");
#endif
        QDir().mkpath(d);
        return d;
    }();
    return dir;
}

QString configFile() { return configDir() + QStringLiteral("/config.json"); }
QString defaultTagsFile() { return configDir() + QStringLiteral("/tags.txt"); }
QString undoCacheDir() { return configDir() + QStringLiteral("/undo_cache"); }

QString resourcePath(const QString &relative)
{
    const QString appDir = QCoreApplication::applicationDirPath();
    for (const QString &base : {appDir, appDir + QStringLiteral("/../share/justiceviewer"),
                                appDir + QStringLiteral("/resources")}) {
        const QString candidate = QDir(base).filePath(relative);
        if (QFileInfo::exists(candidate))
            return QDir::cleanPath(candidate);
    }
    return QStringLiteral(":/") + relative;
}

QString sanitizeDbTagName(const QString &name)
{
    static const QRegularExpression bad(QStringLiteral("[^A-Za-z0-9._-]+"));
    static const QRegularExpression edges(QStringLiteral("^[._-]+|[._-]+$"));
    QString s = name.trimmed();
    s.replace(bad, QStringLiteral("_"));
    s.remove(edges);
    return s.isEmpty() ? QStringLiteral("database") : s;
}

QString dbSpecificTagsFile(const QString &docDir)
{
    QString name = QFileInfo(QDir::cleanPath(QDir(docDir).absolutePath())).fileName();
    if (name.isEmpty())
        name = QStringLiteral("database");
    return configDir() + QStringLiteral("/tags-%1.txt").arg(sanitizeDbTagName(name));
}

QString activeTagsFile(const QString &docDir)
{
    const QString specific = dbSpecificTagsFile(docDir);
    return QFile::exists(specific) ? specific : defaultTagsFile();
}

QStringList txtPathCandidates(const QString &origPath)
{
    if (origPath.isEmpty())
        return {};
    QStringList candidates{origPath + QStringLiteral(".txt")};
    const QFileInfo fi(origPath);
    // wie os.path.splitext: nur die letzte Endung, führender Punkt zählt nicht
    const QString name = fi.fileName();
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const QString stem = dot > 0 ? name.left(dot) : name;
    const QString legacy = fi.path() + QLatin1Char('/') + stem + QStringLiteral(".txt");
    if (!candidates.contains(legacy))
        candidates << legacy;
    return candidates;
}

QString primaryTxtPath(const QString &origPath)
{
    return origPath.isEmpty() ? QString() : origPath + QStringLiteral(".txt");
}

QString findExistingTxtPath(const QString &origPath)
{
    for (const QString &candidate : txtPathCandidates(origPath))
        if (QFile::exists(candidate))
            return candidate;
    return primaryTxtPath(origPath);
}

QStringList existingAssociatedTxtPaths(const QString &origPath)
{
    const QString txt = findExistingTxtPath(origPath);
    if (!txt.isEmpty() && QFile::exists(txt))
        return {txt};
    return {};
}

std::optional<double> addedTimestamp(const QString &path)
{
    const QFileInfo fi(path);
    if (!fi.exists())
        return std::nullopt;
    QDateTime t = fi.birthTime();
    if (!t.isValid())
        t = fi.metadataChangeTime();
    if (!t.isValid())
        return std::nullopt;
    return t.toMSecsSinceEpoch() / 1000.0;
}

std::optional<double> editedTimestamp(const QString &path)
{
    const QFileInfo fi(path);
    if (!fi.exists())
        return std::nullopt;
    return fi.lastModified().toMSecsSinceEpoch() / 1000.0;
}

QString formatDocumentTimestamp(std::optional<double> timestamp)
{
    if (!timestamp)
        return {};
    return QDateTime::fromMSecsSinceEpoch(qint64(*timestamp * 1000.0)).toString(QStringLiteral("yy-MM-dd"));
}

QJsonObject loadConfig()
{
    QFile f(configFile());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

void saveConfig(const QJsonObject &config)
{
    QFile f(configFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(config).toJson(QJsonDocument::Indented));
}

QProcessEnvironment cleanExternalEnvironment()
{
    // Fremdprogramme dürfen die Bibliotheks-Umgebung eines AppImage nicht erben.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    static const QStringList exact{QStringLiteral("APPIMAGE"), QStringLiteral("APPDIR"),
                                   QStringLiteral("ARGV0"), QStringLiteral("LD_LIBRARY_PATH"),
                                   QStringLiteral("GIO_MODULE_DIR"), QStringLiteral("XDG_DATA_DIRS")};
    const QString origLd = env.value(QStringLiteral("LD_LIBRARY_PATH_ORIG"));
    const bool appImage = env.contains(QStringLiteral("APPIMAGE"));
    for (const QString &key : env.keys()) {
        if (!appImage)
            break;
        if (exact.contains(key) || key.startsWith(QLatin1String("QT_")) || key.startsWith(QLatin1String("QML2_")))
            env.remove(key);
    }
    if (appImage && !origLd.isEmpty())
        env.insert(QStringLiteral("LD_LIBRARY_PATH"), origLd);
    return env;
}

static bool startDetachedClean(const QString &program, const QStringList &args)
{
    QProcess p;
    p.setProgram(program);
    p.setArguments(args);
    p.setProcessEnvironment(cleanExternalEnvironment());
    return p.startDetached();
}

bool openPath(const QString &path)
{
    if (!QFileInfo::exists(path))
        return false;
    const QString abs = QFileInfo(path).absoluteFilePath();
#ifdef Q_OS_LINUX
    if (qEnvironmentVariableIsSet("APPIMAGE") && startDetachedClean(QStringLiteral("xdg-open"), {abs}))
        return true;
#endif
    if (QDesktopServices::openUrl(QUrl::fromLocalFile(abs)))
        return true;
#ifdef Q_OS_LINUX
    return startDetachedClean(QStringLiteral("xdg-open"), {abs});
#else
    return false;
#endif
}

bool openExternalUrl(const QString &url)
{
    if (url.isEmpty())
        return false;
#ifdef Q_OS_LINUX
    if (qEnvironmentVariableIsSet("APPIMAGE") && startDetachedClean(QStringLiteral("xdg-open"), {url}))
        return true;
#endif
    if (QDesktopServices::openUrl(QUrl(url)))
        return true;
#ifdef Q_OS_LINUX
    return startDetachedClean(QStringLiteral("xdg-open"), {url});
#else
    return false;
#endif
}

bool revealInFileManager(const QString &path)
{
    if (path.isEmpty() || !QFileInfo::exists(path))
        return false;
    const QFileInfo fi(path);
    const QString abs = fi.absoluteFilePath();
    const QString directory = fi.isDir() ? abs : fi.absolutePath();
#if defined(Q_OS_WIN)
    return QProcess::startDetached(QStringLiteral("explorer"),
                                   {QStringLiteral("/select,"), QDir::toNativeSeparators(abs)});
#elif defined(Q_OS_MACOS)
    return QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), abs});
#else
    const QList<QStringList> commands{{QStringLiteral("nautilus"), QStringLiteral("--select"), abs},
                                      {QStringLiteral("dolphin"), QStringLiteral("--select"), abs},
                                      {QStringLiteral("nemo"), directory},
                                      {QStringLiteral("thunar"), directory}};
    for (const QStringList &cmd : commands) {
        if (QStandardPaths::findExecutable(cmd.first()).isEmpty())
            continue;
        if (startDetachedClean(cmd.first(), cmd.mid(1)))
            return true;
    }
    return openPath(directory);
#endif
}

QString findExecutable(const QString &name)
{
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList bundled{appDir, appDir + QStringLiteral("/Tesseract-OCR"), appDir + QStringLiteral("/tools")};
#ifdef Q_OS_LINUX
    // Unter Linux gewinnt ein installiertes Systemwerkzeug gegen das mitgebündelte.
    const QString system = QStandardPaths::findExecutable(name);
    if (!system.isEmpty())
        return system;
    return QStandardPaths::findExecutable(name, bundled);
#else
    const QString local = QStandardPaths::findExecutable(name, bundled);
    return local.isEmpty() ? QStandardPaths::findExecutable(name) : local;
#endif
}

} // namespace jv
