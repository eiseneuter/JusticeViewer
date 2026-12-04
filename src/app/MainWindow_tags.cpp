// Tag-Knöpfe (Filter) und alle Tag-Aktionen: global und je Dokument.
#include "MainWindow.h"

#include "core/Paths.h"
#include "core/TextFormat.h"
#include "ui/Dialogs.h"
#include "ui/DocListModel.h"
#include "ui/DocListView.h"
#include "ui/TextPreviewPanel.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <QRegularExpression>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMenu>
#include <QPainter>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QWidgetAction>

namespace jv {

namespace {

QIcon tagCheckIcon(bool checked)
{
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    theme::paintCheckBox(&p, QRect(1, 1, 14, 14), checked ? 1 : 0);
    return QIcon(pm);
}

QString tagButtonStyle(bool untagged)
{
    const QString normal = untagged ? theme::kDanger : theme::kRaised;
    const QString hover = untagged ? theme::kRedHover : theme::kRaisedHover;
    const QString exclude = theme::kExclude;
    const QString excludeHover = theme::kExcludeHover;
    // Im hellen Schema hebt ein feiner Rand die neutralen Knöpfe vom Fenstergrund ab.
    const QString border = untagged || !theme::isLight() ? QStringLiteral("none")
                                                         : QStringLiteral("1px solid %1").arg(theme::kBorder);
    return QStringLiteral(
               "QToolButton { background-color: %1; color: %5; border: %9; border-radius: %6px;"
               " padding: 3px 20px 3px 8px; font-size: 12px; text-align: left; }"
               "QToolButton:hover, QToolButton:pressed, QToolButton:focus { background-color: %2; }"
               "QToolButton:checked { background-color: %7; color: %10; border-color: %7; }"
               "QToolButton[filter_mode=\"exclude\"] { background-color: %3; color: %11; border-color: %3; }"
               "QToolButton[filter_mode=\"exclude\"]:hover { background-color: %4; }"
               "QToolButton::menu-button { width: 18px; border: none; border-left: 1px solid %8;"
               " border-top-right-radius: %6px; border-bottom-right-radius: %6px; }"
               "QToolButton::menu-arrow, QToolButton::menu-indicator { image: none; width: 0px; height: 0px; }")
        .arg(normal, hover, exclude, excludeHover, untagged ? theme::kOnColor : theme::kText)
        .arg(theme::kRadius)
        .arg(theme::kAccent, untagged || !theme::isLight() ? theme::kBg : theme::kBorder, border, theme::kAccentText, theme::kOnColor);
}

} // namespace

// --------------------------------------------------------------- globale Tagliste --

QStringList MainWindow::readGlobalTags() const
{
    m_manager->loadTags();
    return m_manager->tags();
}

bool MainWindow::writeGlobalTags(const QStringList &tags)
{
    QStringList clean;
    for (const QString &tag : tags)
        if (!tag.trimmed().isEmpty() && tag != kUntagged)
            clean << tag.trimmed();
    if (clean.isEmpty())
        clean << QStringLiteral("Other");
    // Geschrieben wird immer die datenbankeigene Datei.
    const QString file = dbSpecificTagsFile(m_docDir);
    if (!writeTextFile(file, clean.join(QLatin1Char('\n')) + QLatin1Char('\n'))) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not save tags.txt: %1").arg(file));
        return false;
    }
    m_manager->loadTags();
    return true;
}

