// Laden, Filtern, Auswahl, Vorschau, Menüs, Datenbankwechsel.
#include "MainWindow.h"

#include "core/Paths.h"
#include "core/PdfTools.h"
#include "core/TextFormat.h"
#include "pdf/PdfPreviewPanel.h"
#include "ui/Dialogs.h"
#include "ui/DocListModel.h"
#include "ui/DocListView.h"
#include "ui/PreviewPages.h"
#include "ui/ProcessLists.h"
#include "ui/StatusRow.h"
#include "ui/TextPreviewPanel.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QWidgetAction>

namespace jv {

namespace {

QString clean(const QString &path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }

bool isViewImage(const QString &path)
{
    static const QSet<QString> exts{QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"),
                                    QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("webp")};
    return exts.contains(QFileInfo(path).suffix().toLower());
}

// Menü, dessen "stayOpen"-Einträge beim Anklicken nicht schließen.
class StayOpenMenu : public QMenu
{
public:
    using QMenu::QMenu;

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QAction *action = actionAt(event->position().toPoint());
        if (action && action->isEnabled() && action->property("stayOpen").toBool()) {
            action->trigger();
            event->accept();
            return;
        }
        QMenu::mouseReleaseEvent(event);
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        QAction *action = activeAction();
        const bool activate = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space;
        if (activate && action && action->isEnabled() && action->property("stayOpen").toBool()) {
            action->trigger();
            event->accept();
            return;
        }
        QMenu::keyPressEvent(event);
    }
};

QIcon checkIcon(int state)
{
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    theme::paintCheckBox(&p, QRect(1, 1, 14, 14), state);
    return QIcon(pm);
}

const char *kColumnKeys[] = {"index_visible", "added_visible", "created_visible", "issued_visible", nullptr, "pages_visible", "type_visible"};
const bool kColumnDefaults[] = {false, false, false, true, true, false, true};

} // namespace

// ------------------------------------------------------------------ Pfadhelfer --

QString MainWindow::existingTxtFor(const QString &origPath) const
{
    if (origPath.isEmpty())
        return {};
    if (origPath.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive))
        return QFileInfo::exists(origPath) ? origPath : QString();
    const QString txt = findExistingTxtPath(origPath);
    return QFileInfo::exists(txt) ? txt : QString();
}

QString MainWindow::preferredPdfWithText(const QString &path) const
{
    if (path.isEmpty() || isPdfPath(path) || !QFileInfo::exists(path))
        return {};
    const QFileInfo info(path);
    const QString pdf = info.absolutePath() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".pdf");
    return (QFileInfo::exists(pdf) && QFileInfo::exists(findExistingTxtPath(pdf))) ? pdf : QString();
}

QString MainWindow::txtPreviewPathFor(const QString &origPath) const
{
    const QString txt = existingTxtFor(origPath);
    if (txt.isEmpty() || txt == origPath)
        return txt;
    // Gibt es daneben ein PDF mit eigenem Text, ist das PDF der Textträger.
    return preferredPdfWithText(origPath).isEmpty() ? txt : QString();
}

bool MainWindow::isPrintable(const QString &path) const
{
    return QFileInfo(path).isFile() && (isPdfPath(path) || isViewImage(path) || pdftools::isPdfConvertible(path));
}

bool MainWindow::isScanCompatible(const QString &path) const
{
    return QFileInfo(path).isFile() && (isPdfPath(path) || isScanImage(path));
}

bool MainWindow::canScanSelection(const QStringList &paths) const
{
    if (paths.isEmpty())
        return false;
    for (const QString &path : paths)
        if (!isScanCompatible(path))
            return false;
    return true;
}

QStringList MainWindow::selectedPaths() const
{
    QStringList paths = m_list->selectedPaths();
    if (paths.isEmpty() && !m_activePath.isEmpty() && QFileInfo::exists(m_activePath))
        paths << m_activePath;
    return paths;
}

QString MainWindow::singleSelectedPath() const
{
    const QStringList paths = selectedPaths();
    return (paths.size() == 1 && QFileInfo::exists(paths.first())) ? paths.first() : QString();
}

QString MainWindow::preferredFocusPath() const
{
    const QString top = m_list->topSelectedPath();
    if (!top.isEmpty())
        return top;
    return m_rememberedPath.isEmpty() ? m_activePath : m_rememberedPath;
}

void MainWindow::releaseFile(const QString &path)
{
    if (m_pdfPanel->path() == path)
        m_pdfPanel->clear();
    if (m_textPanel->origPath() == path || m_textPanel->txtPath() == path)
        m_textPanel->clear();
}

