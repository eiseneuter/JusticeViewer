#include "MainWindow.h"

#include "PrintManager.h"
#include "sync/SyncManager.h"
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

#include <QFile>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabWidget>
#include <QThread>
#include <QCheckBox>
#include <QPainter>
#include <QProcess>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace jv {

namespace {

// Startbild: füllt die Fläche unter Wahrung des Seitenverhältnisses und stellt keine Größenansprüche.
class FitImage : public QWidget
{
public:
    explicit FitImage(const QPixmap &pixmap) : m_pixmap(pixmap) {}

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_pixmap.isNull())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QSize size = m_pixmap.size().scaled(this->size(), Qt::KeepAspectRatio);
        painter.drawPixmap(QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size), m_pixmap);
    }

private:
    QPixmap m_pixmap;
};

constexpr int kLeftPaneMinWidth = 664; // 44 px mehr als im Original: Platz für Sync-Knopf und Design-Umschalter

struct TabMeta {
    const char *id, *title, *color, *tooltip;
};
const TabMeta kTabs[] = {
    {"printer", "Printer", "#3498db", "Drop files here, reorder them and print them automatically to your standard printer"},
    {"collector", "Collector", "#27ae60", "Drop files here to copy them to the export folder. Keep export folder empty to avoid confusion"},
    {"converter", "Converter", "#c2185b", "Drop PDF-convertable files here and send them to Export, Database or Merge"},
    {"merger", "Merger", "#e67e22", "Drop and reorder PDF and image files here to merge them into one PDF"},
    {"splitter", "Splitter", "#8e44ad", "Drop one PDF here to extract/reorder specific pages and save it as separate PDF"},
};

} // namespace