void MainWindow::rebuildTagButtons()
{
    auto *layout = static_cast<QHBoxLayout *>(m_tagContainer->layout());
    for (DraggableTagFilterButton *button : std::as_const(m_tagButtons)) {
        layout->removeWidget(button);
        button->hide();
        button->deleteLater();
    }
    m_tagButtons.clear();

    QStringList display = m_manager->tags();
    if (m_manager->hasUntaggedDocuments())
        display << kUntagged;
    const QSet<QString> known(display.begin(), display.end());
    m_include.intersect(known);
    m_exclude.intersect(known);

    for (const QString &tag : std::as_const(display)) {
        const bool untagged = tag == kUntagged;
        auto *button = new DraggableTagFilterButton(tag, m_tagContainer);
        button->setCheckable(true);
        button->setPopupMode(QToolButton::MenuButtonPopup);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        button->setFixedHeight(28);
        button->setStyleSheet(tagButtonStyle(untagged));
        connect(button, &QToolButton::clicked, this, [this, tag] { onTagButtonClicked(tag); });

        auto *menu = new QMenu(button);
        theme::styleMenu(menu);
        QAction *exclude = menu->addAction(tagCheckIcon(false), QStringLiteral("Exclude"));
        exclude->setObjectName(QStringLiteral("exclude"));
        connect(exclude, &QAction::triggered, this, [this, tag] { onTagExcludeToggled(tag, !m_exclude.contains(tag)); });
        if (!untagged) {
            connect(menu->addAction(QStringLiteral("Rename")), &QAction::triggered, this, [this, tag] { renameTagDialog(tag); });
            auto *removeButton = new QPushButton(QStringLiteral("Remove"), menu);
            removeButton->setCursor(Qt::PointingHandCursor);
            removeButton->setStyleSheet(theme::buttonStyle(theme::ButtonRole::Red) + QStringLiteral(" QPushButton { margin: 4px 6px 2px 6px; padding: 4px 10px; }"));
            auto *removeAction = new QWidgetAction(menu);
            removeAction->setDefaultWidget(removeButton);
            menu->addAction(removeAction);
            connect(removeButton, &QPushButton::clicked, this, [this, tag, menu] {
                menu->close();
                if (dialogs::question(this, QStringLiteral("Remove Tag"),
                                      QStringLiteral("Do you really want to remove the tag <b>%1</b>?<br>This will also remove this tag from "
                                                     "all documents.<br>You can restore the tag with the Undo button later.")
                                          .arg(tag.toHtmlEscaped()),
                                      true))
                    deleteGlobalTag(tag, true);
            });
        }
        button->setMenu(menu);
        layout->addWidget(button);
        m_tagButtons << button;
    }
    syncTagButtonStates();
    setupTabOrder();
    QTimer::singleShot(0, this, &MainWindow::refreshTagScrollButtons);
}

void MainWindow::syncTagButtonStates()
{
    for (DraggableTagFilterButton *button : std::as_const(m_tagButtons)) {
        const QString tag = button->text();
        const bool excluded = m_exclude.contains(tag), included = m_include.contains(tag);
        QSignalBlocker block(button);
        button->setChecked(included || excluded);
        button->setProperty("filter_mode", excluded ? QStringLiteral("exclude") : included ? QStringLiteral("include") : QStringLiteral("none"));
        button->style()->unpolish(button);
        button->style()->polish(button);
        button->update();
        if (button->menu()) {
            if (QAction *action = button->menu()->findChild<QAction *>(QStringLiteral("exclude")))
                action->setIcon(tagCheckIcon(excluded));
        }
    }
    updateSearchControls();
}

void MainWindow::onTagButtonClicked(const QString &tag)
{
    if (m_exclude.contains(tag))
        m_exclude.remove(tag);
    else if (m_include.contains(tag))
        m_include.remove(tag);
    else
        m_include.insert(tag);
    afterFilterChange();
}

void MainWindow::onTagExcludeToggled(const QString &tag, bool exclude)
{
    if (exclude) {
        m_include.remove(tag);
        m_exclude.insert(tag);
    } else {
        m_exclude.remove(tag);
    }
    afterFilterChange();
}

void MainWindow::afterFilterChange()
{
    const QString focus = preferredFocusPath();
    syncTagButtonStates();
    saveFilterState();
    applyFilter(focus, true);
    QTimer::singleShot(0, this, &MainWindow::focusSearch);
}

void MainWindow::reorderGlobalTag(const QString &tag, int targetIndex)
{
    QStringList tags = readGlobalTags();
    const int source = int(tags.indexOf(tag));
    if (tag.isEmpty() || tag == kUntagged || source < 0)
        return;
    int target = qBound(0, targetIndex, int(tags.size()));
    if (target > source)
        --target;
    if (target == source)
        return;
    tags.move(source, target);
    if (writeGlobalTags(tags))
        rebuildTagButtons();
}

