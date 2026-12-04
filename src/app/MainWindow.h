// Hauptfenster: links Liste und Werkzeug-Tabs, rechts Tags und Vorschau.
// Die Umsetzung ist auf mehrere Dateien verteilt:
//   MainWindow.cpp          Aufbau, Konfiguration, Tastenkürzel, Fenster/Vorschau-Umschaltung
//   MainWindow_list.cpp     Laden, Filtern, Auswahl, Vorschau, Menüs, Datenbankwechsel
//   MainWindow_tags.cpp     Tag-Knöpfe und alle Tag-Aktionen
//   MainWindow_actions.cpp  Import, Scan, Löschen, Umbenennen, Umwandeln, Export, Zusammenfügen, Teilen, Drucken
#pragma once

#include "UndoStack.h"
#include "core/DocumentManager.h"
#include "core/Ocr.h"
#include "ui/Toast.h"

#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QMap>
#include <QPointer>
#include <QSet>
#include <QTemporaryDir>
#include <functional>
#include <memory>
#include <optional>

class QAbstractButton;
class QLabel;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QPropertyAnimation;
class QPushButton;
class QScrollArea;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QThread;
class QTimer;
class QToolButton;

namespace jv {

class AboutPage;
class BaseProcessList;
class CollectorList;
class DocListModel;
class DocListView;
class DraggableTagFilterButton;
class ImagePreviewPage;
class ImportDropZone;
class MessagePage;
class MixedWeightButton;
class PdfConverterList;
class PdfMergerList;
class PdfPreviewPanel;
class PdfSplitterList;
class PinnedSearchLineEdit;
class PrinterQueueList;
class PrintManager;
class SyncManager;
class ScaledImageLabel;
class StatusRow;
class TagButtonsContainer;
class TagDropArea;
class TextPreviewPanel;
class TriangleEyeButton;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum class ViewMode { Preview, Text };
    enum class Destination { Export, Database };
    struct TagBackup {
        QString origPath, txtPath;
        QStringList tags;
    };
    struct OverwriteBackup {
        QString targetPath, backupDir;
        QList<QPair<QString, QString>> files;   // (Sicherung, Original)
    };
    struct RescanJob {
        QString path;
        QList<int> pages;                        // leer = ganzes Dokument
    };
    struct RescanUndoInfo {
        QString origPath, txtPath, backupDir, backupPath;
        bool hadTxt = false;
    };
    struct GeneratedTarget {
        bool ok = false;
        QString targetPath, outputPath;
        std::shared_ptr<QTemporaryDir> tempDir;
        int rememberedAction = -1;               // dialogs::OverwriteAnswer::Action, wenn "all" gewählt
        bool cancelled = false, skipped = false;
    };
    struct PendingNotice {
        QString title, openLabel;
        QStringList paths;
        bool usePendingImportPaths = false;
    };

    // ---- Aufbau (MainWindow.cpp)
    void buildUi();
    QLayout *buildTopRow();
    QLayout *buildSearchRow();
    QLayout *buildActionRow();
    QWidget *buildTabs();
    QWidget *buildRightPane();
    QWidget *buildProcessTab(BaseProcessList *list, const QString &placeholder, const QString &clearTip,
                             const QList<QPushButton *> &actionButtons, std::function<void()> onClear);
    QPushButton *makeTabButton(const QString &text, const QString &suffix, const QString &color,
                               const QString &hover, const QString &pressed);
    QPushButton *makePanelButton(const QString &text, const QString &tooltip, const QIcon &icon = {});
    void setupShortcuts();
    void setupTabOrder();
    void toggleColorScheme();   // hell/dunkel; speichert die Wahl und startet das Programm neu
    void applyCollapsedGeometry();
    void applySavedTabOrder();
    void saveTabOrder();
    void updateTabMetadata();
    int tabIndexById(const QString &id) const;
    QString tabIdAt(int index) const;
    void sendSelectionToTab(const QString &tabId);
    void updateExportButtonLabels();

    void loadAppConfig();
    void saveCfg();
    QString exportDir() const;
    void openDocDir();
    void openExportFolder();
    void selectExportDir();
    void openPathChecked(const QString &path);

    void toggleRightPane();
    void setRightPaneVisible(bool visible);
    void showAbout();
    void showStartImage();

    // ---- Liste, Filter, Vorschau (MainWindow_list.cpp)
    void reloadAll(const QString &focusPath = QString());
    void reloadPaths(const QStringList &paths, const QString &focusPath = QString(), bool previewFocus = true);
    void applyFilter(const QString &focusPath = QString(), bool center = false);
    void scheduleSelectionUiUpdate();
    void updateSelectionUi();
    void updateActionButtons();
    void saveFilterState();
    void applySavedFilterState();
    void saveSortState();
    void applySavedSortState();
    void applySavedColumns();
    void saveColumns();
    void onSearchChanged();
    void clearSearch();
    void clearTagFilters();
    void updateSearchControls();
    void focusSearch();

