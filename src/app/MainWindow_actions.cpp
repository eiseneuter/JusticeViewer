// Import, Scan, Löschen, Umbenennen, Umwandeln, Export, Zusammenfügen, Teilen, Drucken, Undo.
#include "MainWindow.h"

#include "PrintManager.h"
#include "core/Paths.h"
#include "core/PdfTools.h"
#include "core/TextFormat.h"
#include "pdf/PdfPreviewPanel.h"
#include "pdf/PdfView.h"
#include "ui/Dialogs.h"
#include "ui/DocListModel.h"
#include "ui/DocListView.h"
#include "ui/ProcessLists.h"
#include "ui/StatusRow.h"
#include "ui/TextPreviewPanel.h"
#include "ui/Theme.h"
#include "ui/Toast.h"
#include "ui/Widgets.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMultiHash>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTabWidget>
#include <QThread>
#include <QTimer>

namespace jv {

namespace {

QString clean(const QString &path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }
QString baseName(const QString &path) { return QFileInfo(path).fileName(); }

using Action = dialogs::OverwriteAnswer::Action;

// Dateiname ohne Pfadanteile und ohne Zeichen, die Windows nicht erlaubt.
bool isValidFileName(const QString &name)
{
    static const QRegularExpression illegal(QStringLiteral(R"([\\/:*?"<>|\x00-\x1f])"));
    return !name.isEmpty() && !name.contains(illegal) && name != QLatin1String(".") && name != QLatin1String("..");
}

} // namespace

// ----------------------------------------------------------------------- Import --

void MainWindow::startImport(const QStringList &rawFiles, const QMap<QString, QStringList> &tagsBySource,
                             const QMap<QString, QString> &textBySource, const QString &undoLabel)
{
    auto abandon = [this] {
        m_pendingNotice.reset();
        m_importTempDirs.clear();
    };
    if (importRunning()) {
        dialogs::warning(this, QStringLiteral("Import in Progress"), QStringLiteral("An import is already running. Please wait."));
        return;
    }
    QStringList files;
    for (const QString &raw : rawFiles) {
        const QString file = clean(raw);
        if (!QFileInfo(file).isFile())
            continue;
        if (QFileInfo(file).absolutePath() == m_docDir) {
            dialogs::critical(this, QStringLiteral("Import Error"), QStringLiteral("Import file same as in database."));
            abandon();
            return;
        }
        files << file;
    }

    // Vorhandene Dateien nach Größe und Name; beides gilt als mögliches Duplikat.
    QMultiHash<qint64, QString> bySize;
    QHash<QString, QString> byName;
    for (const QFileInfo &info : QDir(m_docDir).entryInfoList(QDir::Files)) {
        if (info.suffix().toLower() == QLatin1String("txt"))
            continue;
        bySize.insert(info.size(), info.absoluteFilePath());
        byName.insert(info.fileName().toLower(), info.absoluteFilePath());
    }
    QList<ImportTask> plan, skips;
    QList<QPair<QString, QStringList>> overwrites;
    int remembered = -1;
    for (const QString &file : std::as_const(files)) {
        const QFileInfo info(file);
        QStringList matches = bySize.values(info.size());
        const QString sameName = byName.value(info.fileName().toLower());
        if (!sameName.isEmpty() && !matches.contains(sameName))
            matches << sameName;
        if (matches.isEmpty()) {
            plan.append({ImportTask::Import, file, {}});
            continue;
        }
        int action = remembered;
        if (action < 0) {
            const dialogs::OverwriteAnswer answer = dialogs::askDuplicate(this, info.fileName(), baseName(matches.first()));
            if (answer.action == Action::Cancel) {
                abandon();
                return;
            }
            action = answer.action;
            if (answer.applyAll)
                remembered = action;
        }
        if (action == Action::Overwrite) {
            overwrites.append({file, matches});
            plan.append({ImportTask::Import, file, {}});
        } else {
            skips.append({ImportTask::Skip, file, {}});
        }
    }
    if (plan.isEmpty()) {
        abandon();
        return;
    }

    // Zu ersetzende Dateien sichern und in den Papierkorb legen.
    QList<OverwriteBackup> backups;
    try {
        for (const auto &[file, matches] : overwrites) {
            OverwriteBackup backup;
            backup.targetPath = m_docDir + QLatin1Char('/') + baseName(file);
            QStringList targets;
            for (const QString &old : matches) {
                if (QFileInfo::exists(old) && !targets.contains(old))
                    targets << old;
                const QString txt = existingTxtFor(old);
                if (!txt.isEmpty() && !targets.contains(txt))
                    targets << txt;
            }
            if (targets.isEmpty())
                continue;
            backup.backupDir = undo::makeCacheDir(QStringLiteral("overwrite"));
            backups << backup;
            for (const QString &target : std::as_const(targets)) {
                releaseFile(target);
                const QString copy = undo::backupInto(backup.backupDir, target);
                backups.last().files.append({copy, target});
                undo::moveToTrash(target);
            }
        }
    } catch (const ActionError &error) {
        restoreOverwriteBackups(backups);
        dialogs::critical(this, QStringLiteral("Error During Pre-Import"),
                          QStringLiteral("An error occurred while checking for duplicates: %1").arg(error.message()));
        abandon();
        reloadAll();
        return;
    }

    m_pendingImportPaths.clear();
    for (const ImportTask &task : std::as_const(plan))
        m_pendingImportPaths << m_docDir + QLatin1Char('/') + baseName(task.source);
    m_pendingUndoLabel = undoLabel;
    m_pendingOverwrites = backups;
    plan += skips;

    m_importThread = new QThread(this);
    m_importWorker = new ImportWorker(plan, m_docDir, tagsBySource, textBySource, m_status->autoScanEnabled());
    m_importWorker->moveToThread(m_importThread);
    connect(m_importThread, &QThread::started, m_importWorker, &ImportWorker::run);
    connect(m_importWorker, &ImportWorker::progress, this, &MainWindow::onImportProgress);
    connect(m_importWorker, &ImportWorker::finished, this, &MainWindow::onImportFinished);
    m_status->showStatus(QStringLiteral("Importing: document(s)..."), 0);
    m_importThread->start();
}

void MainWindow::onImportProgress(int percent, const QString &rawMessage)
{
    QString message = rawMessage;
    message.remove(QChar(0x00a0));
    message = message.trimmed();
    m_status->showStatus(message, percent, message.contains(QLatin1String("Scanning:")));
}

void MainWindow::restoreOverwriteBackups(const QList<OverwriteBackup> &plan)
{
    for (const OverwriteBackup &backup : plan) {
        for (auto it = backup.files.crbegin(); it != backup.files.crend(); ++it) {
            if (!QFileInfo::exists(it->second) && QFileInfo::exists(it->first))
                undo::copyFileKeepingTimes(it->first, it->second);
        }
        undo::removeDir(backup.backupDir);
    }
}

void MainWindow::onImportFinished(bool success, const QString &message)
{
    m_importThread->quit();
    m_importThread->wait();
    m_importThread->deleteLater();
    m_importWorker->deleteLater();
    m_importThread = nullptr;
    m_importWorker = nullptr;

    const QStringList imported = m_pendingImportPaths;
    const QList<OverwriteBackup> overwrites = m_pendingOverwrites;
    const QString label = m_pendingUndoLabel;
    const std::optional<PendingNotice> notice = m_pendingNotice;
    m_pendingImportPaths.clear();
    m_pendingOverwrites.clear();
    m_pendingNotice.reset();
    m_importTempDirs.clear();

    if (!success) {
        m_status->showStatus(QStringLiteral("Error: %1").arg(message == QLatin1String("Import cancelled.")
                                                                 ? QStringLiteral("Import cancelled by user.") : message),
                             100, false, true);
        restoreOverwriteBackups(overwrites);
        reloadAll();
        m_status->scheduleHide(1200);
        kickScanPipeline();
        return;
    }
    m_status->showStatus(message, 100);

    // Beschreibung für die Rücknahme
    QString description = label;
    if (imported.size() == 1)
        description = QStringLiteral("%1 %2").arg(label, baseName(imported.first()));
    else if (imported.size() > 1)
        description = QStringLiteral("%1 %2 documents").arg(label).arg(imported.size());
    if (!overwrites.isEmpty()) {
        if (imported.size() == 1 && overwrites.size() == 1 && overwrites.first().targetPath == imported.first())
            description = QStringLiteral("import %1 and restore old %1").arg(baseName(imported.first()));
        else
            description += overwrites.size() == 1 ? QStringLiteral(" and restore 1 old document")
                                                  : QStringLiteral(" and restore %1 old documents").arg(overwrites.size());
    }
    m_undo.push(
        description,
        [this, imported, overwrites] {
            QStringList trash;
            for (const QString &path : imported) {
                if (QFileInfo::exists(path))
                    trash << path;
                const QString txt = existingTxtFor(path);
                if (!txt.isEmpty() && txt != path)
                    trash << txt;
            }
            trashWithoutUndo(trash);
            QStringList reload = imported;
            for (const OverwriteBackup &backup : overwrites) {
                for (const auto &[copy, original] : backup.files) {
                    if (QFileInfo::exists(original))
                        throw ActionError(baseName(original));
                    if (QFileInfo::exists(copy))
                        undo::copyBack(copy, original);
                    if (!original.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive) && !reload.contains(original))
                        reload << original;
                }
                undo::removeDir(backup.backupDir);
            }
            const QString focus = reload.size() > imported.size() ? reload.at(imported.size()) : QString();
            afterPathsRemoved(reload, focus);
        },
        [overwrites] {
            for (const OverwriteBackup &backup : overwrites)
                undo::removeDir(backup.backupDir);
        });