// -------------------------------------------------------------- Laden und Filter --

void MainWindow::reloadAll(const QString &focusPath)
{
    m_manager = std::make_unique<DocumentManager>(m_docDir);
    m_manager->loadTags();
    m_manager->scanDocuments();
    rebuildTagButtons();
    m_model->setDocuments(m_manager->documents());
    applyFilter(focusPath, !focusPath.isEmpty());
}

void MainWindow::reloadPaths(const QStringList &paths, const QString &focusPath, bool previewFocus)
{
    if (paths.size() > 10) {
        reloadAll(focusPath);
        return;
    }
    const bool hadUntagged = m_manager->hasUntaggedDocuments();
    QList<Document> changed;
    QStringList removed;
    QList<Document> &docs = m_manager->documents();
    for (const QString &raw : paths) {
        const QString path = clean(raw);
        const std::optional<Document> entry = m_manager->buildDocumentEntryForPath(path);
        int index = -1;
        for (int i = 0; i < docs.size(); ++i) {
            if (docs[i].origPath == path) {
                index = i;
                break;
            }
        }
        if (entry) {
            if (index >= 0)
                docs[index] = *entry;
            else
                docs.append(*entry);
            changed << *entry;
        } else {
            if (index >= 0)
                docs.removeAt(index);
            removed << path;
        }
    }
    m_model->updateDocuments(changed, removed);
    if (hadUntagged != m_manager->hasUntaggedDocuments())
        rebuildTagButtons();
    applyFilter(focusPath, previewFocus);
    if (!focusPath.isEmpty() && previewFocus && QFileInfo::exists(focusPath))
        showPreview(focusPath, true);
}

void MainWindow::applyFilter(const QString &focusPath, bool center)
{
    QStringList terms;
    for (const QString &term : m_search->searchTerms())
        terms << term.toLower();
    QSet<QString> visible;
    for (const Document *doc : m_manager->filterDocuments(m_include, terms, m_exclude))
        visible.insert(doc->origPath);
    QString highlight = m_search->currentTerm();
    if (highlight.isEmpty() && !m_search->pinnedTerms().isEmpty())
        highlight = m_search->pinnedTerms().last();
    m_model->setVisiblePaths(visible, highlight);
    m_search->setPinAllowed(!visible.isEmpty());
    updateSearchControls();

    if (!focusPath.isEmpty()) {
        if (m_list->selectSingle(clean(focusPath), center))
            m_rememberedPath = clean(focusPath);
    } else if (m_list->selectedPaths().isEmpty() && !m_rememberedPath.isEmpty()) {
        m_list->selectPaths({m_rememberedPath}, m_rememberedPath, true, false);
    }
    scheduleSelectionUiUpdate();
}

void MainWindow::scheduleSelectionUiUpdate() { m_selectionUiTimer->start(); }

void MainWindow::updateSelectionUi()
{
    // Markierung: Farbe der ersten Werkzeugliste, die das Dokument enthält.
    QHash<QString, QColor> markers;
    const QPair<BaseProcessList *, const char *> lists[] = {{m_printerList, "#3498db"},
                                                            {m_collectorList, "#27ae60"},
                                                            {m_converterList, "#c2185b"},
                                                            {m_mergerList, "#e67e22"},
                                                            {m_splitterList, "#8e44ad"}};
    for (const auto &[list, color] : lists) {
        for (const QString &path : list->paths())
            if (!markers.contains(path))
                markers.insert(path, QColor(QLatin1String(color)));
    }
    m_model->setMarkers(markers);
    updateActionButtons();
    m_status->setCounts(int(m_list->selectedPaths().size()), m_model->rowCount(), m_model->totalCount());
}