MainWindow::MainWindow()
{
    loadAppConfig();
    m_docDir = m_config.value(QStringLiteral("doc_dir")).toString();
    QDir().mkpath(configDir());
    if (!QFileInfo::exists(defaultTagsFile())) {
        QFile bundled(resourcePath(QStringLiteral("tags.txt")));
        if (!bundled.copy(defaultTagsFile()))
            writeTextFile(defaultTagsFile(), QStringLiteral("Other\n"));
        QFile::setPermissions(defaultTagsFile(), QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
    }
    m_manager = std::make_unique<DocumentManager>(m_docDir);
    m_manager->loadTags();
    m_manager->scanDocuments();

    setWindowTitle(QStringLiteral("JusticeViewer - %1").arg(QDir(m_docDir).dirName().isEmpty() ? QStringLiteral("Database")
                                                                                                : QDir(m_docDir).dirName()));
    setWindowIcon(QIcon(QStringLiteral(":/icon.png")));
    m_printer = new PrintManager(this, [this] { return exportDir(); }, this);
    // Sync: lauscht (falls eingerichtet) auf den anderen Rechner; nach einem Abgleich die Liste auffrischen.
    m_sync = new SyncManager(this, [this] { return m_docDir; }, this);
    connect(m_sync, &SyncManager::localDatabaseChanged, this, [this](const QString &dir) {
        if (QDir::cleanPath(dir) == QDir::cleanPath(m_docDir) && !m_shuttingDown)
            reloadAll();
    });
    connect(m_sync, &SyncManager::statusMessage, this, [this](const QString &text) {
        if (!text.isEmpty())
            showToast(ToastKind::Info, QStringLiteral("Sync"), text.toHtmlEscaped());
    });
    m_sync->start();
    m_selectionUiTimer = new QTimer(this);
    m_selectionUiTimer->setSingleShot(true);
    m_selectionUiTimer->setInterval(0);
    connect(m_selectionUiTimer, &QTimer::timeout, this, &MainWindow::updateSelectionUi);

    buildUi();
    setupShortcuts();
    applySavedColumns();
    applySavedSortState();
    applySavedFilterState();
    rebuildTagButtons();
    m_model->setDocuments(m_manager->documents());
    applyFilter();
    showStartImage();
    updateActionButtons();
    resize(1720, 960);
    QTimer::singleShot(0, this, [this] { m_search->setFocus(); });

    connect(m_printer, &PrintManager::jobStarted, this, [this](const QString &path, const QString &queuePath) {
        if (!queuePath.isEmpty())
            m_printerList->setItemStatus(queuePath, QStringLiteral("Printing"));
        m_status->showStatus(QStringLiteral("Printing: %1").arg(QFileInfo(path).fileName()), 0, true);
    });
    connect(m_printer, &PrintManager::jobFinished, this, [this](const QString &, const QString &queuePath, bool ok) {
        if (!queuePath.isEmpty())
            m_printerList->setItemStatus(queuePath, ok ? QStringLiteral("Done") : QStringLiteral("Queued"));
    });
    connect(m_printer, &PrintManager::allJobsFinished, this, [this] { m_status->scheduleHide(700); });
    connect(m_printer, &PrintManager::errorOccurred, this,
            [this](const QString &title, const QString &text) { dialogs::critical(this, title, text); });
}

MainWindow::~MainWindow() = default;

// ---------------------------------------------------------------- Konfiguration --

void MainWindow::loadAppConfig()
{
    m_config = loadConfig();
    const QString programDir = QCoreApplication::applicationDirPath();
    auto ensurePath = [&](const QString &key, const QString &fallback) {
        QString value = m_config.value(key).toString().trimmed();
        m_config.insert(key, QDir::cleanPath(QFileInfo(value.isEmpty() ? fallback : value).absoluteFilePath()));
    };
    ensurePath(QStringLiteral("program_dir"), programDir);
    // Ohne gewählte Datenbank: ein eigener Ordner statt des Programmordners.
    ensurePath(QStringLiteral("doc_dir"),
               QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/JusticeViewer"));
    QDir().mkpath(m_config.value(QStringLiteral("doc_dir")).toString());
    if (!m_config.contains(QStringLiteral("always_auto_scan_enabled")))
        m_config.insert(QStringLiteral("always_auto_scan_enabled"), true);
    QJsonArray known;
    QSet<QString> seen;
    for (const QJsonValue &v : m_config.value(QStringLiteral("known_doc_dirs")).toArray()) {
        const QString raw = v.toString().trimmed();
        if (raw.isEmpty())
            continue;
        const QString dir = QDir::cleanPath(QFileInfo(raw).absoluteFilePath());
        if (dir == m_config.value(QStringLiteral("program_dir")).toString() || seen.contains(dir))
            continue;
        seen.insert(dir);
        known.append(dir);
    }
    m_config.insert(QStringLiteral("known_doc_dirs"), known);
}

void MainWindow::saveCfg() { saveConfig(m_config); }

QString MainWindow::exportDir() const
{
    const QString dir = m_config.value(QStringLiteral("export_dir")).toString();
    return dir.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation) + QStringLiteral("/Doc-Exports") : dir;
}

void MainWindow::openPathChecked(const QString &path)
{
    if (!QFileInfo::exists(path))
        return;
    if (!openPath(path))
        dialogs::critical(this, QStringLiteral("Error Opening Path"),
                          QStringLiteral("Could not open path:\n%1\n\nCheck system association for this file type.").arg(path));
}

void MainWindow::openDocDir() { openPathChecked(m_docDir); }

void MainWindow::openExportFolder()
{
    if (!QDir().mkpath(exportDir())) {
        dialogs::critical(this, QStringLiteral("Error"), QStringLiteral("Could not create export folder: %1").arg(exportDir()));
        return;
    }
    openPathChecked(exportDir());
}

void MainWindow::selectExportDir()
{
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Export Directory"), exportDir());
    if (dir.isEmpty())
        return;
    m_config.insert(QStringLiteral("export_dir"), dir);
    saveCfg();
    updateExportButtonLabels();
}

void MainWindow::updateExportButtonLabels()
{
    const QString tip = QStringLiteral("Export folder: %1").arg(QDir::toNativeSeparators(exportDir()));
    m_btnOpenExport->setToolTip(theme::withShortcut(QStringLiteral("CTRL+E"), QStringLiteral("Open Export folder")) + QLatin1Char('\n') + tip);
}

// ----------------------------------------------------------------------- Aufbau --

QPushButton *MainWindow::makePanelButton(const QString &text, const QString &tooltip, const QIcon &icon)
{
    auto *button = new QPushButton(text);
    button->setToolTip(tooltip);
    button->setFixedHeight(30);
    button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    button->setStyleSheet(theme::buttonStyle(theme::ButtonRole::Neutral));
    if (!icon.isNull())
        button->setIcon(icon);
    return button;
}

QPushButton *MainWindow::makeTabButton(const QString &text, const QString &suffix, const QString &color,
                                       const QString &hover, const QString &pressed)
{
    auto *button = new MixedWeightButton(text, suffix);
    button->setFixedHeight(30);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // Weiße Schrift auf der Reiterfarbe, in beiden Schemata.
    button->setStyleSheet(theme::buttonStyle(color, hover, pressed, QStringLiteral("#ffffff"), QStringLiteral("#bdc3c7")));
    return button;
}

void MainWindow::buildUi()
{
    auto *central = new QWidget;
    setCentralWidget(central);
    auto *mainLayout = new QVBoxLayout(central);
    // Linker und rechter Rand gleich: setRightPaneVisible() rechnet damit die eingeklappte Breite aus.
    // (8 statt früher 10: das gleicht zusammen mit dem schmaleren Spalt den Innenabstand der Vorschaukarte aus,
    // die Mindestbreite des Fensters bleibt dadurch unverändert.)
    mainLayout->setContentsMargins(8, 5, 8, 2);
    mainLayout->setSpacing(5);

    m_splitter = new QSplitter(Qt::Horizontal);
    m_leftPane = new QWidget;
    m_leftPane->setMinimumWidth(kLeftPaneMinWidth);
    auto *left = new QVBoxLayout(m_leftPane);
    left->setContentsMargins(0, 0, 0, 0);
    left->setSpacing(5);
    left->addLayout(buildTopRow());
    left->addLayout(buildSearchRow());
    left->addLayout(buildActionRow());

    m_dropZone = new ImportDropZone;
    auto *zoneLayout = new QVBoxLayout(m_dropZone);
    zoneLayout->setContentsMargins(0, 0, 0, 0);
    m_model = new DocListModel(this);
    m_list = new DocListView(m_model);
    zoneLayout->addWidget(m_list);
    // Karte um die Liste: die Liste reicht bis an den Rand, die Karte rundet ihre Ecken.
    QWidget *listCard = theme::makeCard();
    auto *listCardLayout = new QVBoxLayout(listCard);
    listCardLayout->setContentsMargins(1, 1, 1, 1);
    listCardLayout->addWidget(m_dropZone);
    left->addSpacing(theme::kCardGap - left->spacing());
    left->addWidget(listCard, 1);
    left->addSpacing(theme::kCardGap - left->spacing());
    left->addWidget(buildTabs());

    m_rightPane = buildRightPane();
    m_splitter->addWidget(m_leftPane);
    m_splitter->addWidget(m_rightPane);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({kLeftPaneMinWidth, 1300});
    mainLayout->addWidget(m_splitter, 1);

    m_status = new StatusRow(&m_undo, m_config.value(QStringLiteral("always_auto_scan_enabled")).toBool(true));
    mainLayout->addWidget(m_status);

    connect(m_dropZone, &ImportDropZone::filesDropped, this, [this](const QStringList &files) { startImport(files); });
    connect(m_list, &DocListView::userCurrentChanged, this, [this](const QString &path) {
        m_rememberedPath = path;
        showPreview(path);
    });
    connect(m_list, &DocListView::rowClicked, this, [this](const QString &path) {
        m_rememberedPath = path;
        showPreview(path);
    });
    connect(m_list, &DocListView::rowDoubleClicked, this, &MainWindow::openPathChecked);
    connect(m_list, &DocListView::selectionPathsChanged, this, &MainWindow::scheduleSelectionUiUpdate);
    connect(m_list, &DocListView::enterPressed, this, &MainWindow::openSelectedExternally);
    connect(m_list, &DocListView::renameRequested, this, &MainWindow::renameDocument);
    connect(m_list, &DocListView::deleteRequested, this, &MainWindow::deleteSelection);
    connect(m_list, &DocListView::setDateRequested, this, &MainWindow::setIssueDate);
    connect(m_list, &DocListView::rowContextMenuRequested, this, &MainWindow::showRowMenu);
    connect(m_list, &DocListView::headerContextMenuRequested, this, &MainWindow::showHeaderMenu);
    connect(m_list, &DocListView::sortChangedByUser, this, [this](int, Qt::SortOrder) { saveSortState(); });
    connect(m_model, &DocListModel::rebuilt, this, [this] { m_dropZone->setEmptyHintVisible(m_model->totalCount() == 0); });

    connect(m_status, &StatusRow::undoRequested, this, &MainWindow::undoLast);
    connect(m_status, &StatusRow::undoToIndexRequested, this, &MainWindow::undoToIndex);
    connect(m_status, &StatusRow::autoScanToggled, this, [this](bool on) {
        m_config.insert(QStringLiteral("always_auto_scan_enabled"), on);
        saveCfg();
    });
    updateExportButtonLabels();
}

QLayout *MainWindow::buildTopRow()
{
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4); // etwas enger als die übrigen Reihen: Umschalter und Spendenhinweis müssen auf 620 px passen

    m_btnAbout = makePanelButton(QStringLiteral("?"), theme::withShortcut(QStringLiteral("F1"), QStringLiteral("About JusticeViewer")));
    m_btnAbout->setFixedSize(30, 30);
    connect(m_btnAbout, &QPushButton::clicked, this, &MainWindow::showAbout);
    row->addWidget(m_btnAbout);

    m_btnOpenDb = makePanelButton(QStringLiteral("Open DB"),
                                  theme::withShortcut(QStringLiteral("CTRL+D"), QStringLiteral("Open current database folder")),
                                  theme::folderIcon());
    connect(m_btnOpenDb, &QPushButton::clicked, this, &MainWindow::openDocDir);
    row->addWidget(m_btnOpenDb);

    m_btnOpenExport = makePanelButton(QStringLiteral("Open Export"),
                                      theme::withShortcut(QStringLiteral("CTRL+E"), QStringLiteral("Open Export folder")),
                                      theme::folderIcon());
    connect(m_btnOpenExport, &QPushButton::clicked, this, &MainWindow::openExportFolder);
    row->addWidget(m_btnOpenExport);

    // "Set DB" mit angesetztem Pfeil für die zuletzt benutzten Datenbanken
    auto *dbBox = new QWidget;
    auto *dbLayout = new QHBoxLayout(dbBox);
    dbLayout->setContentsMargins(0, 0, 0, 0);
    dbLayout->setSpacing(1);
    m_btnSetDb = makePanelButton(QStringLiteral("Set DB"), QStringLiteral("Select or change database folder"));
    m_btnSetDb->setStyleSheet(m_btnSetDb->styleSheet()
                              + QStringLiteral(" QPushButton { border-top-right-radius: 0px; border-bottom-right-radius: 0px; }"));
    connect(m_btnSetDb, &QPushButton::clicked, this, &MainWindow::chooseDocDir);
    m_btnDbMenu = new QToolButton;
    m_btnDbMenu->setFixedSize(18, 30);
    m_btnDbMenu->setIcon(QIcon(theme::trianglePixmap(QStringLiteral("down"), QColor(theme::kText), 7, 8)));
    m_btnDbMenu->setIconSize(QSize(7, 8));
    m_btnDbMenu->setToolTip(QStringLiteral("Show recent database folders"));
    m_btnDbMenu->setStyleSheet(QStringLiteral(
        "QToolButton { background-color: %1; border: 1px solid %5; border-left: none; border-top-right-radius: %4px;"
        " border-bottom-right-radius: %4px; padding: 0px; }"
        "QToolButton:hover, QToolButton:focus { background-color: %2; } QToolButton:pressed { background-color: %3; }")
                                   .arg(theme::kRaised, theme::kRaisedHover, theme::kRaisedPressed)
                                   .arg(theme::kRadius)
                                   .arg((theme::isLight() ? QColor(theme::kRaised).darker(114) : QColor(theme::kRaised).lighter(118)).name()));
    m_dbMenu = new QMenu(this);
    theme::styleMenu(m_dbMenu);
    connect(m_btnDbMenu, &QToolButton::clicked, this, [this] {
        rebuildDbMenu();
        m_dbMenu->popup(m_btnDbMenu->mapToGlobal(QPoint(0, m_btnDbMenu->height() + 2)));
    });
    dbLayout->addWidget(m_btnSetDb);
    dbLayout->addWidget(m_btnDbMenu);
    row->addWidget(dbBox);

    m_btnSetExport = makePanelButton(QStringLiteral("Set Export"), QStringLiteral("Select or change Export folder"));
    connect(m_btnSetExport, &QPushButton::clicked, this, &MainWindow::selectExportDir);
    row->addWidget(m_btnSetExport);

    // Umschalter hell/dunkel: zeigt, wohin der Klick führt (Sonne = ins Helle, Mond = ins Dunkle).
    const bool light = theme::isLight();
    m_btnSync = makePanelButton(QStringLiteral("Sync"), QStringLiteral("Synchronize this database with another computer in your home network"));
    m_btnSync->setProperty("compact_button", true);
    connect(m_btnSync, &QPushButton::clicked, this, [this] { m_sync->openSyncDialog(); });
    row->addWidget(m_btnSync);

    m_btnScheme = makePanelButton(QString(), light ? QStringLiteral("Switch to dark design") : QStringLiteral("Switch to light design"),
                                  theme::glyphIcon(light ? theme::Glyph::Moon : theme::Glyph::Sun));
    m_btnScheme->setFixedSize(30, 30);
    connect(m_btnScheme, &QPushButton::clicked, this, &MainWindow::toggleColorScheme);
    row->addWidget(m_btnScheme);

    // Die obere Reihe ist wie im Original etwas kleiner beschriftet, damit der Spendenhinweis daneben passt.
    for (QPushButton *button : {m_btnOpenDb, m_btnOpenExport, m_btnSetDb, m_btnSetExport}) {
        button->setProperty("compact_button", true);
        button->setIconSize(QSize(14, 14));
    }
    row->addStretch(1);
    row->addWidget(new CoffeeDonateWidget(this));
    return row;
}