    const QString focus = imported.isEmpty() ? QString() : imported.first();
    reloadPaths(imported, focus, true);
    m_list->setFocus();
    m_status->scheduleHide(1200);
    if (notice) {
        PendingNotice shown = *notice;
        if (shown.usePendingImportPaths)
            shown.paths = imported;
        QTimer::singleShot(0, this, [this, shown] { showGeneratedNotice(shown); });
    }
    kickScanPipeline();
}

// ------------------------------------------------------------------------- Scan --

void MainWindow::scanSelection()
{
    QList<RescanJob> jobs;
    QStringList blocked, unsupported;
    for (const QString &path : selectedPaths()) {
        const QString pdf = preferredPdfWithText(path);
        if (!pdf.isEmpty())
            blocked << QStringLiteral("%1 -> %2").arg(baseName(path), baseName(pdf));
        else if (isScanCompatible(path))
            jobs.append({path, {}});
        else
            unsupported << baseName(path);
    }
    if (!blocked.isEmpty())
        dialogs::info(this, QStringLiteral("Scan Info"),
                      QStringLiteral("A PDF with a corresponding text file already exists for these document(s).\n"
                                     "If you want to scan again, please do it on the PDF:\n\n")
                          + blocked.join(QLatin1Char('\n')));
    if (!unsupported.isEmpty())
        dialogs::info(this, QStringLiteral("Scan Info"),
                      QStringLiteral("These document(s) cannot be scanned directly:\n\n%1\n\nUse PDF Convert first if needed.")
                          .arg(unsupported.join(QLatin1Char('\n'))));
    queueRescans(jobs);
}

void MainWindow::queueRescans(const QList<RescanJob> &jobs)
{
    if (!scanRunning() && m_rescanQueue.isEmpty()) {
        m_rescanUndo.clear();
        m_rescanRefreshPaths.clear();
    }
    for (const RescanJob &job : jobs) {
        if (!QFileInfo::exists(job.path))
            continue;
        m_rescanQueue << job;
        if (!m_rescanRefreshPaths.contains(job.path))
            m_rescanRefreshPaths << job.path;
    }
    kickScanPipeline();
}

void MainWindow::kickScanPipeline()
{
    if (importRunning() || scanRunning() || m_rescanQueue.isEmpty())
        return;
    startRescan(m_rescanQueue.takeFirst());
}