void MainWindow::updateActionButtons()
{
    const QStringList paths = selectedPaths();
    const bool any = !paths.isEmpty();
    const QString single = paths.size() == 1 ? paths.first() : QString();
    const QString singleTxt = existingTxtFor(single);
    bool allHaveText = any, canPrint = any, canConvert = any;
    for (const QString &path : paths) {
        allHaveText = allHaveText && !existingTxtFor(path).isEmpty();
        canPrint = canPrint && isPrintable(path);
        canConvert = canConvert && pdftools::isPdfConvertible(path);
    }
    const bool canScan = canScanSelection(paths);
    const bool textShowing = !singleTxt.isEmpty()
                             && (m_rightPaneVisible ? (m_stack->currentWidget() == m_textPanel && m_textPanel->txtPath() == singleTxt)
                                                    : m_viewMode == ViewMode::Text);
    // Das Symbol folgt der Schriftfarbe des Knopfes (auch zurückgenommen und auf Grün).
    auto set = [](QPushButton *button, theme::Glyph glyph, bool enabled, const QString &tip,
                  theme::ButtonRole role = theme::ButtonRole::Neutral) {
        const theme::ButtonRole shown = enabled ? role : theme::ButtonRole::Inactive;
        button->setEnabled(enabled);
        button->setToolTip(tip);
        theme::setButtonRole(button, shown);
        theme::setButtonGlyph(button, glyph, shown);
    };
    using theme::withShortcut;
    set(m_btnText, textShowing ? theme::Glyph::Preview : theme::Glyph::Text, !singleTxt.isEmpty(),
        withShortcut(QStringLiteral("F3"), textShowing ? QStringLiteral("Return to the document preview.")
                                           : !singleTxt.isEmpty() ? QStringLiteral("View extracted text.")
                                                                  : QStringLiteral("No text file is available for the selected document.")));
    m_btnText->setText(textShowing ? QStringLiteral("Preview") : QStringLiteral("Text"));
    set(m_btnPrint, theme::Glyph::Print, canPrint,
        withShortcut(QStringLiteral("CTRL+P"), canPrint ? QStringLiteral("Print selected document(s)")
                                               : any ? QStringLiteral("This file type cannot be printed directly.")
                                                     : QStringLiteral("No document selected.")));
    set(m_btnRename, theme::Glyph::Rename, !single.isEmpty(),
        withShortcut(QStringLiteral("F2"), !single.isEmpty() ? QStringLiteral("Rename selected document")
                                                              : QStringLiteral("Select exactly one document.")));
    set(m_btnDelete, theme::Glyph::Delete, any,
        withShortcut(QStringLiteral("DEL"), any ? QStringLiteral("Move selected document(s) to system trash bin.")
                                                : QStringLiteral("No document selected.")));
    m_btnScan->setText(allHaveText ? QStringLiteral("Re-Scan") : QStringLiteral("Scan"));
    set(m_btnScan, theme::Glyph::Scan, canScan,
        withShortcut(QStringLiteral("F6"),
                     canScan ? (allHaveText ? QStringLiteral("Scan the selected document(s) again and refresh their text file(s).")
                                            : QStringLiteral("Text file is missing. Scan this document now and create it automatically."))
                     : any ? QStringLiteral("This selection cannot be scanned directly. Use PDF Convert first if needed.")
                           : QStringLiteral("No document selected.")));
    set(m_btnConvert, theme::Glyph::PdfConvert, canConvert, QStringLiteral("Convert to PDF, scan and import into database"), theme::ButtonRole::Green);
}

// --------------------------------------------------- gespeicherter Listenzustand --

void MainWindow::saveFilterState()
{
    QJsonObject state;
    if (m_btnRestoreState->isChecked()) {
        QStringList include(m_include.begin(), m_include.end()), exclude(m_exclude.begin(), m_exclude.end());
        include.sort();
        exclude.sort();
        state.insert(QStringLiteral("pinned_terms"), QJsonArray::fromStringList(m_search->pinnedTerms()));
        state.insert(QStringLiteral("current_term"), m_search->currentTerm());
        state.insert(QStringLiteral("include_tags"), QJsonArray::fromStringList(include));
        state.insert(QStringLiteral("exclude_tags"), QJsonArray::fromStringList(exclude));
    }
    m_config.insert(QStringLiteral("doc_filter_state"), state);
    saveCfg();
}

void MainWindow::applySavedFilterState()
{
    if (!m_btnRestoreState->isChecked())
        return;
    const QJsonObject state = m_config.value(QStringLiteral("doc_filter_state")).toObject();
    auto strings = [&](const char *key) {
        QStringList list;
        for (const QJsonValue &v : state.value(QLatin1String(key)).toArray())
            if (!v.toString().trimmed().isEmpty())
                list << v.toString();
        return list;
    };
    QSignalBlocker block(m_search);
    m_search->setSearchState(strings("pinned_terms"), state.value(QStringLiteral("current_term")).toString());
    const QStringList include = strings("include_tags"), exclude = strings("exclude_tags");
    m_include = QSet<QString>(include.begin(), include.end());
    m_exclude = QSet<QString>(exclude.begin(), exclude.end());
}

void MainWindow::saveSortState()
{
    if (m_btnRestoreState->isChecked()) {
        QJsonObject sort;
        sort.insert(QStringLiteral("column"), m_model->sortColumn());
        sort.insert(QStringLiteral("order"), m_model->sortOrder() == Qt::AscendingOrder ? QStringLiteral("asc") : QStringLiteral("desc"));
        m_config.insert(QStringLiteral("doc_sort"), sort);
    } else {
        m_config.remove(QStringLiteral("doc_sort"));
    }
    saveCfg();
}