QLayout *MainWindow::buildSearchRow()
{
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(5);

    m_btnReload = makePanelButton(QString(), theme::withShortcut(QStringLiteral("F5"),
                                                                 QStringLiteral("Refresh files list to show tagging or file changes.")),
                                  theme::reloadIcon());
    m_btnReload->setFixedSize(30, 30);
    connect(m_btnReload, &QPushButton::clicked, this, [this] { reloadAll(); });
    row->addWidget(m_btnReload);

    m_search = new PinnedSearchLineEdit(nullptr, 10);
    m_search->setPlaceholderText(QStringLiteral("Full text search..."));
    m_search->setToolTip(theme::withShortcut(QStringLiteral("CTRL+F"), QStringLiteral("Search by filename or content keywords")));
    m_search->setFixedHeight(30);
    m_search->setStyleSheet(theme::lineEditStyle());
    connect(m_search, &QLineEdit::textChanged, this, &MainWindow::onSearchChanged);
    connect(m_search, &QLineEdit::returnPressed, this, &MainWindow::onSearchChanged);
    m_search->setTrailingDeleteCallback([this] {
        if (m_include.isEmpty() && m_exclude.isEmpty())
            return false;
        clearTagFilters();
        return true;
    });
    m_search->installEventFilter(this);

    m_searchClear = new QToolButton(m_search);
    m_searchClear->setIcon(theme::clearIcon());
    m_searchClear->setToolTip(QStringLiteral("Clear"));
    m_searchClear->setCursor(Qt::ArrowCursor);
    m_searchClear->setFixedSize(16, 16);
    m_searchClear->setStyleSheet(theme::subControlStyle());
    connect(m_searchClear, &QToolButton::clicked, this, &MainWindow::clearSearch);

    m_searchTags = new QPushButton(QStringLiteral("tags"), m_search);
    m_searchTags->setCursor(Qt::ArrowCursor);
    m_searchTags->setFocusPolicy(Qt::TabFocus);
    m_searchTags->setToolTip(QStringLiteral("Deactivate all tags"));
    m_searchTags->setStyleSheet(theme::buttonStyle(theme::kTagChipBorder, QStringLiteral("#5dade2"), theme::kTagChip, QStringLiteral("#ffffff"))
                                + QStringLiteral(" QPushButton { font-size: 10px; font-weight: bold; padding: 0px 6px; border-radius: 9px; }"));
    m_searchTags->setFixedSize(42, 18);
    m_searchTags->hide();
    connect(m_searchTags, &QPushButton::clicked, this, [this] {
        clearTagFilters();
        focusSearch();
    });
    row->addWidget(m_search, 1);
    updateSearchControls();
    return row;
}