void MainWindow::startRescan(const RescanJob &job)
{
    const QString existing = existingTxtFor(job.path);
    const QString txt = primaryTxtPath(job.path);
    QStringList tags;
    if (const Document *doc = m_model->documentForPath(job.path))
        tags = realTags(doc->tags);
    else if (!existing.isEmpty())
        tags = realTags(tagsOfTxt(existing));

    m_activeRescan = RescanUndoInfo{job.path, txt, QString(), QString(), false};
    if (!existing.isEmpty()) {
        try {
            m_activeRescan.backupDir = undo::makeCacheDir(QStringLiteral("rescan"));
            m_activeRescan.backupPath = undo::backupInto(m_activeRescan.backupDir, existing);
            m_activeRescan.txtPath = existing;
            m_activeRescan.hadTxt = true;
        } catch (const ActionError &) {
            undo::removeDir(m_activeRescan.backupDir);
            m_activeRescan.backupDir.clear();
        }
    }
    // Nur einzelne Seiten neu erkennen geht nur, wenn es den alten Text noch gibt.
    const QList<int> pages = existing.isEmpty() ? QList<int>() : job.pages;
    m_rescanThread = new QThread(this);
    m_rescanWorker = new RescanWorker(job.path, existing.isEmpty() ? txt : existing, tags, pages);
    m_rescanWorker->moveToThread(m_rescanThread);
    connect(m_rescanThread, &QThread::started, m_rescanWorker, &RescanWorker::run);
    connect(m_rescanWorker, &RescanWorker::finished, this, &MainWindow::onRescanFinished);
    m_status->showStatus(QStringLiteral("Scanning: %1").arg(baseName(job.path)), 0, true);
    m_rescanThread->start();
}

void MainWindow::onRescanFinished(bool success, const QString &message)
{
    m_rescanThread->quit();
    m_rescanThread->wait();
    m_rescanThread->deleteLater();
    m_rescanWorker->deleteLater();
    m_rescanThread = nullptr;
    m_rescanWorker = nullptr;

    if (success) {
        m_status->showStatus(QStringLiteral("Scanning: %1").arg(baseName(m_activeRescan.origPath)), 100);
        m_rescanUndo << m_activeRescan;
    } else {
        m_status->showStatus(QStringLiteral("Error: %1").arg(message), 100, false, true);
        undo::removeDir(m_activeRescan.backupDir);
    }
    if (!m_rescanQueue.isEmpty()) {
        kickScanPipeline();
        return;
    }

    const QStringList refresh = m_rescanRefreshPaths;
    const QList<RescanUndoInfo> entries = m_rescanUndo;
    m_rescanRefreshPaths.clear();
    m_rescanUndo.clear();
    const QString focus = refresh.contains(m_activePath) ? m_activePath : QString();
    reloadPaths(refresh, QString(), false);
    if (!focus.isEmpty())
        showPreview(focus, true);

    int restored = 0;
    for (const RescanUndoInfo &entry : entries)
        restored += entry.hadTxt ? 1 : 0;
    if (restored > 0) {
        QString description;
        if (entries.size() == 1) {
            description = QStringLiteral("Re-Scan %1 and restore old %1").arg(baseName(entries.first().origPath));
        } else {
            description = (restored == entries.size() ? QStringLiteral("Re-Scan %1 documents") : QStringLiteral("Scan/Re-Scan %1 documents"))
                              .arg(entries.size());
            description += restored == 1 ? QStringLiteral(" and restore 1 old document")
                                         : QStringLiteral(" and restore %1 old documents").arg(restored);
        }
        m_undo.push(
            description, [this, entries, focus] { undoRescanBatch(entries, focus); },
            [entries] {
                for (const RescanUndoInfo &entry : entries)
                    undo::removeDir(entry.backupDir);
            });
    }
    m_status->scheduleHide(success ? 1200 : 4000);
}

void MainWindow::undoRescanBatch(const QList<RescanUndoInfo> &entries, const QString &focusPath)
{
    QStringList reload;
    for (const RescanUndoInfo &entry : entries) {
        releaseFile(entry.txtPath);
        if (QFileInfo::exists(entry.txtPath))
            undo::moveToTrash(entry.txtPath);
        if (entry.hadTxt) {
            if (!QFileInfo::exists(entry.backupPath))
                throw ActionError(baseName(entry.txtPath));
            undo::copyBack(entry.backupPath, entry.txtPath);
            undo::removeDir(entry.backupDir);
        }
        reload << entry.origPath;
    }
    const QString focus = focusPath.isEmpty() && !reload.isEmpty() ? reload.first() : focusPath;
    reloadPaths(reload, focus, true);
    m_list->setFocus();
}

// ---------------------------------------------------------------------- Löschen --

void MainWindow::deleteSelection()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        dialogs::info(this, QStringLiteral("Delete Document"), QStringLiteral("No visible document is selected in the current filter."));
        return;
    }
    const QString text = paths.size() == 1 ? QStringLiteral("Move this document to the system trash?\n\n%1").arg(baseName(paths.first()))
                                           : QStringLiteral("Move %1 selected document(s) to the system trash?").arg(paths.size());
    if (!dialogs::question(this, QStringLiteral("Delete Document"), text))
        return;
    trashWithUndo(paths, paths.size() == 1 ? QStringLiteral("Delete %1").arg(baseName(paths.first()))
                                           : QStringLiteral("Delete %1 documents").arg(paths.size()));
}

void MainWindow::trashWithUndo(const QStringList &docPaths, const QString &description)
{
    const QString focus = m_list->neighbourAfterRemoval(docPaths);
    QStringList targets;
    for (const QString &path : docPaths) {
        if (QFileInfo::exists(path) && !targets.contains(path))
            targets << path;
        const QString txt = existingTxtFor(path);
        // Eine gleichnamige .txt, die selbst als Dokument in der Liste steht, ist kein Begleittext.
        const bool independent = txt != primaryTxtPath(path) && m_model->documentForPath(txt) != nullptr;
        if (!txt.isEmpty() && !independent && !targets.contains(txt))
            targets << txt;
    }
    if (targets.isEmpty())
        return;
    for (const QString &target : std::as_const(targets))
        releaseFile(target);
    const QString dir = undo::makeCacheDir(QStringLiteral("delete"));
    QList<QPair<QString, QString>> files;
    try {
        for (const QString &target : std::as_const(targets)) {
            const QString copy = undo::backupInto(dir, target);
            files.append({copy, target});
            undo::moveToTrash(target);
        }
    } catch (const ActionError &error) {
        for (auto it = files.crbegin(); it != files.crend(); ++it)
            if (!QFileInfo::exists(it->second))
                undo::copyFileKeepingTimes(it->first, it->second);
        undo::removeDir(dir);
        dialogs::critical(this, QStringLiteral("Delete Error"),
                          QStringLiteral("Could not delete the selected file(s):\n%1").arg(error.message()));
        reloadPaths(docPaths, QString(), false);
        return;
    }
    afterPathsRemoved(docPaths, focus);
    m_undo.push(
        description,
        [this, files, dir, docPaths] {
            for (const auto &[copy, original] : files)
                if (QFileInfo::exists(original))
                    throw ActionError(baseName(original));
            for (const auto &[copy, original] : files)
                if (QFileInfo::exists(copy))
                    undo::copyBack(copy, original);
            undo::removeDir(dir);
            reloadPaths(docPaths, QString(), false);
            if (m_list->selectPaths(docPaths, QString(), true, true))
                showPreview(m_list->topSelectedPath(), true);
            m_list->setFocus();
        },
        [dir] { undo::removeDir(dir); });
}