void MainWindow::applySavedSortState()
{
    int column = DocListModel::IssuedColumn;
    Qt::SortOrder order = Qt::DescendingOrder;
    const QJsonValue saved = m_config.value(QStringLiteral("doc_sort"));
    if (m_btnRestoreState->isChecked() && saved.isObject()) {
        column = saved.toObject().value(QStringLiteral("column")).toInt(DocListModel::IssuedColumn);
        if (column <= DocListModel::IndexColumn || column >= DocListModel::ColumnCount)
            column = DocListModel::IssuedColumn;
        order = saved.toObject().value(QStringLiteral("order")).toString().toLower() == QLatin1String("asc") ? Qt::AscendingOrder
                                                                                                             : Qt::DescendingOrder;
    }
    m_list->setSortIndicator(column, order);
}

void MainWindow::applySavedColumns()
{
    QJsonObject saved = m_config.value(QStringLiteral("doc_column_visibility")).toObject();
    if (saved.isEmpty())
        saved = m_config.value(QStringLiteral("doc_column_widths")).toObject();   // Altbestand
    for (int column = 0; column < DocListModel::ColumnCount; ++column) {
        if (!kColumnKeys[column])
            continue;
        const QJsonValue value = saved.value(QLatin1String(kColumnKeys[column]));
        m_list->setColumnShown(column, value.isBool() ? value.toBool() : kColumnDefaults[column]);
    }
}

void MainWindow::saveColumns()
{
    QJsonObject state;
    for (int column = 0; column < DocListModel::ColumnCount; ++column)
        if (kColumnKeys[column])
            state.insert(QLatin1String(kColumnKeys[column]), m_list->isColumnShown(column));
    m_config.insert(QStringLiteral("doc_column_visibility"), state);
    m_config.remove(QStringLiteral("doc_column_widths"));
    saveCfg();
}

// ------------------------------------------------------------------------ Suche --

void MainWindow::onSearchChanged()
{
    saveFilterState();
    applyFilter();
}

void MainWindow::clearSearch()
{
    const QString focus = preferredFocusPath();
    {
        QSignalBlocker block(m_search);
        m_search->clear();
    }
    saveFilterState();
    applyFilter(focus, true);
    m_list->setFocus();
}

void MainWindow::clearTagFilters()
{
    m_include.clear();
    m_exclude.clear();
    syncTagButtonStates();
    saveFilterState();
    applyFilter(preferredFocusPath(), false);
}

void MainWindow::updateSearchControls()
{
    if (!m_search || !m_searchClear)
        return;
    const bool tagsActive = !m_include.isEmpty() || !m_exclude.isEmpty();
    int x = 7;
    m_searchClear->move(x, (m_search->height() - m_searchClear->height()) / 2);
    x += m_searchClear->width() + 4;
    m_searchTags->setVisible(tagsActive);
    if (tagsActive) {
        m_searchTags->move(x, (m_search->height() - m_searchTags->height()) / 2);
        x += m_searchTags->width() + 4;
    }
    m_search->setClearButtonPadding(x + 2);
}

void MainWindow::focusSearch()
{
    m_search->setFocus(Qt::ShortcutFocusReason);
    m_search->deselect();
    m_search->end(false);
}

// --------------------------------------------------------------------- Vorschau --

void MainWindow::showMessagePage(const QString &text)
{
    m_messagePage->setMessage(text);
    m_stack->setCurrentWidget(m_messagePage);
}

void MainWindow::showTextFor(const QString &txtPath, const QString &origPath)
{
    m_textPanel->showDocument(txtPath, origPath, origPath == txtPath ? QString() : preferredPdfWithText(origPath));
    if (m_textPanel->txtPath() == txtPath)
        m_stack->setCurrentWidget(m_textPanel);
}