QLayout *MainWindow::buildActionRow()
{
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(5);

    m_btnRestoreState = new QPushButton;
    m_btnRestoreState->setIcon(theme::saveIcon());
    m_btnRestoreState->setFixedSize(30, 30);
    m_btnRestoreState->setCheckable(true);
    m_btnRestoreState->setChecked(m_config.value(QStringLiteral("doc_restore_state_enabled")).toBool(false));
    m_btnRestoreState->setToolTip(QStringLiteral("Restore filters and sorting upon restart"));
    m_btnRestoreState->setStyleSheet(theme::buttonStyle(theme::ButtonRole::Neutral)
                                     + QStringLiteral(" QPushButton:checked { background-color: %1; }").arg(theme::kAccent));
    connect(m_btnRestoreState, &QPushButton::toggled, this, [this](bool on) {
        m_config.insert(QStringLiteral("doc_restore_state_enabled"), on);
        saveSortState();
        saveFilterState();
    });
    row->addWidget(m_btnRestoreState);

    auto add = [&](const QString &text, theme::Glyph glyph, const QString &tip, std::function<void()> slot) {
        auto *button = new QPushButton(text);
        theme::setButtonGlyph(button, glyph); // Farbe und Wechsel (Text/Preview) pflegt updateActionButtons()
        button->setFixedHeight(30);
        button->setToolTip(tip);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(button, &QPushButton::clicked, this, [slot] { slot(); });
        row->addWidget(button, 1);
        return button;
    };
    m_btnPrint = add(QStringLiteral("Print"), theme::Glyph::Print, theme::withShortcut(QStringLiteral("CTRL+P"), QStringLiteral("Print selected document")),
                     [this] { printSelection(); });
    m_btnConvert = add(QStringLiteral("PDF Convert"), theme::Glyph::PdfConvert, QStringLiteral("Convert to PDF, scan and import into database"),
                       [this] { convertSelectionToPdf(); });
    m_btnScan = add(QStringLiteral("Scan"), theme::Glyph::Scan, theme::withShortcut(QStringLiteral("F6"), QStringLiteral("Missing Text file. Click to scan/create.")),
                    [this] { scanSelection(); });
    m_btnRename = add(QStringLiteral("Rename"), theme::Glyph::Rename, theme::withShortcut(QStringLiteral("F2"), QStringLiteral("Rename selected document")),
                      [this] {
                          const QString path = singleSelectedPath();
                          if (!path.isEmpty())
                              renameDocument(path);
                      });
    m_btnDelete = add(QStringLiteral("Delete"), theme::Glyph::Delete,
                      theme::withShortcut(QStringLiteral("DEL"), QStringLiteral("Move selected document(s) to system trash bin.")),
                      [this] { deleteSelection(); });
    m_btnText = add(QStringLiteral("Text"), theme::Glyph::Text, theme::withShortcut(QStringLiteral("F3"), QStringLiteral("View extracted text.")),
                    [this] { toggleTextView(); });
    m_btnTogglePane = new TriangleEyeButton;
    connect(m_btnTogglePane, &QPushButton::clicked, this, &MainWindow::toggleRightPane);
    row->addWidget(m_btnTogglePane);
    return row;
}

QWidget *MainWindow::buildProcessTab(BaseProcessList *list, const QString &placeholder, const QString &clearTip,
                                     const QList<QPushButton *> &actionButtons, std::function<void()> onClear)
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(7, 6, 7, 7); // Innenabstand der Karte
    layout->setSpacing(5);
    list->setPlaceholderText(placeholder);
    layout->addWidget(list, 1);
    connect(list, &BaseProcessList::selectionColorsDirty, this, &MainWindow::scheduleSelectionUiUpdate);
    auto preview = [this](QListWidgetItem *item) {
        if (item)
            showPreview(item->data(ProcessPathRole).toString());
    };
    connect(list, &QListWidget::itemClicked, this, preview);
    connect(list, &QListWidget::currentItemChanged, this, [preview](QListWidgetItem *item, QListWidgetItem *) {
        if (!(QApplication::mouseButtons() & Qt::LeftButton))
            preview(item);
    });

    auto *bottom = new QHBoxLayout;
    bottom->setContentsMargins(0, 0, 0, 0);
    bottom->setSpacing(5);
    auto *clear = makePanelButton(QString(), clearTip, theme::broomIcon());
    clear->setFixedSize(30, 30);
    connect(clear, &QPushButton::clicked, this, [onClear] { onClear(); });
    bottom->addWidget(clear);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(actionButtons.size() > 1 ? 2 : 0);
    for (QPushButton *button : actionButtons)
        actions->addWidget(button, 1);
    bottom->addLayout(actions, 1);
    auto *folder = makePanelButton(QString(), QStringLiteral("Open Export folder"), theme::folderIcon());
    folder->setFixedSize(30, 30);
    connect(folder, &QPushButton::clicked, this, &MainWindow::openExportFolder);
    bottom->addWidget(folder);
    layout->addLayout(bottom);
    page->setProperty("jv_clear", QVariant::fromValue<QWidget *>(clear));
    page->setProperty("jv_bottom", QVariant::fromValue<void *>(bottom));
    return page;
}