void MainWindow::trashWithoutUndo(const QStringList &paths)
{
    for (const QString &path : paths) {
        if (!QFileInfo::exists(path))
            continue;
        releaseFile(path);
        undo::moveToTrash(path);
    }
}

void MainWindow::afterPathsRemoved(const QStringList &docPaths, const QString &focusPath)
{
    const bool activeGone = !m_activePath.isEmpty() && !QFileInfo::exists(m_activePath);
    if (activeGone) {
        m_activePath.clear();
        m_tagArea->setActiveOrigPath(QString());
    }
    if (!QFileInfo::exists(m_rememberedPath))
        m_rememberedPath.clear();
    const bool hasFocus = !focusPath.isEmpty() && QFileInfo::exists(focusPath);
    reloadPaths(docPaths, hasFocus ? focusPath : QString(), true);
    if (!hasFocus && m_activePath.isEmpty()) {
        const QString top = m_list->topSelectedPath();
        if (!top.isEmpty()) {
            showPreview(top, true);
        } else {
            updateTagsArea();
            if (m_rightPaneVisible)
                showStartImage();
        }
    }
    updateActionButtons();
    m_list->setFocus();
}

// ------------------------------------------------------- Umbenennen, Datum setzen --

void MainWindow::renameDocument(const QString &path)
{
    if (path.isEmpty() || !QFileInfo::exists(path))
        return;
    const QFileInfo info(path);
    const QString suffix = info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix();
    const QString stem = info.suffix().isEmpty() ? info.fileName() : info.completeBaseName();
    QString text = stem;
    if (!dialogs::getText(this, QStringLiteral("Rename Document"), QStringLiteral("New file name:"), &text))
        return;
    text = text.trimmed();
    if (text.isEmpty() || text == stem)
        return;
    if (!isValidFileName(text + suffix)) {
        dialogs::warning(this, QStringLiteral("Rename Document"), QStringLiteral("This file name contains characters that are not allowed."));
        return;
    }
    const QString target = info.absolutePath() + QLatin1Char('/') + text + suffix;
    if (QFileInfo::exists(target) || QFileInfo::exists(primaryTxtPath(target))) {
        dialogs::warning(this, QStringLiteral("Rename Document"),
                         QStringLiteral("A file with this name already exists:\n%1").arg(baseName(target)));
        return;
    }
    try {
        applyRename(clean(path), target, true);
    } catch (const ActionError &error) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not rename original file:\n%1").arg(error.message()));
    }
}

void MainWindow::applyRename(const QString &from, const QString &to, bool pushUndo)
{
    if (!QFileInfo::exists(from))
        throw ActionError(baseName(from));
    if (QFileInfo::exists(to))
        throw ActionError(QStringLiteral("%1 already exists.").arg(baseName(to)));
    const bool wasActive = m_activePath == from;
    const QString oldTxt = existingTxtFor(from);
    releaseFile(from);
    if (!QFile::rename(from, to))
        throw ActionError(baseName(from));
    if (!oldTxt.isEmpty() && oldTxt != from && !QFile::rename(oldTxt, primaryTxtPath(to)))
        dialogs::warning(this, QStringLiteral("Warning"),
                         QStringLiteral("Renamed original but failed to rename text file:\n%1").arg(baseName(oldTxt)));
    if (wasActive)
        m_activePath = to;
    if (m_rememberedPath == from)
        m_rememberedPath = to;
    if (pushUndo)
        m_undo.push(QStringLiteral("Rename %1").arg(baseName(to)), [this, from, to] { applyRename(to, from, false); });
    reloadPaths({from, to}, to, true);
    m_list->setFocus();
}

void MainWindow::setIssueDate(const QString &path)
{
    if (path.isEmpty() || !QFileInfo::exists(path))
        return;
    SetDateDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted || dialog.date().isEmpty())
        return;
    const QFileInfo info(path);
    // Ein vorhandenes Datum am Namensanfang wird ersetzt statt verdoppelt.
    static const QRegularExpression datePrefix(QStringLiteral(R"(^\d{2}-\d{2}-\d{2}[ _-]*)"));
    QString name = info.fileName();
    name.remove(datePrefix);
    const QString target = info.absolutePath() + QLatin1Char('/') + dialog.date() + QLatin1Char(' ') + name;
    if (target == clean(path))
        return;
    if (QFileInfo::exists(target)) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not rename file: %1 already exists.").arg(baseName(target)));
        return;
    }
    try {
        applyRename(clean(path), target, true);
    } catch (const ActionError &error) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not rename file: %1").arg(error.message()));
    }
}

// ------------------------------------------------------------------- Umwandeln --