void MainWindow::openTagManager()
{
    TagManagerDialog dialog(readGlobalTags(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString tag = dialog.newTagName().trimmed();
    QStringList tags = readGlobalTags();
    if (tag.isEmpty() || tag == kUntagged || isReservedPageTag(tag) || tags.contains(tag))
        return;
    tags.prepend(tag);
    if (!writeGlobalTags(tags))
        return;
    rebuildTagButtons();
    QTimer::singleShot(0, this, [this] { m_tagScroll->horizontalScrollBar()->setValue(m_tagScroll->horizontalScrollBar()->minimum()); });
    m_undo.push(QStringLiteral("Create tag '%1'").arg(tag), [this, tag] { deleteGlobalTag(tag, false); });
}

void MainWindow::renameTagDialog(const QString &tag)
{
    RenameTagDialog dialog(tag, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString name = dialog.newTagName().trimmed();
    if (name.isEmpty() || name == tag)
        return;
    if (isReservedPageTag(name)) {
        dialogs::warning(this, QStringLiteral("Reserved Tag"), QStringLiteral("This name is reserved and cannot be used as a tag."));
    } else if (name == kUntagged) {
        dialogs::warning(this, QStringLiteral("Reserved Tag"),
                         QStringLiteral("'Untagged' is managed automatically and cannot be created manually."));
    } else if (readGlobalTags().contains(name)) {
        dialogs::warning(this, QStringLiteral("Duplicate Tag"), QStringLiteral("A tag with this name already exists."));
    } else {
        renameGlobalTag(tag, name, true);
    }
}

bool MainWindow::renameGlobalTag(const QString &oldName, const QString &newName, bool pushUndo)
{
    QStringList tags = readGlobalTags();
    const int index = int(tags.indexOf(oldName));
    if (index < 0 || newName.isEmpty() || newName == kUntagged || isReservedPageTag(newName) || tags.contains(newName))
        return false;
    tags[index] = newName;
    if (!writeGlobalTags(tags))
        return false;
    if (m_include.remove(oldName))
        m_include.insert(newName);
    if (m_exclude.remove(oldName))
        m_exclude.insert(newName);
    QStringList changed;
    for (const Document &doc : std::as_const(m_manager->documents())) {
        const QString txt = existingTxtFor(doc.origPath);
        QStringList docTags = tagsOfTxt(txt);
        if (txt.isEmpty() || !docTags.contains(oldName))
            continue;
        docTags.replaceInStrings(QRegularExpression(QLatin1Char('^') + QRegularExpression::escape(oldName) + QLatin1Char('$')), newName);
        writeTagsToTxt(txt, docTags);
        changed << doc.origPath;
    }
    rebuildTagButtons();
    saveFilterState();
    finalizeTagChanges(changed);
    if (pushUndo)
        m_undo.push(QStringLiteral("Rename tag '%1' to '%2'").arg(oldName, newName),
                    [this, oldName, newName] { renameGlobalTag(newName, oldName, false); });
    return true;
}

bool MainWindow::deleteGlobalTag(const QString &rawTag, bool pushUndo)
{
    const QString tag = rawTag.trimmed();
    QStringList tags = readGlobalTags();
    const int index = int(tags.indexOf(tag));
    if (index < 0)
        return false;
    const bool wasIncluded = m_include.contains(tag), wasExcluded = m_exclude.contains(tag);
    QList<TagBackup> entries;
    QStringList changed;
    for (const Document &doc : std::as_const(m_manager->documents())) {
        const QString txt = existingTxtFor(doc.origPath);
        const QStringList docTags = tagsOfTxt(txt);
        if (txt.isEmpty() || !docTags.contains(tag) || changed.contains(doc.origPath))
            continue;
        QStringList remaining = docTags;
        remaining.removeAll(tag);
        writeTagsToTxt(txt, remaining);
        entries.append({doc.origPath, txt, docTags});
        changed << doc.origPath;
    }
    tags.removeAt(index);
    if (!writeGlobalTags(tags))
        return false;
    m_include.remove(tag);
    m_exclude.remove(tag);
    rebuildTagButtons();
    saveFilterState();
    finalizeTagChanges(changed);
    if (pushUndo)
        m_undo.push(QStringLiteral("Delete tag '%1'").arg(tag), [this, tag, index, entries, wasIncluded, wasExcluded] {
            undoGlobalTagDelete(tag, index, entries, wasIncluded, wasExcluded);
        });
    return true;
}

void MainWindow::undoGlobalTagDelete(const QString &tag, int index, const QList<TagBackup> &entries, bool wasIncluded, bool wasExcluded)
{
    QStringList tags = readGlobalTags();
    if (!tags.contains(tag)) {
        tags.insert(qBound(0, index, int(tags.size())), tag);
        writeGlobalTags(tags);
    }
    QStringList changed;
    for (const TagBackup &entry : entries) {
        if (!QFileInfo::exists(entry.txtPath))
            continue;
        QStringList old = entry.tags;
        if (!old.contains(tag))
            old << tag;
        writeTagsToTxt(entry.txtPath, old);
        changed << entry.origPath;
    }
    if (wasIncluded)
        m_include.insert(tag);
    if (wasExcluded)
        m_exclude.insert(tag);
    rebuildTagButtons();
    saveFilterState();
    finalizeTagChanges(changed);
}

void MainWindow::refreshTagScrollButtons()
{
    QScrollBar *bar = m_tagScroll->horizontalScrollBar();
    auto apply = [](QToolButton *button, const QString &direction, bool active) {
        button->setIcon(QIcon(theme::trianglePixmap(direction, QColor(active ? theme::kText : theme::kInactiveBorder), 12, 14)));
        button->setCursor(active ? Qt::PointingHandCursor : Qt::ArrowCursor);
    };
    apply(m_tagScrollLeft, QStringLiteral("left"), bar->value() > bar->minimum());
    apply(m_tagScrollRight, QStringLiteral("right"), bar->value() < bar->maximum());
}

void MainWindow::scrollTagRow(bool right)
{
    QScrollBar *bar = m_tagScroll->horizontalScrollBar();
    const int viewLeft = bar->value(), viewRight = bar->value() + m_tagScroll->viewport()->width();
    int target = right ? bar->maximum() : bar->minimum();
    if (right) {
        for (DraggableTagFilterButton *button : std::as_const(m_tagButtons)) {
            const int edge = button->x() + button->width();
            if (edge > viewRight + 1) {
                target = edge - m_tagScroll->viewport()->width();
                break;
            }
        }
    } else {
        for (auto it = m_tagButtons.crbegin(); it != m_tagButtons.crend(); ++it) {
            if ((*it)->x() < viewLeft - 1) {
                target = (*it)->x();
                break;
            }
        }
    }
    m_tagScrollAnimation->stop();
    m_tagScrollAnimation->setStartValue(bar->value());
    m_tagScrollAnimation->setEndValue(qBound(bar->minimum(), target, bar->maximum()));
    m_tagScrollAnimation->start();
}

// ------------------------------------------------------------- Tags am Dokument --

QStringList MainWindow::tagsOfTxt(const QString &txtPath) const
{
    if (txtPath.isEmpty() || !QFileInfo::exists(txtPath))
        return {};
    return readTxtHeader(txtPath).tags;
}

QStringList MainWindow::realTags(const QStringList &tags) const
{
    QStringList real = tags;
    real.removeAll(kUntagged);
    return real;
}

QStringList MainWindow::writeTagsToTxt(const QString &txtPath, const QStringList &tags)
{
    const QStringList clean = normalizeDocumentTags(tags);
    const TxtHeader header = readTxtHeader(txtPath);
    // Der Text bleibt unangetastet; eine fehlende Kopfzeile wird ergänzt statt Text zu überschreiben.
    writeTextFile(txtPath, buildTxtDocumentContent(header.pageCount, clean, readTextFile(txtPath)));
    if (m_textPanel->txtPath() == txtPath)
        m_textPanel->reloadHeaderFromFile();
    return clean;
}

void MainWindow::updateTagsArea()
{
    QString txt;
    if (m_stack->currentWidget() == m_textPanel && !m_textPanel->txtPath().isEmpty())
        txt = m_textPanel->txtPath();
    else
        txt = txtPreviewPathFor(m_activePath);
    QStringList tags;
    if (!txt.isEmpty() && hasValidTxtTagHeader(txt)) {
        tags = tagsOfTxt(txt);
        if (tags.size() > 1)
            tags.removeAll(kUntagged);
    }
    QSignalBlocker block(m_tagArea);
    m_tagArea->setTags(tags);
}

void MainWindow::onTagAreaChanged(const QStringList &tags)
{
    QString txt;
    if (m_stack->currentWidget() == m_textPanel && !m_textPanel->txtPath().isEmpty())
        txt = m_textPanel->txtPath();
    else
        txt = existingTxtFor(m_activePath);
    if (txt.isEmpty() || !hasValidTxtTagHeader(txt)) {
        m_tagArea->showErrorMessage();
        updateTagsArea();
        return;
    }
    const QStringList previous = tagsOfTxt(txt);
    const QStringList clean = normalizeDocumentTags(tags);
    if (clean == previous)
        return;
    const QString orig = m_activePath.isEmpty() ? txt : m_activePath;
    const QString docName = QFileInfo(orig).fileName();
    QStringList added, removed;
    for (const QString &tag : realTags(clean))
        if (!previous.contains(tag))
            added << tag;
    for (const QString &tag : realTags(previous))
        if (!clean.contains(tag))
            removed << tag;
    QString description = QStringLiteral("Tag update %1").arg(docName);
    if (added.size() == 1 && removed.isEmpty())
        description = QStringLiteral("'%1' tag added to %2").arg(added.first(), docName);
    else if (removed.size() == 1 && added.isEmpty())
        description = QStringLiteral("'%1' tag removed from %2").arg(removed.first(), docName);

    writeTagsToTxt(txt, clean);
    m_undo.push(description, [this, txt, previous, orig] {
        if (QFileInfo::exists(txt))
            writeTagsToTxt(txt, previous);
        finalizeTagChanges({orig});
        m_list->selectSingle(orig, false);
    });
    finalizeTagChanges({orig});
    m_list->setFocus();
}

void MainWindow::toggleTagOnSelection(const QString &tag, bool add)
{
    const QStringList paths = m_menuSelection.isEmpty() ? m_list->selectedPaths() : m_menuSelection;
    QList<TagBackup> targets;
    QStringList changed;
    for (const QString &path : paths) {
        const QString txt = existingTxtFor(path);
        if (txt.isEmpty() || !hasValidTxtTagHeader(txt))
            continue;
        const QStringList old = tagsOfTxt(txt);
        if (old.contains(tag) == add)
            continue;
        QStringList updated = old;
        if (add)
            updated << tag;
        else
            updated.removeAll(tag);
        writeTagsToTxt(txt, updated);
        targets.append({path, txt, old});
        changed << path;
    }
    if (targets.isEmpty())
        return;
    finalizeTagChanges(changed, paths);
    const QString what = targets.size() > 1 ? QStringLiteral(" (%1 documents)").arg(targets.size())
                                            : (add ? QStringLiteral(" to ") : QStringLiteral(" from ")) + QFileInfo(targets.first().origPath).fileName();
    const QString focus = m_activePath;
    m_undo.push((add ? QStringLiteral("Add tag '%1'") : QStringLiteral("Remove tag '%1'")).arg(tag) + what,
                [this, targets, focus] { restoreTagsBatch(targets, focus); });
}

void MainWindow::removeAllTagsFromSelection()
{
    QList<TagBackup> targets;
    QStringList changed;
    const QStringList paths = m_list->selectedPaths();
    for (const QString &path : paths) {
        const QString txt = existingTxtFor(path);
        const QStringList old = tagsOfTxt(txt);
        if (txt.isEmpty() || !hasValidTxtTagHeader(txt) || realTags(old).isEmpty())
            continue;
        writeTagsToTxt(txt, {});
        targets.append({path, txt, old});
        changed << path;
    }
    if (targets.isEmpty())
        return;
    finalizeTagChanges(changed, paths);
    const QString focus = m_activePath;
    m_undo.push(targets.size() == 1 ? QStringLiteral("Remove all tags from %1").arg(QFileInfo(targets.first().origPath).fileName())
                                    : QStringLiteral("Remove all tags from %1 documents").arg(targets.size()),
                [this, targets, focus] { restoreTagsBatch(targets, focus); });
}

void MainWindow::restoreTagsBatch(const QList<TagBackup> &entries, const QString &)
{
    QStringList changed;
    for (const TagBackup &entry : entries) {
        if (!QFileInfo::exists(entry.txtPath))
            continue;
        writeTagsToTxt(entry.txtPath, entry.tags);
        changed << entry.origPath;
    }
    finalizeTagChanges(changed);
}

void MainWindow::finalizeTagChanges(const QStringList &changedPaths, const QStringList &keepSelection)
{
    if (!changedPaths.isEmpty())
        reloadPaths(changedPaths, QString(), false);
    else
        applyFilter();
    if (!keepSelection.isEmpty())
        m_list->selectPaths(keepSelection, m_list->currentPath(), false);
    updateTagsArea();
    scheduleSelectionUiUpdate();
}

} // namespace jv