QWidget *MainWindow::buildTabs()
{
    // Karte fester Höhe; die Reiterleiste schließt oben bündig ab, die Seiten bringen den Innenabstand mit.
    QWidget *container = theme::makeCard();
    container->setFixedHeight(318);
    auto *layout = new QVBoxLayout(container);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    // setTabBar ist geschützt, daher eine kleine Ableitung.
    struct OpenTabWidget : QTabWidget { using QTabWidget::setTabBar; };
    auto *tabWidget = new OpenTabWidget;
    m_tabs = tabWidget;
    // Die Reiter füllen stets die Breite; ihre feste Breite darf das Fenster nicht am Schrumpfen hindern.
    m_tabs->setMinimumWidth(200);
    // Fokus nimmt die Reiterleiste selbst; das Reiter-Widget würde ihn sonst ein zweites Mal dorthin umlenken.
    m_tabs->setFocusPolicy(Qt::NoFocus);
    QList<QColor> accents;
    for (const TabMeta &meta : kTabs)
        accents << QColor(QLatin1String(meta.color));
    auto *bar = new AccentTabBar(accents, 5);
    tabWidget->setTabBar(bar);
    bar->setExpanding(true);
    bar->setUsesScrollButtons(false);
    bar->setMovable(true);
    bar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_tabs->setStyleSheet(QStringLiteral(
        "QTabWidget, QTabBar, QStackedWidget, #ToolPage { background: transparent; }"
        "QTabWidget::pane { border: none; border-top: 1px solid %1; }"
        "QTabBar::tab { color: %5; font-weight: bold; padding: 6px 2px; background: %2; border: none; margin-top: 2px;"
        " border-top-left-radius: %4px; border-top-right-radius: %4px; }"
        "QTabBar::tab:hover { background: %3; }"
        "QTabBar::tab:selected { background: %1; margin-top: 0px; }")
                              .arg(theme::kTabSelected, theme::kTabIdle, theme::kTabHover)
                              .arg(theme::kRadius)
                              .arg(theme::kText));

    // Printer
    m_printerList = new PrinterQueueList;
    m_printerList->setPathFilter([this](const QString &path) { return isPrintable(path); });
    auto *printButton = makeTabButton(QStringLiteral("Print"), QStringLiteral("(to standard printer)"), QStringLiteral("#3498db"),
                                      QStringLiteral("#5dade2"), QStringLiteral("#2874a6"));
    connect(printButton, &QPushButton::clicked, this, &MainWindow::printQueue);
    QWidget *printerTab = buildProcessTab(m_printerList, QStringLiteral("Drop printable document files here to print in desired order"),
                                          QStringLiteral("Clear printer queue"), {printButton}, [this] { m_printerList->clear(); });

    // Collector
    m_collectorList = new CollectorList;
    auto *exportButton = makeTabButton(QStringLiteral("Export"), QStringLiteral("(to Export folder)"), QStringLiteral("#27ae60"),
                                       QStringLiteral("#2ecc71"), QStringLiteral("#1f8b4d"));
    connect(exportButton, &QPushButton::clicked, this, &MainWindow::exportCollector);
    QWidget *collectorTab = buildProcessTab(m_collectorList, QStringLiteral("Drop any of your files here to duplicate to Export folder"),
                                            QStringLiteral("Clear list"), {exportButton}, [this] { m_collectorList->clear(); });

    auto dual = [this](const QString &a, const QString &b, const QString &color, const QString &hover, const QString &pressed,
                       std::function<void(Destination)> action) {
        auto *first = makeTabButton(a, QString(), color, hover, pressed);
        auto *second = makeTabButton(b, QString(), color, hover, pressed);
        connect(first, &QPushButton::clicked, this, [action] { action(Destination::Export); });
        connect(second, &QPushButton::clicked, this, [action] { action(Destination::Database); });
        return QList<QPushButton *>{first, second};
    };

    // Converter
    m_converterList = new PdfConverterList;
    m_converterList->setPathFilter([](const QString &path) { return !isPdfPath(path) && pdftools::isPdfConvertible(path); });
    QWidget *converterTab = buildProcessTab(
        m_converterList, QStringLiteral("Drop your convertable files here"), QStringLiteral("Clear list"),
        dual(QStringLiteral("Convert to Export"), QStringLiteral("Convert to Database"), QStringLiteral("#c2185b"), QStringLiteral("#d81b60"),
             QStringLiteral("#8e1443"), [this](Destination d) { convertConverterList(d); }),
        [this] { m_converterList->clear(); });

    // Merger
    m_mergerList = new PdfMergerList;
    m_mergerList->setPathFilter([](const QString &path) { return pdftools::isPdfConvertible(path); });
    QWidget *mergerTab = buildProcessTab(
        m_mergerList, QStringLiteral("Drop at least two convertable files here to merge them"), QStringLiteral("Clear list"),
        dual(QStringLiteral("Merge to Export"), QStringLiteral("Merge to Database"), QStringLiteral("#e67e22"), QStringLiteral("#eb984e"),
             QStringLiteral("#ca6f1e"), [this](Destination d) { mergeList(d); }),
        [this] { m_mergerList->clear(); });

    // Splitter
    m_splitterList = new PdfSplitterList;
    m_splitterList->setFixedHeight(68);
    QWidget *splitterTab = buildProcessTab(
        m_splitterList, QStringLiteral("Drop one PDF file here to split it up"), QStringLiteral("Clear list"),
        dual(QStringLiteral("Split to Export"), QStringLiteral("Split to Database"), QStringLiteral("#8e44ad"), QStringLiteral("#a569bd"),
             QStringLiteral("#6c3483"), [this](Destination d) { splitPdf(d); }),
        [this] { clearSplitterUi(); });
    {
        auto *layout = static_cast<QVBoxLayout *>(splitterTab->layout());
        layout->setStretch(0, 0);
        auto *inputs = new QHBoxLayout;
        inputs->setSpacing(5);
        m_splitPages = new QLineEdit;
        m_splitPages->setPlaceholderText(QStringLiteral("Pages"));
        m_splitPages->setStyleSheet(theme::lineEditStyle());
        m_splitName = new QLineEdit;
        m_splitName->setPlaceholderText(QStringLiteral("Name"));
        m_splitName->setStyleSheet(theme::lineEditStyle());
        theme::attachClearButton(m_splitPages);
        theme::attachClearButton(m_splitName);
        inputs->addWidget(m_splitPages, 1);
        inputs->addWidget(m_splitName, 3);
        layout->insertLayout(1, inputs);
        m_splitError = new QLabel(QStringLiteral("Invalid entry"));
        m_splitError->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(theme::kDanger));
        m_splitError->hide();
        layout->insertWidget(2, m_splitError);
        auto *hint = new QLabel(QStringLiteral("Examples:\n    10 (only page 10)\n    2,4,7 (page 2, page 4, page 7)\n"
                                               "    2-6,1 (page 2 to 6, page 1)\n    10,2,4-5 (page 10, page 2, page 4 to 5)"));
        hint->setStyleSheet(QStringLiteral("color: %1; font-style: italic; font-size: 12px;").arg(theme::kMuted));
        layout->insertWidget(3, hint);
        layout->insertStretch(4, 1);
        m_splitErrorTimer = new QTimer(this);
        m_splitErrorTimer->setSingleShot(true);
        m_splitErrorTimer->setInterval(5000);
        connect(m_splitErrorTimer, &QTimer::timeout, m_splitError, &QWidget::hide);
        connect(m_splitPages, &QLineEdit::textChanged, this, &MainWindow::validateSplitPages);
        connect(m_splitterList, &PdfSplitterList::itemAdded, this, [this](const QString &path) {
            m_splitName->setText(QFileInfo(path).completeBaseName());
            m_splitPages->setFocus();
        });
    }

    QWidget *pages[] = {printerTab, collectorTab, converterTab, mergerTab, splitterTab};
    for (int i = 0; i < 5; ++i) {
        pages[i]->setObjectName(QStringLiteral("ToolPage"));
        pages[i]->setProperty("tab_id", QString::fromLatin1(kTabs[i].id));
        m_tabs->addTab(pages[i], QString::fromLatin1(kTabs[i].title));
    }
    applySavedTabOrder();
    connect(bar, &QTabBar::tabMoved, this, &MainWindow::saveTabOrder);
    connect(bar, &QTabBar::tabMoved, this, &MainWindow::setupTabOrder);
    layout->addWidget(m_tabs);
    return container;
}