bool MainWindow::ensureConvertible(const QStringList &paths, bool forPrint)
{
    QStringList issues;
    bool officeOnly = true;
    for (const QString &path : paths) {
        QString problem;
        if (!QFileInfo::exists(path)) {
            if (forPrint)
                continue;
            problem = QStringLiteral("File not found");
        } else if (pdftools::isOfficeFile(path) && pdftools::findOfficeConverter().isEmpty()) {
            problem = QStringLiteral("LibreOffice/soffice");
        } else if (!isPdfPath(path) && !pdftools::isPdfConvertible(path)) {
            problem = QStringLiteral("No PDF converter available");
        }
        if (problem.isEmpty())
            continue;
        officeOnly = officeOnly && problem == QLatin1String("LibreOffice/soffice");
        issues << QStringLiteral("<b>%1</b> <i>(%2)</i><br>").arg(baseName(path).toHtmlEscaped(), problem.toHtmlEscaped());
    }
    if (issues.isEmpty())
        return true;
    if (officeOnly)
        dialogs::info(this, QStringLiteral("PDF Convert"),
                      QStringLiteral("Can not convert Office documents due to missing plugins: <b>LibreOffice/soffice</b>. Please install "
                                     "LibreOffice to convert your office documents to PDF with JusticeViewer."),
                      true);
    else
        dialogs::info(this, QStringLiteral("Missing Converter"),
                      QStringLiteral("First, please install missing encoder/renderer/plugin to convert (to PDF) your files:<br>") + issues.join(QString()),
                      true);
    return false;
}

MainWindow::GeneratedTarget MainWindow::prepareGeneratedTarget(QString name, Destination destination, int forcedAction, bool allowApplyAll)
{
    GeneratedTarget target;
    target.rememberedAction = forcedAction;
    if (!name.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive))
        name += QStringLiteral(".pdf");
    if (!isValidFileName(name)) {
        dialogs::warning(this, QStringLiteral("Error"), QStringLiteral("This file name contains characters that are not allowed."));
        target.cancelled = true;
        return target;
    }
    QString dir;
    if (destination == Destination::Database) {
        if (importRunning()) {
            dialogs::warning(this, QStringLiteral("Import in Progress"), QStringLiteral("An import is already running. Please wait."));
            target.cancelled = true;
            return target;
        }
        dir = m_docDir;
        target.tempDir = std::make_shared<QTemporaryDir>();
        target.outputPath = target.tempDir->filePath(name);
    } else {
        dir = exportDir();
        target.outputPath = dir + QLatin1Char('/') + name;
    }
    if (!QDir().mkpath(dir)) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not create target folder: %1").arg(dir));
        target.cancelled = true;
        return target;
    }
    target.targetPath = dir + QLatin1Char('/') + name;
    if (QFileInfo::exists(target.targetPath)) {
        int action = forcedAction;
        if (action < 0) {
            const dialogs::OverwriteAnswer answer = dialogs::askOverwrite(this, target.targetPath, allowApplyAll);
            action = answer.action;
            if (answer.applyAll && action != Action::Cancel)
                target.rememberedAction = action;
        }
        if (action != Action::Overwrite) {
            target.cancelled = action == Action::Cancel;
            target.skipped = action == Action::Skip;
            return target;
        }
    }
    target.ok = true;
    return target;
}

void MainWindow::importGeneratedPdf(const GeneratedTarget &target, const QString &noticeTitle, const QString &openLabel)
{
    try {
        if (QFileInfo::exists(target.targetPath)) {
            const QString txt = existingTxtFor(target.targetPath);
            trashWithoutUndo(txt.isEmpty() ? QStringList{target.targetPath} : QStringList{target.targetPath, txt});
        }
    } catch (const ActionError &error) {
        dialogs::critical(this, QStringLiteral("Error"), error.message());
        return;
    }
    if (target.tempDir)
        m_importTempDirs << target.tempDir;
    if (!noticeTitle.isEmpty())
        m_pendingNotice = PendingNotice{noticeTitle, openLabel, {target.targetPath}, false};
    startImport({target.outputPath});
}

void MainWindow::showGeneratedNotice(const PendingNotice &notice)
{
    QStringList paths;
    for (const QString &path : notice.paths)
        if (QFileInfo::exists(path))
            paths << path;
    if (paths.isEmpty())
        return;
    const QString intro = paths.size() == 1 ? QStringLiteral("PDF successfully created")
                                            : QStringLiteral("%1 PDF files created successfully").arg(paths.size());
    QList<ToastAction> actions;
    if (paths.size() == 1)
        actions << ToastAction{notice.openLabel.isEmpty() ? QStringLiteral("Open PDF") : notice.openLabel,
                               [this, paths] { openPathChecked(paths.first()); }};
    actions << ToastAction{QStringLiteral("Open Folder"), [this, paths] { openPathChecked(QFileInfo(paths.first()).absolutePath()); }}
            << ToastAction{QStringLiteral("Send to Merger"), [this, paths] { sendToMerger(paths); }};
    showSuccessToast(notice.title, intro, paths, actions);
}

void MainWindow::showToast(ToastKind kind, const QString &title, const QString &html, const QList<ToastAction> &actions)
{
    if (m_shuttingDown)
        return;
    if (!m_toastHost)
        m_toastHost = new ToastHost(this, m_status);
    m_toastHost->showToast(kind, title, html, actions);
}

void MainWindow::showSuccessToast(const QString &title, const QString &intro, const QStringList &paths,
                                  const QList<ToastAction> &actions)
{
    showToast(ToastKind::Success, title, ToastHost::fileListHtml(intro, paths), actions);
}

void MainWindow::sendToMerger(const QStringList &paths)
{
    QStringList pdfs;
    for (const QString &path : paths)
        if (QFileInfo::exists(path) && isPdfPath(path))
            pdfs << path;
    if (pdfs.isEmpty())
        return;
    m_mergerList->addFileItems(pdfs);
    m_tabs->setCurrentIndex(tabIndexById(QStringLiteral("merger")));
    m_mergerList->setFocus();
}

void MainWindow::convertSelectionToPdf()
{
    QStringList sources;
    for (const QString &path : selectedPaths())
        if (pdftools::isPdfConvertible(path))
            sources << path;
    if (sources.isEmpty()) {
        dialogs::warning(this, QStringLiteral("PDF Convert"), QStringLiteral("None of the selected documents can be converted to PDF."));
        return;
    }
    convertBatch(sources, Destination::Database, QStringLiteral("PDF Convert"), QString(), QString());
}