void MainWindow::showPreview(const QString &origPath, bool force)
{
    if (m_inRotationDecision)
        return;
    if (m_pdfPanel->hasPendingRotations() && m_pdfPanel->path() != origPath)
        onRotationDecisionNeeded();
    if (m_textPanel->isUnsaved() && !m_textPanel->confirmLeave()) {
        // Auswahl zurück auf das Dokument, das noch in Bearbeitung ist.
        if (!m_textPanel->origPath().isEmpty())
            m_list->selectPaths({m_textPanel->origPath()}, m_textPanel->origPath(), false);
        return;
    }
    const QString path = origPath.isEmpty() ? QString() : clean(origPath);
    const bool sameDocument = path == m_activePath;
    m_activePath = path;
    m_tagArea->setActiveOrigPath(path);
    if (!m_rightPaneVisible) {
        m_previewDirty = true;
        updateTagsArea();
        updateActionButtons();
        return;
    }

    QWidget *before = m_stack->currentWidget();
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        showMessagePage(QStringLiteral("Preview not available"));
    } else {
        const QString txt = txtPreviewPathFor(path);
        if (m_viewMode == ViewMode::Text && !txt.isEmpty()) {
            showTextFor(txt, path);
        } else if (path.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive)) {
            showTextFor(path, path);
        } else if (isPdfPath(path)) {
            if (force || !sameDocument || m_pdfPanel->path() != path || before != m_pdfPanel) {
                if (!m_pdfPanel->showPdf(path))
                    m_pdfPanel->setMissingMessage(QStringLiteral("The PDF preview could not be loaded."));
            }
            m_stack->setCurrentWidget(m_pdfPanel);
        } else if (isViewImage(path)) {
            m_imagePage->showImage(path);
            m_stack->setCurrentWidget(m_imagePage);
        } else if (pdftools::isDirectTextFile(path) && QFileInfo(path).suffix().toLower() != QLatin1String("rtf")) {
            m_plainPage->setPlainText(readTextFile(path));
            m_stack->setCurrentWidget(m_plainPage);
        } else {
            showMessagePage(QStringLiteral("Preview not avaliable for this document type. Use PDF Convert."));
        }
    }
    // Nicht mehr gezeigte Dateien freigeben (wichtig für Umbenennen/Löschen unter Windows).
    if (m_stack->currentWidget() != m_pdfPanel && m_pdfPanel->view() && !m_pdfPanel->path().isEmpty())
        m_pdfPanel->clear();
    if (m_stack->currentWidget() != m_textPanel && !m_textPanel->txtPath().isEmpty())
        m_textPanel->clear();
    updateTagsArea();
    updateActionButtons();
}

void MainWindow::toggleTextView()
{
    QString path = singleSelectedPath();
    if (path.isEmpty())
        path = m_activePath;
    if (path.isEmpty())
        return;
    const QString txt = existingTxtFor(path);
    const bool textShowing = m_rightPaneVisible ? (m_stack->currentWidget() == m_textPanel && !txt.isEmpty() && m_textPanel->txtPath() == txt)
                                                : m_viewMode == ViewMode::Text;
    if (textShowing) {
        m_viewMode = ViewMode::Preview;
    } else {
        if (txt.isEmpty()) {
            if (isScanCompatible(path)
                && dialogs::question(this, QStringLiteral("Create File?"),
                                     QStringLiteral("Text file not found. Create it by scanning the original document?<br><b>%1</b>")
                                         .arg(QFileInfo(primaryTxtPath(path)).fileName().toHtmlEscaped()),
                                     true))
                queueRescans({{path, {}}});
            return;
        }
        m_viewMode = ViewMode::Text;
    }
    if (!m_rightPaneVisible) {
        m_activePath = clean(path);
        m_previewDirty = true;
        setRightPaneVisible(true);
    } else {
        showPreview(path, true);
    }
    m_list->setFocus();
}

void MainWindow::openSelectedExternally()
{
    QStringList paths;
    for (const QString &path : selectedPaths())
        if (QFileInfo::exists(path) && !paths.contains(path))
            paths << path;
    if (paths.isEmpty())
        return;
    if (paths.size() > 1
        && !dialogs::confirmYesCancel(this, QStringLiteral("Open Documents"),
                                      QStringLiteral("Do you want to open these %1 documents at the same time?").arg(paths.size())))
        return;
    for (const QString &path : std::as_const(paths))
        openPathChecked(path);
}

void MainWindow::onRotationDecisionNeeded()
{
    if (m_inRotationDecision || !m_pdfPanel->hasPendingRotations())
        return;
    m_inRotationDecision = true;
    const bool keep = dialogs::question(this, QStringLiteral("Confirm Rotation"),
                                        QStringLiteral("Keep the rotated PDF page(s)?<br>Selecting <b>Yes</b> overwrites the file and "
                                                       "re-scans only the rotated page(s)."),
                                        true);
    if (keep)
        commitRotation();
    else
        m_pdfPanel->discardRotations();
    m_inRotationDecision = false;
}