QWidget *MainWindow::buildRightPane()
{
    auto *pane = new QWidget;
    auto *layout = new QVBoxLayout(pane);
    layout->setContentsMargins(4, 0, 0, 0); // mit dem Griff des Teilers ergibt das den Kartenabstand
    layout->setSpacing(5);

    auto *tagRow = new QWidget;
    tagRow->setFixedHeight(40);
    auto *tagRowLayout = new QHBoxLayout(tagRow);
    tagRowLayout->setContentsMargins(0, 0, 0, 0);
    tagRowLayout->setSpacing(6);
    m_btnAddTag = makePanelButton(QStringLiteral("+"), theme::withShortcut(QStringLiteral("CTRL+T"), QStringLiteral("Add new Tag")));
    m_btnAddTag->setFixedSize(30, 30);
    connect(m_btnAddTag, &QPushButton::clicked, this, &MainWindow::openTagManager);
    tagRowLayout->addWidget(m_btnAddTag, 0, Qt::AlignVCenter);

    m_tagScroll = new QScrollArea;
    m_tagScroll->setFocusPolicy(Qt::NoFocus);
    m_tagScroll->setFixedHeight(40);
    m_tagScroll->setWidgetResizable(true);
    m_tagScroll->setFrameShape(QFrame::NoFrame);
    m_tagScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tagScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tagScroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    m_tagContainer = new TagButtonsContainer;
    m_tagContainer->setFixedHeight(40);
    auto *buttonsLayout = new QHBoxLayout(m_tagContainer);
    buttonsLayout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    buttonsLayout->setContentsMargins(0, 0, 0, 0);
    buttonsLayout->setSpacing(5);
    connect(m_tagContainer, &TagButtonsContainer::reorderRequested, this, &MainWindow::reorderGlobalTag);
    m_tagScroll->setWidget(m_tagContainer);
    tagRowLayout->addWidget(m_tagScroll, 1);

    auto makeArrow = [this](bool right) {
        auto *button = new QToolButton;
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setFixedSize(20, 20);
        button->setIconSize(QSize(12, 14));
        button->setToolTip(QStringLiteral("Scroll tag buttons"));
        button->setStyleSheet(QStringLiteral("QToolButton { background: transparent; border: none; }"));
        connect(button, &QToolButton::clicked, this, [this, right] { scrollTagRow(right); });
        return button;
    };
    m_tagScrollLeft = makeArrow(false);
    m_tagScrollRight = makeArrow(true);
    tagRowLayout->addWidget(m_tagScrollLeft, 0, Qt::AlignVCenter);
    tagRowLayout->addWidget(m_tagScrollRight, 0, Qt::AlignVCenter);
    connect(m_tagScroll->horizontalScrollBar(), &QScrollBar::valueChanged, this, &MainWindow::refreshTagScrollButtons);
    connect(m_tagScroll->horizontalScrollBar(), &QScrollBar::rangeChanged, this, &MainWindow::refreshTagScrollButtons);
    m_tagScrollAnimation = new QPropertyAnimation(m_tagScroll->horizontalScrollBar(), "value", this);
    m_tagScrollAnimation->setDuration(130);
    m_tagScrollAnimation->setEasingCurve(QEasingCurve::OutCubic);
    layout->addWidget(tagRow);

    // Karte: Tags des Dokuments und darunter die Vorschau.
    // Vorschau und Tag-Ablage malen selbst auf der Fensterfarbe, daher die umrandete Spielart.
    QWidget *card = theme::makeCard(true);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(3, 4, 3, 3); // schmal gehalten, siehe Ränder in buildUi()
    cardLayout->setSpacing(5);
    layout->addWidget(card, 1);

    m_tagArea = new TagDropArea;
    m_tagArea->setFixedHeight(38);
    connect(m_tagArea, &TagDropArea::tagsChanged, this, &MainWindow::onTagAreaChanged);
    connect(m_tagArea, &TagDropArea::focusRequested, this, [this] { m_list->setFocus(); });
    cardLayout->addWidget(m_tagArea);

    m_stack = new QStackedWidget;
    m_startImage = new FitImage(QPixmap(resourcePath(QStringLiteral("justizia.png"))));
    m_stack->addWidget(m_startImage);
    m_pdfPanel = new PdfPreviewPanel;
    m_stack->addWidget(m_pdfPanel);
    m_messagePage = new MessagePage;
    m_stack->addWidget(m_messagePage);
    m_aboutPage = new AboutPage;
    m_stack->addWidget(m_aboutPage);
    m_imagePage = new ImagePreviewPage;
    m_stack->addWidget(m_imagePage);
    m_textPanel = new TextPreviewPanel;
    m_stack->addWidget(m_textPanel);
    m_plainPage = new QPlainTextEdit;
    m_plainPage->setReadOnly(true);
    m_plainPage->setFrameShape(QFrame::NoFrame);
    m_plainPage->setStyleSheet(QStringLiteral("QPlainTextEdit { background-color: transparent; color: %1; border: none; }")
                                   .arg(theme::kReaderText));
    m_plainPage->viewport()->setAutoFillBackground(false);
    m_stack->addWidget(m_plainPage);
    cardLayout->addWidget(m_stack, 1);

    connect(m_pdfPanel, &PdfPreviewPanel::rotationDecisionNeeded, this, &MainWindow::onRotationDecisionNeeded);
    connect(m_pdfPanel, &PdfPreviewPanel::splitSelectionChanged, this, &MainWindow::onSplitSelectionChanged);
    connect(m_textPanel, &TextPreviewPanel::saved, this, [this](const QString &txtPath, const QString &origPath) {
        const QString path = (!origPath.isEmpty() && QFileInfo::exists(origPath)) ? origPath : txtPath;
        reloadPaths({path}, QString(), false);
        updateTagsArea();
    });
    connect(m_textPanel, &TextPreviewPanel::loadFailed, this,
            [this](const QString &) { showMessagePage(QStringLiteral("Preview not available")); });
    return pane;
}

// ------------------------------------------------------------------------- Tabs --

QString MainWindow::tabIdAt(int index) const
{
    QWidget *page = m_tabs->widget(index);
    return page ? page->property("tab_id").toString() : QString();
}

int MainWindow::tabIndexById(const QString &id) const
{
    for (int i = 0; i < m_tabs->count(); ++i)
        if (tabIdAt(i) == id)
            return i;
    return -1;
}

void MainWindow::updateTabMetadata()
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        const QString id = tabIdAt(i);
        for (const TabMeta &meta : kTabs) {
            if (id == QLatin1String(meta.id)) {
                m_tabs->setTabText(i, QString::fromLatin1(meta.title));
                m_tabs->tabBar()->setTabData(i, QColor(QLatin1String(meta.color)));
                m_tabs->setTabToolTip(i, QString::fromLatin1(meta.tooltip));
            }
        }
    }
    m_tabs->tabBar()->update();
}

void MainWindow::applySavedTabOrder()
{
    const QJsonArray saved = m_config.value(QStringLiteral("tab_order")).toArray();
    int position = 0;
    for (const QJsonValue &value : saved) {
        const int index = tabIndexById(value.toString());
        if (index < 0)
            continue;
        if (index != position)
            m_tabs->tabBar()->moveTab(index, position);
        ++position;
    }
    m_tabs->setCurrentIndex(0);
    updateTabMetadata();
}

void MainWindow::saveTabOrder()
{
    QJsonArray order;
    for (int i = 0; i < m_tabs->count(); ++i)
        order.append(tabIdAt(i));
    m_config.insert(QStringLiteral("tab_order"), order);
    saveCfg();
    updateTabMetadata();
}

void MainWindow::sendSelectionToTab(const QString &tabId)
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    BaseProcessList *list = nullptr;
    if (tabId == QLatin1String("printer")) {
        if (!std::all_of(paths.begin(), paths.end(), [this](const QString &p) { return isPrintable(p); }))
            return;
        if (!ensureConvertible(paths, true))
            return;
        list = m_printerList;
    } else if (tabId == QLatin1String("collector")) {
        list = m_collectorList;
    } else if (tabId == QLatin1String("converter")) {
        if (!std::all_of(paths.begin(), paths.end(), [](const QString &p) { return pdftools::isPdfConvertible(p); }))
            return;
        list = m_converterList;
    } else if (tabId == QLatin1String("merger")) {
        if (!std::all_of(paths.begin(), paths.end(), [](const QString &p) { return isPdfPath(p) || pdftools::isPdfConvertible(p); }))
            return;
        list = m_mergerList;
    } else if (tabId == QLatin1String("splitter")) {
        if (paths.size() != 1 || !isPdfPath(paths.first()))
            return;
        list = m_splitterList;
    }
    if (!list)
        return;
    list->addFileItems(paths);
    m_tabs->setCurrentIndex(tabIndexById(tabId));
    // Beim Teilen geht es gleich mit der Seitenangabe weiter.
    if (list == m_splitterList)
        m_splitPages->setFocus();
    else
        list->setFocus();
    scheduleSelectionUiUpdate();
}