void MainWindow::convertConverterList(Destination destination)
{
    const QStringList sources = m_converterList->paths();
    if (sources.isEmpty()) {
        dialogs::warning(this, QStringLiteral("Converter"),
                         QStringLiteral("Please add at least one PDF-convertible non-PDF file to the Converter."));
        return;
    }
    const ConvertResult result = convertBatch(sources, destination, QStringLiteral("Converter"), QStringLiteral("Conversion Complete"),
                                              QStringLiteral("Open Converted PDF"));
    m_converterList->removePaths(result.completedSources);
    scheduleSelectionUiUpdate();
}

MainWindow::ConvertResult MainWindow::convertBatch(const QStringList &rawSources, Destination destination, const QString &undoLabel,
                                                   const QString &successTitle, const QString &openLabel)
{
    ConvertResult result;
    QStringList sources;
    for (const QString &path : rawSources)
        if (!isPdfPath(path) && pdftools::isPdfConvertible(path))
            sources << clean(path);
    if (sources.isEmpty() || !ensureConvertible(sources, false))
        return result;
    const bool toDatabase = destination == Destination::Database;
    if (toDatabase) {
        if (importRunning()) {
            dialogs::warning(this, QStringLiteral("Import in Progress"), QStringLiteral("An import is already running. Please wait."));
            return result;
        }
        if (scanRunning()) {
            dialogs::warning(this, QStringLiteral("Scan in Progress"), QStringLiteral("A scan is already running. Please wait."));
            return result;
        }
    }
    auto tempDir = std::make_shared<QTemporaryDir>();
    QMap<QString, QStringList> tagsByOutput;
    QMap<QString, QString> textByOutput;
    QStringList outputs, createdExports;
    QHash<QString, int> nameCount;
    int remembered = -1;
    QString failure;
    for (int i = 0; i < sources.size() && failure.isEmpty(); ++i) {
        const QString &source = sources.at(i);
        const QString stem = QFileInfo(source).completeBaseName();
        QString output, target;
        if (toDatabase) {
            const int count = ++nameCount[stem.toLower()];
            const QString name = count > 1 ? QStringLiteral("%1 (%2).pdf").arg(stem).arg(count) : stem + QStringLiteral(".pdf");
            output = tempDir->filePath(name);
            target = m_docDir + QLatin1Char('/') + name;
        } else {
            const GeneratedTarget prepared = prepareGeneratedTarget(stem, Destination::Export, remembered, true);
            remembered = prepared.rememberedAction;
            if (prepared.cancelled) {
                result.cancelled = true;
                break;
            }
            if (!prepared.ok) {
                result.skippedSources << source;
                continue;
            }
            output = target = prepared.outputPath;
        }
        m_status->showStatus(QStringLiteral("Converting: %1").arg(baseName(source)), int(i * 100 / sources.size()));
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QString error;
        if (!pdftools::convertToPdf(source, output, &error) || !QFileInfo::exists(output)) {
            failure = error.isEmpty() ? QStringLiteral("The PDF file could not be created for %1.").arg(baseName(source)) : error;
            break;
        }
        result.generated << target;
        result.completedSources << source;
        if (toDatabase) {
            outputs << output;
            tagsByOutput.insert(output, realTags(tagsOfTxt(existingTxtFor(source))));
            if (pdftools::isDirectTextFile(source)) {
                textByOutput.insert(output, readTextFile(source));
            } else if (pdftools::isOfficeFile(source)) {
                const QString layer = formatScannedPagesText(pdfTextLayer(output));
                if (layer.trimmed().size() >= 20)
                    textByOutput.insert(output, layer);
            }
        } else {
            createdExports << output;
        }
    }
    if (!failure.isEmpty()) {
        for (const QString &file : std::as_const(createdExports))
            QFile::remove(file);
        m_status->showStatus(QStringLiteral("Error: %1").arg(failure), 100, false, true);
        m_status->scheduleHide(1800);
        return ConvertResult();
    }
    m_status->hideStatus();
    if (result.generated.isEmpty())
        return result;
    if (toDatabase) {
        m_importTempDirs << tempDir;
        if (!successTitle.isEmpty())
            m_pendingNotice = PendingNotice{successTitle, openLabel, result.generated, true};
        startImport(outputs, tagsByOutput, textByOutput, undoLabel);
    } else if (!successTitle.isEmpty()) {
        showGeneratedNotice({successTitle, openLabel, result.generated, false});
    }
    return result;
}

// ----------------------------------------------------------------------- Export --

QStringList MainWindow::copyToExport(const QStringList &sources, QStringList *skipped)
{
    const QString dir = exportDir();
    if (!QDir().mkpath(dir)) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not create export folder: %1").arg(dir));
        return {};
    }
    QStringList existing;
    int same = 0;
    for (const QString &source : sources) {
        if (!QFileInfo::exists(source))
            continue;
        existing << source;
        same += clean(source) == clean(dir + QLatin1Char('/') + baseName(source)) ? 1 : 0;
    }
    if (same > 0) {
        dialogs::warning(this, QStringLiteral("Export Error"),
                         existing.size() == 1 ? QStringLiteral("The existing file seems to be the same file you want to export.")
                                              : QStringLiteral("Existing files seem to be the same files you want to export."));
        return {};
    }
    QStringList completed;
    int remembered = -1;
    for (const QString &source : std::as_const(existing)) {
        const QString target = dir + QLatin1Char('/') + baseName(source);
        if (QFileInfo::exists(target)) {
            int action = remembered;
            if (action < 0) {
                const dialogs::OverwriteAnswer answer = dialogs::askOverwrite(this, target, true);
                action = answer.action;
                if (answer.applyAll && action != Action::Cancel)
                    remembered = action;
            }
            if (action == Action::Cancel)
                break;
            if (action == Action::Skip) {
                if (skipped)
                    *skipped << source;
                continue;
            }
        }
        if (undo::copyFileKeepingTimes(source, target))
            completed << source;
        else
            dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not copy %1 to the export folder.").arg(baseName(source)));
    }
    return completed;
}

void MainWindow::exportCollector()
{
    const QStringList completed = copyToExport(m_collectorList->paths());
    if (completed.isEmpty())
        return;
    const QString intro = completed.size() == 1 ? QStringLiteral("1 document exported successfully")
                                                : QStringLiteral("%1 documents exported successfully").arg(completed.size());
    showSuccessToast(QStringLiteral("Export Complete"), intro, completed,
                     {ToastAction{QStringLiteral("Open Folder"), [this] { openExportFolder(); }}});
    m_collectorList->removePaths(completed);
    scheduleSelectionUiUpdate();
}