void MainWindow::onSplitSelectionChanged(const QList<int> &pages, const QList<int> &previous, bool)
{
    const QString path = m_pdfPanel->path();
    if (path.isEmpty())
        return;
    const bool inSplitter = m_splitterList->containsPath(path);
    if (pages.isEmpty() && !inSplitter)
        return;
    if (!inSplitter) {
        QSignalBlocker block(m_splitPages);
        m_splitPages->clear();
        m_splitterList->addFileItems({path});
    }
    // Von Hand eingetragene Teile (Bereiche, weitere Seiten) bleiben hinter den angehakten Seiten stehen.
    QStringList manual;
    for (const QString &raw : m_splitPages->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString token = raw.trimmed();
        bool isNumber = false;
        const int number = token.toInt(&isNumber);
        if (token.isEmpty() || (isNumber && (previous.contains(number) || pages.contains(number))))
            continue;
        manual << token;
    }
    QStringList tokens;
    for (int page : pages)
        tokens << QString::number(page);
    tokens += manual;
    {
        QSignalBlocker block(m_splitPages);
        m_splitPages->setText(tokens.join(QLatin1Char(',')));
    }
    m_tabs->setCurrentIndex(tabIndexById(QStringLiteral("splitter")));
    m_splitPages->setFocus();
    scheduleSelectionUiUpdate();
}

// ------------------------------------------------------------------------ Menüs --

void MainWindow::showHeaderMenu(const QPoint &globalPos)
{
    auto *menu = new StayOpenMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    theme::styleMenu(menu);
    const char *labels[] = {"Index", "Added", "Created", "Issued", nullptr, "Pages", "Type"};
    for (int column = 0; column < DocListModel::ColumnCount; ++column) {
        if (!labels[column])
            continue;
        QAction *action = menu->addAction(checkIcon(m_list->isColumnShown(column) ? 1 : 0), QString::fromLatin1(labels[column]));
        action->setProperty("stayOpen", true);
        connect(action, &QAction::triggered, this, [this, action, column] {
            const bool show = !m_list->isColumnShown(column);
            m_list->setColumnShown(column, show);
            action->setIcon(checkIcon(show ? 1 : 0));
            saveColumns();
        });
    }
    menu->popup(globalPos);
}

void MainWindow::rebuildTagsSubmenu()
{
    if (!m_tagsSubmenu)
        return;
    m_tagsSubmenu->clear();
    bool allHaveText = !m_menuSelection.isEmpty();
    for (const QString &path : std::as_const(m_menuSelection))
        allHaveText = allHaveText && !existingTxtFor(path).isEmpty();
    m_tagsSubmenu->setEnabled(allHaveText);
    for (const QString &tag : m_manager->tags()) {
        int tagged = 0, eligible = 0;
        for (const QString &path : std::as_const(m_menuSelection)) {
            const QString txt = existingTxtFor(path);
            if (txt.isEmpty())
                continue;
            ++eligible;
            if (tagsOfTxt(txt).contains(tag))
                ++tagged;
        }
        const int state = (eligible == 0 || tagged == 0) ? 0 : (tagged == eligible ? 1 : 2);
        QAction *action = m_tagsSubmenu->addAction(checkIcon(state), tag);
        action->setProperty("stayOpen", true);
        connect(action, &QAction::triggered, this, [this, tag, state] {
            toggleTagOnSelection(tag, state == 0);
            // Das Menü bleibt offen; die Einträge zeigen danach den neuen Stand.
            QTimer::singleShot(0, this, &MainWindow::rebuildTagsSubmenu);
        });
    }
}