// ------------------------------------------------------------------ Tastenkürzel --

void MainWindow::setupShortcuts()
{
    auto add = [this](const QKeySequence &keys, std::function<void()> action) {
        auto *shortcut = new QShortcut(keys, this);
        shortcut->setContext(Qt::WindowShortcut);
        connect(shortcut, &QShortcut::activated, this, [action] { action(); });
    };
    add(Qt::Key_F1, [this] { showAbout(); });
    add(Qt::Key_F2, [this] {
        const QString path = singleSelectedPath();
        if (!path.isEmpty())
            renameDocument(path);
    });
    add(Qt::Key_F3, [this] {
        if (m_btnText->isEnabled())
            toggleTextView();
    });
    add(Qt::Key_F4, [this] { toggleRightPane(); });
    add(Qt::Key_F5, [this] { reloadAll(); });
    add(Qt::Key_F6, [this] {
        if (m_btnScan->isEnabled())
            scanSelection();
    });
    add(Qt::Key_F7, [this] {
        const QString path = singleSelectedPath();
        if (!path.isEmpty())
            setIssueDate(path);
    });
    add(Qt::CTRL | Qt::Key_F, [this] { focusSearch(); });
    add(Qt::CTRL | Qt::Key_P, [this] {
        if (m_btnPrint->isEnabled())
            printSelection();
    });
    add(Qt::CTRL | Qt::SHIFT | Qt::Key_P, [this] { quickPrint(); });
    add(Qt::CTRL | Qt::SHIFT | Qt::Key_R, [this] { removeAllTagsFromSelection(); });
    add(Qt::CTRL | Qt::SHIFT | Qt::Key_E, [this] {
        if (m_list->selectedPaths().isEmpty())
            selectExportDir();
        else
            quickExport();
    });
    add(Qt::CTRL | Qt::Key_T, [this] { openTagManager(); });
    add(Qt::CTRL | Qt::Key_D, [this] { openDocDir(); });
    add(Qt::CTRL | Qt::Key_E, [this] { openExportFolder(); });
    for (int i = 0; i < 5; ++i)
        add(QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_1 + i)), [this, i] { sendSelectionToTab(tabIdAt(i)); });
    qApp->installEventFilter(this);
}