    QStringList selectedPaths() const;           // Auswahl, sonst das aktive Dokument
    QString singleSelectedPath() const;          // genau ein Dokument, sonst leer
    QString preferredFocusPath() const;
    void releaseFile(const QString &path);
    QString existingTxtFor(const QString &origPath) const;
    QString txtPreviewPathFor(const QString &origPath) const;
    QString preferredPdfWithText(const QString &path) const;
    bool isPrintable(const QString &path) const;
    bool isScanCompatible(const QString &path) const;
    bool canScanSelection(const QStringList &paths) const;

    void showPreview(const QString &origPath, bool force = false);
    void showTextFor(const QString &txtPath, const QString &origPath);
    void showMessagePage(const QString &text);
    void toggleTextView();
    void openSelectedExternally();
    void onRotationDecisionNeeded();
    void onSplitSelectionChanged(const QList<int> &pages, const QList<int> &previous, bool bulk);

    void showHeaderMenu(const QPoint &globalPos);
    void showRowMenu(const QPoint &globalPos);
    void rebuildTagsSubmenu();
    void rebuildDbMenu();
    void chooseDocDir();
    bool switchDocDir(const QString &newDir);
    void rememberDocDir(const QString &dir);

    // ---- Tags (MainWindow_tags.cpp)
    QStringList readGlobalTags() const;
    bool writeGlobalTags(const QStringList &tags);
    void rebuildTagButtons();
    void syncTagButtonStates();
    void onTagButtonClicked(const QString &tag);
    void onTagExcludeToggled(const QString &tag, bool exclude);
    void afterFilterChange();
    void reorderGlobalTag(const QString &tag, int targetIndex);
    void openTagManager();
    void renameTagDialog(const QString &tag);
    bool renameGlobalTag(const QString &oldName, const QString &newName, bool pushUndo);
    bool deleteGlobalTag(const QString &tag, bool pushUndo);
    void undoGlobalTagDelete(const QString &tag, int index, const QList<TagBackup> &entries, bool wasIncluded, bool wasExcluded);
    void scrollTagRow(bool right);
    void refreshTagScrollButtons();

    QStringList tagsOfTxt(const QString &txtPath) const;      // leer, wenn Datei fehlt
    QStringList realTags(const QStringList &tags) const;      // ohne "Untagged"
    QStringList writeTagsToTxt(const QString &txtPath, const QStringList &tags);
    void updateTagsArea();
    void onTagAreaChanged(const QStringList &tags);
    void toggleTagOnSelection(const QString &tag, bool add);
    void removeAllTagsFromSelection();
    void restoreTagsBatch(const QList<TagBackup> &entries, const QString &focusPath);
    void finalizeTagChanges(const QStringList &changedPaths, const QStringList &keepSelection = {});

    // ---- Aktionen (MainWindow_actions.cpp)
    void startImport(const QStringList &files, const QMap<QString, QStringList> &tagsBySource = {},
                     const QMap<QString, QString> &textBySource = {}, const QString &undoLabel = QStringLiteral("Import"));
    void onImportProgress(int percent, const QString &message);
    void onImportFinished(bool success, const QString &message);
    void restoreOverwriteBackups(const QList<OverwriteBackup> &plan);
    bool importRunning() const { return m_importThread != nullptr; }
    bool scanRunning() const { return m_rescanThread != nullptr; }

    void scanSelection();
    void queueRescans(const QList<RescanJob> &jobs);
    void kickScanPipeline();
    void startRescan(const RescanJob &job);
    void onRescanFinished(bool success, const QString &message);
    void undoRescanBatch(const QList<RescanUndoInfo> &entries, const QString &focusPath);

    void deleteSelection();
    void trashWithUndo(const QStringList &docPaths, const QString &description);
    void trashWithoutUndo(const QStringList &paths);
    void afterPathsRemoved(const QStringList &docPaths, const QString &focusPath);
    void renameDocument(const QString &path);
    void applyRename(const QString &from, const QString &to, bool pushUndo);
    void setIssueDate(const QString &path);

    void convertSelectionToPdf();
    void convertConverterList(Destination destination);
    struct ConvertResult {
        QStringList completedSources, skippedSources, generated;
        bool cancelled = false;
    };
    ConvertResult convertBatch(const QStringList &sources, Destination destination, const QString &undoLabel,
                               const QString &successTitle, const QString &openLabel);
    bool ensureConvertible(const QStringList &paths, bool forPrint);
    GeneratedTarget prepareGeneratedTarget(QString name, Destination destination, int forcedAction = -1,
                                           bool allowApplyAll = false);
    void importGeneratedPdf(const GeneratedTarget &target, const QString &noticeTitle = QString(),
                            const QString &openLabel = QString());
    void showGeneratedNotice(const PendingNotice &notice);
    // Nicht modaler Hinweis unten rechts (ersetzt die früheren Erfolgsdialoge); legt den Host bei Bedarf an.
    void showToast(ToastKind kind, const QString &title, const QString &html, const QList<ToastAction> &actions = {});
    void showSuccessToast(const QString &title, const QString &intro, const QStringList &paths,
                          const QList<ToastAction> &actions = {});
    void sendToMerger(const QStringList &paths);