void MainWindow::quickExport()
{
    const QStringList completed = copyToExport(selectedPaths());
    if (completed.isEmpty())
        return;
    const QString intro = completed.size() == 1 ? QStringLiteral("1 document exported successfully")
                                                : QStringLiteral("%1 documents exported successfully").arg(completed.size());
    showSuccessToast(QStringLiteral("Export Complete"), intro, completed,
                     {ToastAction{QStringLiteral("Open Folder"), [this] { openExportFolder(); }}});
}

// ----------------------------------------------------------- Zusammenfügen, Teilen --

void MainWindow::mergeList(Destination destination)
{
    const QStringList paths = m_mergerList->paths();
    if (paths.isEmpty())
        return;
    if (paths.size() < 2) {
        dialogs::info(this, QStringLiteral("Merger"),
                      QStringLiteral("Please add another document to the Merger or use the 'PDF-Convert' button to convert single files."));
        return;
    }
    if (!ensureConvertible(paths, false))
        return;
    QString name = QStringLiteral("merged_document");
    if (!dialogs::getText(this, QStringLiteral("Merge PDFs"), QStringLiteral("New document name:"), &name) || name.trimmed().isEmpty())
        return;
    const GeneratedTarget target = prepareGeneratedTarget(name.trimmed(), destination);
    if (!target.ok)
        return;

    QTemporaryDir work;
    QStringList inputs;
    QString error;
    m_status->showStatus(QStringLiteral("Merging: %1").arg(baseName(target.targetPath)), 0, true);
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    for (int i = 0; i < paths.size() && error.isEmpty(); ++i) {
        if (!QFileInfo::exists(paths.at(i)))
            continue;
        if (isPdfPath(paths.at(i))) {
            inputs << paths.at(i);
        } else {
            const QString converted = work.filePath(QStringLiteral("merge_item_%1.pdf").arg(i + 1));
            if (pdftools::convertToPdf(paths.at(i), converted, &error))
                inputs << converted;
        }
    }
    if (error.isEmpty()) {
        releaseFile(target.targetPath);
        pdftools::merge(inputs, target.outputPath, &error);
    }
    m_status->hideStatus();
    if (!error.isEmpty()) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("An error occurred during merging:\n%1").arg(error));
        return;
    }
    const int count = int(paths.size());
    m_mergerList->clear();
    scheduleSelectionUiUpdate();
    if (destination == Destination::Database) {
        importGeneratedPdf(target);
        return;
    }
    const QString merged = target.targetPath;
    showSuccessToast(QStringLiteral("Merge Complete"), QStringLiteral("%1 files merged successfully").arg(count), {merged},
                     {ToastAction{QStringLiteral("Open Merged PDF"), [this, merged] { openPathChecked(merged); }},
                      ToastAction{QStringLiteral("Open Folder"), [this] { openExportFolder(); }}});
}

void MainWindow::validateSplitPages()
{
    static const QRegularExpression valid(QStringLiteral(R"(^\s*([1-9]\d*(\s*-\s*[1-9]\d*)?(\s*,\s*[1-9]\d*(\s*-\s*[1-9]\d*)?)*)\s*,?\s*$)"));
    m_splitErrorTimer->stop();
    const QString text = m_splitPages->text().trimmed();
    if (text.isEmpty() || valid.match(text).hasMatch()) {
        m_splitError->hide();
    } else {
        m_splitError->show();
        m_splitErrorTimer->start();
    }
    // Einzeln genannte Seiten erscheinen als Haken an den Miniaturen der Vorschau.
    const QStringList listed = m_splitterList->paths();
    if (!listed.isEmpty() && listed.first() == m_pdfPanel->path()) {
        QList<int> pages;
        for (const QString &token : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            bool ok = false;
            const int page = token.trimmed().toInt(&ok);
            if (ok && page >= 1 && page <= m_pdfPanel->pageCount() && !pages.contains(page))
                pages << page;
        }
        m_pdfPanel->setSplitSelectedPages(pages);
    }
}

void MainWindow::clearSplitterUi()
{
    m_splitterList->clear();
    m_splitPages->clear();
    m_splitName->clear();
    if (m_pdfPanel)
        m_pdfPanel->setSplitSelectedPages({});
    scheduleSelectionUiUpdate();
}

void MainWindow::splitPdf(Destination destination)
{
    const QStringList listed = m_splitterList->paths();
    if (listed.isEmpty()) {
        dialogs::warning(this, QStringLiteral("Warning"), QStringLiteral("Please add a PDF file to split."));
        return;
    }
    const QString source = listed.first();
    const QString spec = m_splitPages->text().trimmed(), name = m_splitName->text().trimmed();
    if (spec.isEmpty() || name.isEmpty()) {
        dialogs::warning(this, QStringLiteral("Warning"), QStringLiteral("Pages and Name fields cannot be empty."));
        return;
    }
    // Seitenangabe: Seiten und aufsteigende Bereiche, durch Komma getrennt; Reihenfolge und Wiederholungen bleiben.
    const int total = pdfPageCount(source);
    static const QRegularExpression single(QStringLiteral(R"(^(\d+)$)")), range(QStringLiteral(R"(^(\d+)-(\d+)$)"));
    QList<int> pages;
    QString error;
    QString compact = spec;
    compact.remove(QLatin1Char(' '));
    for (const QString &part : compact.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        if (const auto m = single.match(part); m.hasMatch()) {
            const int page = m.captured(1).toInt();
            if (page < 1 || page > total)
                error = QStringLiteral("Invalid page number: %1").arg(page);
            else
                pages << page;
        } else if (const auto r = range.match(part); r.hasMatch()) {
            const int from = r.captured(1).toInt(), to = r.captured(2).toInt();
            if (from > to || from < 1 || to > total)
                error = QStringLiteral("Invalid page range: %1-%2").arg(from).arg(to);
            else
                for (int page = from; page <= to; ++page)
                    pages << page;
        } else {
            error = QStringLiteral("Invalid entry: %1").arg(part);
        }
        if (!error.isEmpty())
            break;
    }
    if (!error.isEmpty()) {
        dialogs::critical(this, QStringLiteral("Error"), error);
        return;
    }
    if (pages.isEmpty()) {
        dialogs::warning(this, QStringLiteral("Warning"), QStringLiteral("No valid pages selected to split."));
        return;
    }
    const GeneratedTarget target = prepareGeneratedTarget(name, destination);
    if (!target.ok)
        return;
    // Beim Überschreiben der Quelle selbst erst in eine Zwischendatei schreiben.
    const bool ontoSource = clean(target.outputPath) == clean(source);
    const QString output = ontoSource ? target.outputPath + QStringLiteral(".jvtmp") : target.outputPath;
    if (!pdftools::extractPages(source, pages, output, &error)) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("An error occurred during splitting:\n%1").arg(error));
        return;
    }
    if (ontoSource) {
        releaseFile(source);
        pdftools::overwriteInPlace(output, target.outputPath);
        QFile::remove(output);
    }
    clearSplitterUi();
    if (destination == Destination::Database) {
        importGeneratedPdf(target, QStringLiteral("Splitting Complete"), QStringLiteral("Open Split PDF"));
        return;
    }
    const QString split = target.targetPath;
    showSuccessToast(QStringLiteral("Splitting Complete"), QStringLiteral("PDF successfully split"), {split},
                     {ToastAction{QStringLiteral("Open Split PDF"), [this, split] { openPathChecked(split); }},
                      ToastAction{QStringLiteral("Open Folder"), [this] { openExportFolder(); }},
                      ToastAction{QStringLiteral("Send to Merger"), [this, split] { sendToMerger({split}); }}});
}