void MainWindow::showRowMenu(const QPoint &globalPos)
{
    const QStringList paths = m_list->selectedPaths();
    if (paths.isEmpty())
        return;
    m_menuSelection = paths;
    auto *menu = new StayOpenMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    theme::styleMenu(menu);
    m_rowMenu = menu;

    const bool single = paths.size() == 1;
    bool canPrint = true, canConvert = true, allHaveText = true, canMerge = true;
    for (const QString &path : paths) {
        canPrint = canPrint && isPrintable(path);
        canConvert = canConvert && pdftools::isPdfConvertible(path);
        allHaveText = allHaveText && !existingTxtFor(path).isEmpty();
        canMerge = canMerge && (isPdfPath(path) || pdftools::isPdfConvertible(path));
    }
    auto tabHint = [this](const char *id) {
        const int index = tabIndexById(QLatin1String(id));
        return index < 0 ? QString() : QStringLiteral("Ctrl+%1").arg(index + 1);
    };
    auto add = [&](const QString &text, const QString &hint, const QIcon &icon, bool enabled, std::function<void()> fn) {
        QAction *action = menu->addAction(icon, hint.isEmpty() ? text : text + QLatin1Char('\t') + hint);
        action->setEnabled(enabled);
        connect(action, &QAction::triggered, this, [fn] { fn(); });
        return action;
    };
    const QColor iconColor(theme::kText);
    add(QStringLiteral("Print"), QStringLiteral("Ctrl+P"), theme::colorBarIcon(QColor(0x34, 0x98, 0xdb)), canPrint, [this] { printSelection(); });
    add(QStringLiteral("Quick Print"), QStringLiteral("Ctrl+Shift+P"), QIcon(), canPrint, [this] { quickPrint(); });
    add(QStringLiteral("Rename"), QStringLiteral("F2"), theme::pencilIcon(), single, [this, paths] { renameDocument(paths.first()); });
    add(QStringLiteral("Delete"), QStringLiteral("Del"), theme::trashIcon(iconColor), true, [this] { deleteSelection(); });
    menu->addSeparator();

    auto *tags = new StayOpenMenu(QStringLiteral("Tags"), menu);
    theme::styleMenu(tags);
    m_tagsSubmenu = tags;
    menu->addMenu(tags);
    rebuildTagsSubmenu();
    add(QStringLiteral("PDF Convert"), tabHint("converter"), theme::colorBarIcon(QColor(0xc2, 0x18, 0x5b)), canConvert, [this, paths] {
        if (paths.size() == 1)
            convertSelectionToPdf();
        else
            sendSelectionToTab(QStringLiteral("converter"));
    });
    add(allHaveText ? QStringLiteral("Re-Scan") : QStringLiteral("Scan"), QStringLiteral("F6"), QIcon(), canScanSelection(paths),
        [this] { scanSelection(); });
    add(QStringLiteral("Show text file"), QStringLiteral("F3"), QIcon(), single && allHaveText, [this] {
        m_viewMode = ViewMode::Preview;   // erzwingt die Textansicht unabhängig vom letzten Stand
        if (m_stack->currentWidget() == m_textPanel)
            m_stack->setCurrentWidget(m_startImage);
        toggleTextView();
    });
    menu->addSeparator();
    add(QStringLiteral("Collect"), tabHint("collector"), theme::colorBarIcon(QColor(0x27, 0xae, 0x60)), true,
        [this] { sendSelectionToTab(QStringLiteral("collector")); });
    add(QStringLiteral("Quick Export"), QStringLiteral("Ctrl+Shift+E"), QIcon(), true, [this] { quickExport(); });
    add(QStringLiteral("Split document"), tabHint("splitter"), theme::colorBarIcon(QColor(0x8e, 0x44, 0xad)), single && isPdfPath(paths.first()),
        [this] { sendSelectionToTab(QStringLiteral("splitter")); });
    add(single ? QStringLiteral("Merge document") : QStringLiteral("Merge documents"), tabHint("merger"),
        theme::colorBarIcon(QColor(0xe6, 0x7e, 0x22)), canMerge, [this] { sendSelectionToTab(QStringLiteral("merger")); });
    menu->addSeparator();
    bool anyRealTags = false;
    for (const QString &path : paths)
        anyRealTags = anyRealTags || !realTags(tagsOfTxt(existingTxtFor(path))).isEmpty();
    add(QStringLiteral("Remove all tags"), QStringLiteral("Ctrl+Shift+R"), QIcon(), allHaveText && anyRealTags,
        [this] { removeAllTagsFromSelection(); });

    connect(menu, &QMenu::aboutToHide, this, [this] { QTimer::singleShot(0, this, [this] { if (!m_rowMenu || !m_rowMenu->isVisible()) m_menuSelection.clear(); }); });
    menu->popup(globalPos);
}

// --------------------------------------------------------------- Datenbankwechsel --

void MainWindow::rememberDocDir(const QString &dir)
{
    const QString programDir = m_config.value(QStringLiteral("program_dir")).toString();
    QStringList history{dir};
    if (m_docDir != dir && m_docDir != programDir)
        history << m_docDir;
    for (const QJsonValue &v : m_config.value(QStringLiteral("known_doc_dirs")).toArray()) {
        const QString known = v.toString();
        if (!known.isEmpty() && !history.contains(known) && known != programDir)
            history << known;
    }
    m_config.insert(QStringLiteral("known_doc_dirs"), QJsonArray::fromStringList(history));
    m_config.insert(QStringLiteral("doc_dir"), dir);
    saveCfg();
}

void MainWindow::chooseDocDir()
{
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Document Directory"), m_docDir);
    if (!dir.isEmpty())
        switchDocDir(dir);
}