    QStringList copyToExport(const QStringList &sources, QStringList *skipped = nullptr);
    void exportCollector();
    void quickExport();
    void mergeList(Destination destination);
    void splitPdf(Destination destination);
    void validateSplitPages();
    void clearSplitterUi();

    void printSelection();
    void quickPrint();
    void printQueue();

    void undoLast();
    void undoToIndex(int index1Based);
    void commitRotation();

    // ---- Zustand
    QJsonObject m_config;
    QString m_docDir;
    std::unique_ptr<DocumentManager> m_manager;
    UndoStack m_undo;
    PrintManager *m_printer = nullptr;
    SyncManager *m_sync = nullptr;       // Abgleich mit einem zweiten Rechner im Heimnetz
    QPushButton *m_btnSync = nullptr;

    QSet<QString> m_include, m_exclude;
    QString m_activePath;
    QString m_rememberedPath;
    ViewMode m_viewMode = ViewMode::Preview;
    bool m_rightPaneVisible = true;
    bool m_previewDirty = false;
    QRect m_normalGeometry;
    QRect m_collapsedGeometry; // Zielgröße des Fensters bei eingeklappter Vorschau
    bool m_wasMaximized = false;
    QList<int> m_splitterSizes;
    int m_restoreStackIndex = -1;
    bool m_inRotationDecision = false;
    bool m_shuttingDown = false;

    // Import / Scan
    QThread *m_importThread = nullptr;
    ImportWorker *m_importWorker = nullptr;
    QStringList m_pendingImportPaths;
    QString m_pendingUndoLabel;
    QList<OverwriteBackup> m_pendingOverwrites;
    QList<std::shared_ptr<QTemporaryDir>> m_importTempDirs;
    std::optional<PendingNotice> m_pendingNotice;
    QThread *m_rescanThread = nullptr;
    RescanWorker *m_rescanWorker = nullptr;
    QList<RescanJob> m_rescanQueue;
    QStringList m_rescanRefreshPaths;
    QList<RescanUndoInfo> m_rescanUndo;
    RescanUndoInfo m_activeRescan;

    // ---- Widgets
    QSplitter *m_splitter = nullptr;
    QWidget *m_leftPane = nullptr, *m_rightPane = nullptr;
    QPushButton *m_btnAbout = nullptr, *m_btnOpenDb = nullptr, *m_btnOpenExport = nullptr, *m_btnSetDb = nullptr,
                *m_btnSetExport = nullptr;
    QToolButton *m_btnDbMenu = nullptr;
    QMenu *m_dbMenu = nullptr;
    QPushButton *m_btnReload = nullptr;
    PinnedSearchLineEdit *m_search = nullptr;
    QToolButton *m_searchClear = nullptr;
    QPushButton *m_searchTags = nullptr;
    QPushButton *m_btnRestoreState = nullptr, *m_btnPrint = nullptr, *m_btnConvert = nullptr, *m_btnScan = nullptr,
                *m_btnRename = nullptr, *m_btnDelete = nullptr, *m_btnText = nullptr;
    TriangleEyeButton *m_btnTogglePane = nullptr;
    ImportDropZone *m_dropZone = nullptr;
    DocListModel *m_model = nullptr;
    DocListView *m_list = nullptr;
    QTabWidget *m_tabs = nullptr;
    PrinterQueueList *m_printerList = nullptr;
    CollectorList *m_collectorList = nullptr;
    PdfConverterList *m_converterList = nullptr;
    PdfMergerList *m_mergerList = nullptr;
    PdfSplitterList *m_splitterList = nullptr;
    QLineEdit *m_splitPages = nullptr, *m_splitName = nullptr;
    QLabel *m_splitError = nullptr;
    QTimer *m_splitErrorTimer = nullptr;
    QList<MixedWeightButton *> m_exportLabelButtons;
    QList<QWidget *> m_tabControls[5];
    StatusRow *m_status = nullptr;

    QPushButton *m_btnScheme = nullptr;   // Umschalter hell/dunkel in der oberen Reihe
    QPushButton *m_btnAddTag = nullptr;
    QScrollArea *m_tagScroll = nullptr;
    TagButtonsContainer *m_tagContainer = nullptr;
    QList<DraggableTagFilterButton *> m_tagButtons;
    QToolButton *m_tagScrollLeft = nullptr, *m_tagScrollRight = nullptr;
    QPropertyAnimation *m_tagScrollAnimation = nullptr;
    TagDropArea *m_tagArea = nullptr;
    QStackedWidget *m_stack = nullptr;
    QWidget *m_startImage = nullptr;
    PdfPreviewPanel *m_pdfPanel = nullptr;
    MessagePage *m_messagePage = nullptr;
    AboutPage *m_aboutPage = nullptr;
    ImagePreviewPage *m_imagePage = nullptr;
    TextPreviewPanel *m_textPanel = nullptr;
    QPlainTextEdit *m_plainPage = nullptr;

    QPointer<QMenu> m_rowMenu, m_tagsSubmenu;
    QStringList m_menuSelection;
    QTimer *m_selectionUiTimer = nullptr;
    ToastHost *m_toastHost = nullptr; // entsteht beim ersten Toast (MainWindow_actions.cpp)
};

} // namespace jv