// Feste Tab-Reihenfolge wie im Original: von oben links durch Liste und Werkzeugreiter, dann Tags und Vorschau.
// Unsichtbare und gesperrte Elemente überspringt Qt von selbst.
void MainWindow::setupTabOrder()
{
    QList<QWidget *> chain{m_btnAbout, m_btnOpenDb, m_btnOpenExport, m_btnSetDb, m_btnDbMenu, m_btnSetExport, m_btnSync, m_btnScheme, m_btnReload,
                           m_searchClear, m_searchTags, m_search, m_btnRestoreState, m_btnPrint, m_btnConvert, m_btnScan,
                           m_btnRename, m_btnDelete, m_btnText, m_btnTogglePane, m_list, m_tabs ? m_tabs->tabBar() : nullptr};
    // Inhalt der Werkzeugreiter in ihrer aktuellen Reihenfolge (Liste, Eingabefelder, Knöpfe)
    for (int i = 0; m_tabs && i < m_tabs->count(); ++i)
        chain << m_tabs->widget(i)->findChildren<QWidget *>();
    if (m_status) {
        chain << m_status->navigationWidgets();
        for (QCheckBox *box : m_status->findChildren<QCheckBox *>())
            chain << box;
    }
    chain << m_btnAddTag;
    for (DraggableTagFilterButton *button : std::as_const(m_tagButtons))
        chain << button;
    if (m_pdfPanel)
        chain << m_pdfPanel->navigationWidgets();
    if (m_textPanel) {
        chain << m_textPanel->navigationWidgets();
        // Tab verlässt den Editor wie im Original, statt ein Tabulatorzeichen einzufügen.
        m_textPanel->editor()->setTabChangesFocus(true);
    }

    // Bereinigen: jedes Element einmal; Knöpfe, die in einem Eingabefeld sitzen, folgen direkt auf ihr Feld.
    // (Qt verschiebt ein Feld samt seiner Kinder; ein Kind vor seinem Feld brächte die Kette durcheinander.)
    QList<QWidget *> ordered;
    QSet<QWidget *> wanted, placed;
    for (QWidget *widget : std::as_const(chain))
        if (widget && widget->focusPolicy() != Qt::NoFocus)
            wanted.insert(widget);
    auto ownerOf = [&wanted](QWidget *widget) -> QWidget * {
        for (QWidget *p = widget->parentWidget(); p; p = p->parentWidget())
            if (wanted.contains(p) && qobject_cast<QLineEdit *>(p))
                return p;
        return nullptr;
    };
    for (QWidget *widget : std::as_const(chain)) {
        if (!wanted.contains(widget) || placed.contains(widget) || ownerOf(widget))
            continue;
        placed.insert(widget);
        ordered << widget;
        for (QWidget *child : std::as_const(chain)) {
            if (wanted.contains(child) && !placed.contains(child) && ownerOf(child) == widget) {
                placed.insert(child);
                ordered << child;
            }
        }
    }
    for (int i = 1; i < ordered.size(); ++i)
        QWidget::setTabOrder(ordered.at(i - 1), ordered.at(i));
    if (qEnvironmentVariableIsSet("JV_TEST_VERBOSE")) {
        QStringList names;
        QWidget *w = m_btnAbout;
        do {
            if (w->focusPolicy() & Qt::TabFocus)
                names << QString::fromLatin1(w->metaObject()->className()) + (w->isVisibleTo(this) && w->isEnabled() ? QString() : QStringLiteral("-"));
            w = w->nextInFocusChain();
        } while (w && w != m_btnAbout && names.size() < 400);
        qWarning().noquote() << "CHAIN" << names.join(QLatin1Char(' '));
    }
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_search && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        updateSearchControls();
    } else if (event->type() == QEvent::KeyPress && isActiveWindow()) {
        auto *key = static_cast<QKeyEvent *>(event);
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget || widget->window() != this || QApplication::activePopupWidget())
            return QMainWindow::eventFilter(watched, event);
        const bool inTextInput = qobject_cast<QLineEdit *>(QApplication::focusWidget())
                                 || qobject_cast<QPlainTextEdit *>(QApplication::focusWidget());
        // Strg+Z: überall die globale Rücknahme, nur Texteingaben behalten ihre eigene.
        if (key->matches(QKeySequence::Undo) && !inTextInput) {
            undoLast();
            return true;
        }
        // Enter auf einem fokussierten Knopf löst ihn aus.
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !(key->modifiers() & ~Qt::KeypadModifier)) {
            if (auto *button = qobject_cast<QAbstractButton *>(QApplication::focusWidget())) {
                if (button->window() == this) {
                    button->click();
                    return true;
                }
            }
        }
        // Entf: außerhalb von Eingabefeldern und Werkzeuglisten die Auswahl löschen.
        if (key->key() == Qt::Key_Delete && key->modifiers() == Qt::NoModifier && !inTextInput
            && !qobject_cast<BaseProcessList *>(QApplication::focusWidget()) && QApplication::focusWidget() != m_list) {
            if (m_btnDelete->isEnabled())
                deleteSelection();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// --------------------------------------------------------- Vorschau ein/aus, Ende --

void MainWindow::toggleRightPane() { setRightPaneVisible(!m_rightPaneVisible); }

void MainWindow::setRightPaneVisible(bool visible)
{
    if (visible == m_rightPaneVisible)
        return;
    m_rightPaneVisible = visible;
    if (!visible) {
        // Fenster auf die Breite der Liste zusammenziehen; die alte Lage merken.
        m_splitterSizes = m_splitter->sizes();
        m_wasMaximized = isMaximized();
        m_normalGeometry = m_wasMaximized ? normalGeometry() : geometry();
        // Der Listenbereich behält exakt Breite und Höhe; das Fenster wird nur rechts abgeschnitten.
        const QMargins margins = centralWidget()->layout()->contentsMargins();
        m_collapsedGeometry = QRect(pos(), QSize(m_leftPane->width() + margins.left() + margins.right(), height()));
#ifdef Q_OS_WIN
        // Ein maximiertes Fenster ragt unter Windows mit seinem Rahmen über den Bildschirmrand hinaus;
        // an derselben Stelle wäre die Titelleiste des verkleinerten Fensters oben angeschnitten.
        if (m_wasMaximized && screen()) {
            const QRect available = screen()->availableGeometry();
            m_collapsedGeometry.moveTopLeft(QPoint(qMax(pos().x(), available.left()), qMax(pos().y(), available.top())));
        }
#endif
        m_rightPane->hide();
        // Die Mindestbreite des Fensters stammt noch von der rechten Seite; erst auffrischen, dann schrumpfen.
        m_splitter->updateGeometry();
        centralWidget()->layout()->invalidate();
        centralWidget()->layout()->activate();
        if (layout())
            layout()->activate();
        if (m_wasMaximized)
            setWindowState(windowState() & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
        // Ein maximiertes Fenster stellt der Fenstermanager verzögert auf seine alte „normale“ Größe zurück;
        // deshalb die Zielgröße sofort und danach noch einmal durchsetzen (siehe auch changeEvent).
        applyCollapsedGeometry();
        for (int delay : {0, 80, 250})
            QTimer::singleShot(delay, this, &MainWindow::applyCollapsedGeometry);
        // Danach gehört die Fenstergröße wieder dem Nutzer.
        QTimer::singleShot(400, this, [this] { m_collapsedGeometry = QRect(); });
    } else {
        m_rightPane->show();
        if (m_wasMaximized || isMaximized()) {
            if (!isMaximized())
                showMaximized();
        } else if (m_normalGeometry.isValid()) {
            setGeometry(m_normalGeometry);
        }
        if (!m_splitterSizes.isEmpty())
            m_splitter->setSizes(m_splitterSizes);
        if (m_previewDirty) {
            m_previewDirty = false;
            if (m_stack->currentWidget() != m_aboutPage)
                showPreview(m_activePath, true);
        }
    }
    m_btnTogglePane->setToolTip(theme::withShortcut(QStringLiteral("F4"), visible ? QStringLiteral("Hide preview")
                                                                                 : QStringLiteral("Show preview")));
    m_btnTogglePane->setChecked(!visible);
    updateActionButtons();
}

void MainWindow::applyCollapsedGeometry()
{
    if (m_rightPaneVisible || !m_collapsedGeometry.isValid() || isMaximized() || isFullScreen())
        return;
    if (size() != m_collapsedGeometry.size())
        resize(m_collapsedGeometry.size());
    // Linke obere Ecke bleibt, wo sie war (unter Wayland bestimmt allerdings der Fenstermanager die Lage).
    if (pos() != m_collapsedGeometry.topLeft())
        move(m_collapsedGeometry.topLeft());
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && !m_rightPaneVisible && !isMaximized())
        QTimer::singleShot(0, this, &MainWindow::applyCollapsedGeometry);
    // Maximieren im eingeklappten Zustand holt die Vorschau zurück.
    if (event->type() == QEvent::WindowStateChange && isMaximized() && !m_rightPaneVisible && m_rightPane && !m_rightPane->isVisible()) {
        m_wasMaximized = true;
        QTimer::singleShot(0, this, [this] { setRightPaneVisible(true); });
    }
}

void MainWindow::toggleColorScheme()
{
    if (importRunning() || scanRunning() || (m_printer && m_printer->isBusy())) {
        dialogs::info(this, QStringLiteral("Color Scheme"), QStringLiteral("Please wait until the running job has finished."));
        return;
    }
    QString text = QStringLiteral("Switching the color scheme restarts JusticeViewer.");
    if (!m_undo.isEmpty())
        text += QStringLiteral("\nThe undo history of this session will be lost.");
    if (!dialogs::confirmYesCancel(this, QStringLiteral("Color Scheme"), text))
        return;
    m_config.insert(QStringLiteral("color_scheme"), theme::isLight() ? QStringLiteral("dark") : QStringLiteral("light"));
    saveCfg();
    if (!close())
        return; // z. B. ungespeicherter Text und Abbruch
    QStringList arguments = QCoreApplication::arguments();
    arguments.removeFirst();
    // Aus einem AppImage heraus die AppImage-Datei selbst neu starten: der Pfad des Programms liegt
    // im eingehängten bzw. ausgepackten Abbild, und das verschwindet, wenn dieser Lauf endet.
    QString program = QCoreApplication::applicationFilePath();
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    const QString appDir = qEnvironmentVariable("APPDIR");
    if (!appImage.isEmpty() && !appDir.isEmpty() && program.startsWith(appDir) && QFile::exists(appImage))
        program = appImage;
    QProcess::startDetached(program, arguments);
}

void MainWindow::showAbout()
{
    if (m_textPanel->isUnsaved() && !m_textPanel->confirmLeave())
        return;
    if (!m_rightPaneVisible)
        setRightPaneVisible(true);
    m_activePath.clear();
    m_tagArea->setActiveOrigPath(QString());
    updateTagsArea();
    updateActionButtons();
    m_stack->setCurrentWidget(m_aboutPage);
}

void MainWindow::showStartImage()
{
    m_stack->setCurrentWidget(m_startImage);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_shuttingDown) {
        QMainWindow::closeEvent(event);
        return;
    }
    if (m_textPanel->isUnsaved() && !m_textPanel->confirmLeave()) {
        event->ignore();
        return;
    }
    m_shuttingDown = true;
    qApp->removeEventFilter(this);
    m_printer->shutdown();
    if (m_importWorker)
        m_importWorker->cancel();
    for (QThread *thread : {m_importThread, m_rescanThread}) {
        if (thread) {
            thread->quit();
            thread->wait(1500);
        }
    }
    m_pdfPanel->clear();
    m_textPanel->clear();
    m_importTempDirs.clear();
    m_undo.discardAll();   // Sicherungen dieser Sitzung wegräumen
    QMainWindow::closeEvent(event);
}

} // namespace jv