bool MainWindow::switchDocDir(const QString &newDir)
{
    const QString dir = newDir.isEmpty() ? QString() : clean(newDir);
    if (dir.isEmpty() || dir == m_docDir)
        return false;
    if (importRunning()) {
        dialogs::warning(this, QStringLiteral("Import in Progress"),
                         QStringLiteral("Please wait until the current import is finished before changing the document directory."));
        return false;
    }
    if (scanRunning()) {
        dialogs::warning(this, QStringLiteral("Scan in Progress"),
                         QStringLiteral("Please wait until the current scan is finished before changing the document directory."));
        return false;
    }
    if (m_pdfPanel->hasPendingRotations())
        onRotationDecisionNeeded();
    if (m_textPanel->isUnsaved())
        m_textPanel->save();
    rememberDocDir(dir);
    m_printerList->clear();
    m_collectorList->clear();
    m_converterList->clear();
    m_mergerList->clear();
    clearSplitterUi();

    m_docDir = dir;
    setWindowTitle(QStringLiteral("JusticeViewer - %1").arg(QDir(dir).dirName().isEmpty() ? QStringLiteral("Database") : QDir(dir).dirName()));
    m_activePath.clear();
    m_rememberedPath.clear();
    m_pdfPanel->clear();
    m_textPanel->clear();
    m_list->clearSelectionQuietly();
    reloadAll();
    if (!m_manager->documents().isEmpty()) {
        const QString first = m_manager->documents().first().origPath;
        m_list->selectSingle(first);
        showPreview(first, true);
    } else {
        m_tagArea->setActiveOrigPath(QString());
        updateTagsArea();
        showStartImage();
    }
    updateActionButtons();
    return true;
}

void MainWindow::rebuildDbMenu()
{
    m_dbMenu->clear();
    const QString programDir = m_config.value(QStringLiteral("program_dir")).toString();
    QStringList dirs;
    for (const QJsonValue &v : m_config.value(QStringLiteral("known_doc_dirs")).toArray()) {
        const QString dir = v.toString();
        if (!dir.isEmpty() && dir != m_docDir && dir != programDir && !dirs.contains(dir))
            dirs << dir;
    }
    if (dirs.isEmpty()) {
        QAction *none = m_dbMenu->addAction(QStringLiteral("No other databases"));
        none->setEnabled(false);
        return;
    }
    for (const QString &dir : std::as_const(dirs)) {
        const QString name = QDir(dir).dirName().isEmpty() ? dir : QDir(dir).dirName();
        auto *row = new QWidget(m_dbMenu);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(8, 3, 8, 3);
        layout->setSpacing(8);
        auto *open = new QPushButton(name, row);
        open->setFlat(true);
        open->setCursor(Qt::PointingHandCursor);
        open->setToolTip(QDir::toNativeSeparators(dir));
        open->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        open->setStyleSheet(QStringLiteral("QPushButton { text-align: left; background: transparent; color: %1; border: none; padding: 4px 8px;"
                                           " border-radius: 4px; } QPushButton:hover { background: %2; color: %3; }")
                                .arg(theme::kText, theme::kSelection, theme::kSelectionText));
        QPushButton *remove = theme::makeRemoveButton(row, QStringLiteral("Remove %1 from database list").arg(name));
        layout->addWidget(open, 1);
        layout->addWidget(remove);
        auto *action = new QWidgetAction(m_dbMenu);
        action->setDefaultWidget(row);
        m_dbMenu->addAction(action);
        auto forget = [this, dir] {
            QStringList remaining;
            for (const QJsonValue &v : m_config.value(QStringLiteral("known_doc_dirs")).toArray())
                if (v.toString() != dir)
                    remaining << v.toString();
            m_config.insert(QStringLiteral("known_doc_dirs"), QJsonArray::fromStringList(remaining));
            saveCfg();
        };
        connect(remove, &QPushButton::clicked, this, [this, forget] {
            forget();
            QTimer::singleShot(0, this, [this] {
                const QPoint pos = m_dbMenu->pos();
                rebuildDbMenu();
                m_dbMenu->popup(pos);
            });
        });
        connect(open, &QPushButton::clicked, this, [this, forget, dir] {
            m_dbMenu->close();
            if (!QFileInfo(dir).isDir()) {
                forget();
                dialogs::warning(this, QStringLiteral("Database Not Found"),
                                 QStringLiteral("The selected database folder no longer exists:\n%1\n\nThe entry was removed from the list.").arg(dir));
                return;
            }
            switchDocDir(dir);
        });
    }
}

} // namespace jv