// ---------------------------------------------------------------------- Drucken --

void MainWindow::printSelection()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        dialogs::warning(this, QStringLiteral("Print"), QStringLiteral("No document selected for printing."));
        return;
    }
    if (!ensureConvertible(paths, true))
        return;
    if (paths.size() > 1) {
        m_printerList->addFileItems(paths);
        m_tabs->setCurrentIndex(tabIndexById(QStringLiteral("printer")));
        m_printerList->setFocus();
        scheduleSelectionUiUpdate();
        return;
    }
    PrintRequest request;
    request.path = paths.first();
    // Ist gerade die Textansicht dieses Dokuments offen, wird der Text gedruckt (samt ungespeicherter Änderungen).
    if (m_rightPaneVisible && m_stack->currentWidget() == m_textPanel
        && (m_textPanel->origPath() == request.path || m_textPanel->txtPath() == request.path)) {
        request.useText = true;
        request.text = m_textPanel->text();
    }
    m_printer->enqueue(request);
}

void MainWindow::quickPrint()
{
    const QStringList paths = m_list->selectedPaths();
    if (paths.isEmpty() || !std::all_of(paths.begin(), paths.end(), [this](const QString &p) { return isPrintable(p); }))
        return;
    if (!ensureConvertible(paths, true))
        return;
    for (const QString &path : paths) {
        PrintRequest request;
        request.path = path;
        request.silent = true;
        m_printer->enqueue(request);
    }
}

void MainWindow::printQueue()
{
    const QStringList listed = m_printerList->paths();
    if (listed.isEmpty()) {
        dialogs::warning(this, QStringLiteral("Printer Queue"), QStringLiteral("Please add documents to the printer queue first."));
        return;
    }
    if (m_printer->hasQueueJobs()) {
        dialogs::info(this, QStringLiteral("Printer Queue"), QStringLiteral("The printer queue is already being processed."));
        return;
    }
    m_printerList->resetAllStatuses();
    QStringList paths;
    for (const QString &path : listed)
        if (QFileInfo::exists(path))
            paths << path;
    if (!ensureConvertible(paths, true))
        return;
    for (const QString &path : std::as_const(paths)) {
        PrintRequest request;
        request.path = path;
        request.silent = true;
        request.queuePath = path;
        m_printer->enqueue(request);
    }
}

// -------------------------------------------------------------- Undo, PDF drehen --

void MainWindow::undoLast()
{
    if (m_undo.isEmpty() || QApplication::activeModalWidget())
        return;
    QString error;
    if (!m_undo.undoLast(&error)) {
        dialogs::critical(this, QStringLiteral("Undo Error"), QStringLiteral("Could not undo the last action:\n%1").arg(error));
        reloadAll();
    }
}

void MainWindow::undoToIndex(int index1Based)
{
    const int total = m_undo.count();
    if (total == 0 || index1Based < 1 || index1Based > total)
        return;
    const int count = total - index1Based + 1;
    if (count >= 2
        && !dialogs::question(this, QStringLiteral("Undo Multiple Actions"),
                              QStringLiteral("Do you want to undo all these actions from %1. to %2.?").arg(index1Based).arg(total)))
        return;
    for (int i = 0; i < count; ++i) {
        QString error;
        if (!m_undo.undoLast(&error)) {
            dialogs::critical(this, QStringLiteral("Undo Error"), QStringLiteral("Could not undo the selected actions:\n%1").arg(error));
            reloadAll();
            break;
        }
    }
}

void MainWindow::commitRotation()
{
    const QString path = m_pdfPanel->path();
    const QHash<int, int> rotations = m_pdfPanel->pendingRotations();
    if (path.isEmpty() || rotations.isEmpty())
        return;
    const int page = m_pdfPanel->view()->currentPage();
    const bool wasShown = m_stack->currentWidget() == m_pdfPanel;
    m_pdfPanel->clear();
    QString error;
    const bool ok = pdftools::rotatePages(path, rotations, &error);
    if (wasShown && m_activePath == path) {
        m_pdfPanel->showPdf(path);
        m_pdfPanel->view()->jumpToPage(page);
    }
    if (!ok) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not rotate the PDF page(s):\n%1").arg(error));
        return;
    }
    // Nur die gedrehten Seiten neu erkennen.
    if (!existingTxtFor(path).isEmpty()) {
        QList<int> pages;
        for (auto it = rotations.constBegin(); it != rotations.constEnd(); ++it)
            if (it.value() % 4 != 0)
                pages << it.key() + 1;
        std::sort(pages.begin(), pages.end());
        if (!pages.isEmpty())
            queueRescans({{path, pages}});
    }
}

} // namespace jv
