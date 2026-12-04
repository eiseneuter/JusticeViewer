#include "TextPreviewPanel.h"

#include "core/TextFormat.h"
#include "pdf/PdfView.h"
#include "ui/Theme.h"

#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace jv {

namespace {

// Eingabefeld, dessen Wunschbreite die Höchstbreite ist: es gibt bei Platzmangel nach, statt die Leiste zu sprengen.
class ElasticLineEdit : public QLineEdit
{
public:
    using QLineEdit::QLineEdit;
    QSize sizeHint() const override
    {
        const QSize hint = QLineEdit::sizeHint();
        return {maximumWidth() < QWIDGETSIZE_MAX ? maximumWidth() : hint.width(), hint.height()};
    }
};

constexpr int kFileLabelWidth = 478;
constexpr int kFieldWidth = 250;
constexpr int kFieldButton = 16;
constexpr int kPdfMargin = 12;   // Seitenrand, den PdfView um die Seiten lässt

const QString kNoDocument = QStringLiteral("No document selected");
const QString kNoPreview = QStringLiteral("No PDF preview is available for this text document.");

// Schrift direkt auf dem Fensterhintergrund: im dunklen Schema das helle Blau der Eingabefelder.
QString onBgText()
{
    return theme::isLight() ? theme::kText : theme::kInput;
}

// Dateiname in fester Spalte; zu lange Namen werden in der Mitte gekürzt statt die Leiste aufzublähen.
class FileNameLabel : public QLabel
{
public:
    using QLabel::QLabel;
    QSize sizeHint() const override { return {kFileLabelWidth, QLabel::sizeHint().height()}; }
    QSize minimumSizeHint() const override { return {60, QLabel::minimumSizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(QColor(theme::kText));
        p.drawText(rect(), Qt::AlignVCenter | Qt::AlignLeft,
                   fontMetrics().elidedText(text(), Qt::ElideMiddle, width()));
    }
};

// Bild der rechten Seite, immer vollständig eingepasst.
class FitImageView : public QWidget
{
public:
    using QWidget::QWidget;
    void setImage(const QImage &image)
    {
        m_image = image;
        m_scaled = QPixmap();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_image.isNull() || width() < 2 || height() < 2)
            return;
        const qreal dpr = devicePixelRatioF();
        const QSize target = m_image.size().scaled(size() * dpr, Qt::KeepAspectRatio);
        if (m_scaled.size() != target) {
            m_scaled = QPixmap::fromImage(m_image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
            m_scaled.setDevicePixelRatio(dpr);
        }
        const QSizeF shown = QSizeF(target) / dpr;
        QPainter p(this);
        p.drawPixmap(QPointF((width() - shown.width()) / 2.0, (height() - shown.height()) / 2.0), m_scaled);
    }

private:
    QImage m_image;
    QPixmap m_scaled;
};

// Wie toPlainText(), aber geschützte Leerzeichen bleiben erhalten; die Zeichenpositionen
// stimmen mit denen des Dokuments überein.
QString documentText(const QTextDocument *document)
{
    QString text = document->toRawText();
    for (QChar &c : text) {
        switch (c.unicode()) {
        case 0xfdd0:
        case 0xfdd1:
        case QChar::ParagraphSeparator:
        case QChar::LineSeparator:
            c = QLatin1Char('\n');
            break;
        default:
            break;
        }
    }
    return text;
}

QString firstLine(const QString &text)
{
    const qsizetype nl = text.indexOf(QLatin1Char('\n'));
    return nl < 0 ? text : text.left(nl);
}

bool isMarkerFragment(const QString &line)
{
    const QString text = line.simplified();
    if (text.isEmpty())
        return false;
    if (text.count(QLatin1Char('=')) >= 5)
        return true;
    return std::all_of(text.cbegin(), text.cend(), [](QChar c) {
        return c.isDigit() || c == QLatin1Char('=') || c == QLatin1Char('(') || c == QLatin1Char(')')
               || c == QLatin1Char(' ');
    });
}

bool hasSuffix(const QString &path, std::initializer_list<const char *> suffixes)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return std::any_of(suffixes.begin(), suffixes.end(),
                       [&](const char *s) { return suffix == QLatin1String(s); });
}

QString existingPath(const QStringList &candidates, std::initializer_list<const char *> suffixes)
{
    for (const QString &path : candidates) {
        if (!path.isEmpty() && hasSuffix(path, suffixes) && QFileInfo::exists(path))
            return path;
    }
    return {};
}

QToolButton *makeStepButton(QLineEdit *field, const QString &direction, const QString &tooltip)
{
    auto *button = new QToolButton(field);
    button->setIcon(QIcon(theme::trianglePixmap(direction, QColor(theme::kInputText), 9, 8)));
    button->setIconSize(QSize(9, 8));
    button->setToolTip(tooltip);
    button->setCursor(Qt::ArrowCursor);
    button->setFocusPolicy(Qt::TabFocus);
    button->setProperty("skip_file_list_focus_restore", true);
    button->setStyleSheet(theme::subControlStyle());
    return button;
}

QPushButton *makeHistoryButton(bool redo)
{
    auto *button = new QPushButton;
    button->setIcon(theme::undoIcon(redo));
    button->setToolTip(redo ? QStringLiteral("Redo text change") : QStringLiteral("Undo text change"));
    button->setFixedSize(30, 30);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setProperty("skip_file_list_focus_restore", true);
    return button;
}

} // namespace

TextPreviewPanel::TextPreviewPanel(QWidget *parent) : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(buildToolbar());

    m_editor = new QPlainTextEdit;
    QFont font = m_editor->font();
    font.setFamily(QStringLiteral("Monospace"));
    font.setStyleHint(QFont::Monospace);
    m_editor->setFont(font);
    m_editor->setStyleSheet(QStringLiteral("QPlainTextEdit { background-color: %1; color: %2; border: none; }")
                                .arg(theme::isLight() ? theme::kSurface : theme::kBg, onBgText()));
    m_editor->setUndoRedoEnabled(true);

    auto *saveShortcut = new QShortcut(QKeySequence::Save, m_editor);
    saveShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(saveShortcut, &QShortcut::activated, this, &TextPreviewPanel::save);

    m_side = new QWidget;
    auto *sideLayout = new QVBoxLayout(m_side);
    sideLayout->setContentsMargins(0, 0, 0, 0);
    m_sideStack = new QStackedWidget;
    m_placeholder = new QLabel(kNoPreview);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_placeholder->setStyleSheet(QStringLiteral("color: %1; background: transparent; padding: 12px;")
                                     .arg(theme::isLight() ? theme::kMuted : theme::kRaisedPressed));
    m_imageView = new FitImageView;
    m_pdf = new PdfView;
    m_sideStack->addWidget(m_placeholder);
    m_sideStack->addWidget(m_imageView);
    m_sideStack->addWidget(m_pdf);
    sideLayout->addWidget(m_sideStack);

    m_pageTab = new QLabel(QStringLiteral("Page: -"), m_side);
    m_pageTab->setAlignment(Qt::AlignCenter);
    m_pageTab->setFixedSize(88, 28);
    m_pageTab->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_pageTab->setStyleSheet(
        QStringLiteral("background-color: %1; color: %2; font-size: 14px; border: 1px solid %3;"
                       " border-bottom: none; border-top-left-radius: 7px; border-top-right-radius: 7px;"
                       " padding: 0px 6px;")
            .arg(theme::kBg, onBgText(), theme::kBorder));
    m_pageTab->hide();

    m_splitter = new QSplitter(Qt::Horizontal);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(m_editor);
    m_splitter->addWidget(m_side);
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({10000, 10000});
    root->addWidget(m_splitter, 1);

    m_search->installEventFilter(this);
    m_replace->installEventFilter(this);
    m_side->installEventFilter(this);
    m_pdf->installEventFilter(this);

    connect(m_editor, &QPlainTextEdit::textChanged, this, &TextPreviewPanel::onTextChanged);
    connect(m_editor, &QPlainTextEdit::undoAvailable, this, &TextPreviewPanel::updateHistoryButtons);
    connect(m_editor, &QPlainTextEdit::redoAvailable, this, &TextPreviewPanel::updateHistoryButtons);
    connect(m_editor->verticalScrollBar(), &QScrollBar::valueChanged, this, &TextPreviewPanel::onTextScrolled);
    connect(m_pdf, &PdfView::currentPageChanged, this, &TextPreviewPanel::onPdfPageChanged);
    connect(m_pdf, &PdfView::zoomChanged, this, [this] {
        if (!m_applyingFit)
            m_pdfAutoFit = false;
    });

    layoutFieldButtons();
    updateHistoryButtons();
    updateSplitButton();
    setUnsaved(false);
    setSideMode(SideMode::Placeholder, kNoPreview);
}

TextPreviewPanel::~TextPreviewPanel() = default;

QWidget *TextPreviewPanel::buildToolbar()
{
    auto *bar = new QWidget;
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(5, 5, 5, 0);

    m_saveButton = new QPushButton(QStringLiteral("Save"));
    m_saveButton->setIcon(theme::saveIcon());
    m_saveButton->setMinimumSize(90, 30);
    connect(m_saveButton, &QPushButton::clicked, this, &TextPreviewPanel::save);
    layout->addWidget(m_saveButton);

    m_fileLabel = new FileNameLabel(kNoDocument);
    m_fileLabel->setMaximumWidth(kFileLabelWidth);
    m_fileLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    layout->addWidget(m_fileLabel);
    layout->addSpacing(6);

    m_search = new ElasticLineEdit;
    m_search->setMinimumWidth(120);
    m_search->setMaximumWidth(kFieldWidth);
    m_search->setPlaceholderText(QStringLiteral("Search"));
    m_search->setToolTip(QStringLiteral("Search in current text document"));
    m_search->setStyleSheet(theme::lineEditStyle());
    m_searchClear = theme::attachClearButton(m_search);
    m_searchPrev = makeStepButton(m_search, QStringLiteral("up"), QStringLiteral("Previous result"));
    m_searchNext = makeStepButton(m_search, QStringLiteral("down"), QStringLiteral("Next result"));
    connect(m_search, &QLineEdit::textChanged, this, [this] { refreshHits(true); });
    connect(m_search, &QLineEdit::returnPressed, this, [this] { gotoHit(1); });
    connect(m_searchPrev, &QToolButton::clicked, this, [this] { gotoHit(-1); });
    connect(m_searchNext, &QToolButton::clicked, this, [this] { gotoHit(1); });
    layout->addWidget(m_search);

    m_hitLabel = new QLabel(QStringLiteral("0/0"));
    m_hitLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent; padding: 0px 3px;").arg(onBgText()));
    m_hitLabel->setFixedWidth(80);
    m_hitLabel->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_hitLabel);

    m_replace = new ElasticLineEdit;
    m_replace->setMinimumWidth(120);
    m_replace->setMaximumWidth(kFieldWidth);
    m_replace->setPlaceholderText(QStringLiteral("Replace"));
    m_replace->setToolTip(QStringLiteral("Replace all highlighted search results with this text"));
    m_replace->setStyleSheet(theme::lineEditStyle());
    m_replaceClear = theme::attachClearButton(m_replace);
    m_replaceButton = new QPushButton(m_replace);
    // Der gelbe Stift trägt auf dem hellen Knopf nicht; dort in Textfarbe.
    m_replaceButton->setIcon(theme::isLight() ? theme::pencilIcon(QColor(theme::kText)) : theme::pencilIcon());
    m_replaceButton->setIconSize(QSize(16, 16));
    m_replaceButton->setToolTip(QStringLiteral("Replace all highlighted results"));
    m_replaceButton->setCursor(Qt::ArrowCursor);
    m_replaceButton->setProperty("skip_file_list_focus_restore", true);
    m_replaceButton->setStyleSheet(theme::buttonStyle(theme::kBorder,
                                                      theme::isLight() ? theme::kRaisedPressed : QStringLiteral("#738ea6"),
                                                      theme::isLight() ? QColor(theme::kRaisedPressed).darker(112).name()
                                                                       : theme::kRaisedPressed)
                                   + QStringLiteral("QPushButton { padding: 0px; }"));
    connect(m_replaceButton, &QPushButton::clicked, this, &TextPreviewPanel::replaceHits);
    layout->addWidget(m_replace);

    m_undoButton = makeHistoryButton(false);
    m_redoButton = makeHistoryButton(true);
    connect(m_undoButton, &QPushButton::clicked, this, [this] {
        if (!m_editor->document()->isUndoAvailable())
            return;
        m_editor->undo();
        m_editor->setFocus();
        m_editor->centerCursor();
    });
    connect(m_redoButton, &QPushButton::clicked, this, [this] {
        if (!m_editor->document()->isRedoAvailable())
            return;
        m_editor->redo();
        m_editor->setFocus();
        m_editor->centerCursor();
    });
    layout->addWidget(m_undoButton);
    layout->addWidget(m_redoButton);

    m_splitButton = new QPushButton(QStringLiteral("Split"));
    m_splitButton->setMinimumHeight(30);
    m_splitButton->setToolTip(QStringLiteral("Show the original document next to the text"));
    m_splitButton->setProperty("skip_file_list_focus_restore", true);
    connect(m_splitButton, &QPushButton::clicked, this, [this] { setSplitEnabled(!m_splitEnabled); });
    layout->addWidget(m_splitButton);

    layout->addStretch();
    return bar;
}

void TextPreviewPanel::layoutFieldButtons()
{
    const int spacing = 2, edge = 6;
    const int y = qMax(0, (m_search->height() - kFieldButton) / 2);
    const int nextX = m_search->width() - edge - kFieldButton;
    m_searchNext->setGeometry(nextX, y, kFieldButton, kFieldButton);
    m_searchPrev->setGeometry(nextX - spacing - kFieldButton, y, kFieldButton, kFieldButton);
    const int left = kFieldButton + edge + 6;
    m_search->setTextMargins(left, 0, 2 * kFieldButton + spacing + edge + 2, 0);

    const int inset = 2;
    const int size = qMax(kFieldButton, m_replace->height() - 2 * inset);
    m_replaceButton->setGeometry(m_replace->width() - inset - size, inset, size, size);
    m_replace->setTextMargins(left, 0, size + 2 * inset + 2, 0);
}

bool TextPreviewPanel::eventFilter(QObject *watched, QEvent *event)
{
    const QEvent::Type type = event->type();
    if ((watched == m_search || watched == m_replace) && (type == QEvent::Resize || type == QEvent::Show))
        layoutFieldButtons();
    else if (watched == m_side && type == QEvent::Resize)
        placePageTab();
    else if (watched == m_pdf && type == QEvent::Resize)
        applyPdfFit();
    return QWidget::eventFilter(watched, event);
}

QList<QWidget *> TextPreviewPanel::navigationWidgets() const
{
    return {m_saveButton,  m_searchClear, m_search,        m_searchPrev, m_searchNext, m_replaceClear,
            m_replace,     m_replaceButton, m_undoButton,  m_redoButton, m_splitButton, m_editor};
}

// ---------------------------------------------------------------------------
// Laden, Speichern, Änderungsstand
// ---------------------------------------------------------------------------

QString TextPreviewPanel::text() const
{
    return documentText(m_editor->document());
}

void TextPreviewPanel::showDocument(const QString &txtPath, const QString &origPath, const QString &splitSourcePath)
{
    bool ok = false;
    const QString content = readTextFile(txtPath, &ok);
    if (!ok) {
        QMessageBox::critical(this, QStringLiteral("Error"),
                              QStringLiteral("Could not read file: %1").arg(txtPath));
        clear();
        emit loadFailed(txtPath);
        return;
    }

    // Derselbe Stand wie angezeigt (etwa das Neuladen nach dem Speichern): Position und Verlauf bleiben.
    const bool sameContent = txtPath == m_txtPath && !m_unsaved && content == m_baseline;
    m_txtPath = txtPath;
    m_origPath = origPath;
    m_splitSource = splitSourcePath;
    m_fileLabel->setText(origPath.isEmpty() ? kNoDocument : QFileInfo(origPath).fileName());
    m_fileLabel->setToolTip(origPath.isEmpty() ? QString() : QFileInfo(origPath).fileName());

    if (!sameContent) {
        resetSearchFields();
        const QScopedValueRollback<SyncSource> quiet(m_syncSource, SyncSource::Text);
        {
            const QSignalBlocker blocker(m_editor);
            m_editor->setUndoRedoEnabled(false);
            m_editor->setPlainText(content);
            m_editor->setUndoRedoEnabled(true);
        }
        m_editor->horizontalScrollBar()->setValue(0);
        m_baseline = text();
        m_markersDirty = true;
        m_textPage = 0;
        m_editor->document()->setModified(false);
        setUnsaved(false);
        updateHistoryButtons();
    }
    updateSide();
}

void TextPreviewPanel::clear()
{
    m_txtPath.clear();
    m_origPath.clear();
    m_splitSource.clear();
    m_fileLabel->setText(kNoDocument);
    m_fileLabel->setToolTip(QString());
    resetSearchFields();
    {
        const QSignalBlocker blocker(m_editor);
        m_editor->setUndoRedoEnabled(false);
        m_editor->clear();
        m_editor->setUndoRedoEnabled(true);
    }
    m_baseline.clear();
    m_markersDirty = true;
    m_textPage = 0;
    setUnsaved(false);
    updateHistoryButtons();
    updateSide();
}

bool TextPreviewPanel::save()
{
    if (m_txtPath.isEmpty())
        return false;

    // Eine zerstörte Kopfzeile würde Seitenzahl und Tags kosten: vor dem Schreiben wiederherstellen.
    QString content = text();
    const QString header = firstLine(m_baseline);
    if (isTxtHeaderLine(header) && !isTxtHeaderLine(firstLine(content))) {
        int lead = 0;
        while (lead < content.size() && content.at(lead) == QLatin1Char('\n'))
            ++lead;
        const bool headerFollows = isTxtHeaderLine(firstLine(content.mid(lead)));
        QTextCursor cursor(m_editor->document());
        cursor.setPosition(lead, QTextCursor::KeepAnchor);
        cursor.insertText(headerFollows ? QString() : header + QStringLiteral("\n\n"));
        content = text();
    }

    if (!writeTextFile(m_txtPath, content)) {
        QMessageBox::critical(this, QStringLiteral("Error"),
                              QStringLiteral("Error saving: could not write %1").arg(m_txtPath));
        return false;
    }
    m_baseline = content;
    m_editor->document()->setModified(false);
    setUnsaved(false);
    emit saved(m_txtPath, m_origPath);
    return true;
}

bool TextPreviewPanel::confirmLeave()
{
    if (!m_unsaved)
        return true;
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("Unsaved Changes"));
    box.setText(QStringLiteral("Save the document before leaving?"));
    box.setIcon(QMessageBox::Question);
    QAbstractButton *yes = box.addButton(QMessageBox::Yes);
    QAbstractButton *no = box.addButton(QMessageBox::No);
    QPushButton *cancel = box.addButton(QMessageBox::Cancel);
    yes->setText(QStringLiteral("Yes"));
    no->setText(QStringLiteral("No"));
    cancel->setText(QStringLiteral("Cancel"));
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() == yes)
        return save();
    return box.clickedButton() == no;
}

void TextPreviewPanel::reloadHeaderFromFile()
{
    if (m_txtPath.isEmpty())
        return;
    const QString header = readFirstLine(m_txtPath);
    if (!isTxtHeaderLine(header))
        return;
    const QString previous = firstLine(m_baseline);
    if (header == previous)
        return;
    m_baseline.replace(0, previous.size(), header);

    // Die Zeile im Editor folgt der Datei nur, solange der Benutzer sie nicht selbst geändert hat.
    const QTextBlock first = m_editor->document()->firstBlock();
    if (first.text() == previous) {
        QTextCursor cursor(first);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cursor.insertText(header);
    } else {
        onTextChanged();
    }
}

void TextPreviewPanel::onTextChanged()
{
    m_markersDirty = true;
    setUnsaved(text() != m_baseline);
    if (!m_search->text().isEmpty())
        refreshHits(false);
}

void TextPreviewPanel::setUnsaved(bool unsaved)
{
    theme::setButtonRole(m_saveButton, unsaved ? theme::ButtonRole::Red : theme::ButtonRole::Neutral);
    if (m_unsaved == unsaved)
        return;
    m_unsaved = unsaved;
    emit unsavedChanged(unsaved);
}

void TextPreviewPanel::updateHistoryButtons()
{
    const bool undo = m_editor->document()->isUndoAvailable();
    const bool redo = m_editor->document()->isRedoAvailable();
    m_undoButton->setEnabled(undo);
    m_redoButton->setEnabled(redo);
    theme::setButtonRole(m_undoButton, undo ? theme::ButtonRole::Neutral : theme::ButtonRole::Inactive);
    theme::setButtonRole(m_redoButton, redo ? theme::ButtonRole::Neutral : theme::ButtonRole::Inactive);
}

// ---------------------------------------------------------------------------
// Suchen und Ersetzen
// ---------------------------------------------------------------------------

void TextPreviewPanel::resetSearchFields()
{
    {
        const QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    m_replace->clear();
    m_hits.clear();
    m_hit = -1;
    applyHitHighlights();
}

void TextPreviewPanel::refreshHits(bool jumpToFirst)
{
    const QString query = m_search->text();
    const int previous = m_hit;
    m_hits.clear();
    m_hit = -1;
    if (!query.isEmpty()) {
        const QString content = text();
        for (qsizetype at = content.indexOf(query, 0, Qt::CaseInsensitive); at >= 0;
             at = content.indexOf(query, at + query.size(), Qt::CaseInsensitive))
            m_hits.append({int(at), int(query.size())});
    }
    if (!m_hits.isEmpty())
        m_hit = jumpToFirst ? 0 : qBound(0, previous, int(m_hits.size()) - 1);
    applyHitHighlights();
    if (jumpToFirst && m_hit >= 0)
        revealCurrentHit();
}

void TextPreviewPanel::applyHitHighlights()
{
    // Treffer blau, der aktuelle gelb. Auf dem hellen Blatt wird das Blau aufgehellt, damit die
    // schwarze Schrift lesbar bleibt; das Gelb bleibt in beiden Schemata das kräftige Markergelb.
    const bool light = theme::isLight();
    QTextCharFormat all;
    QColor allColor(theme::kAccent);
    if (light)
        allColor = QColor::fromHsl(allColor.hslHue(), allColor.hslSaturation(), 190);
    all.setBackground(allColor);
    all.setForeground(Qt::black);
    QTextCharFormat current = all;
    current.setBackground(light ? QColor(0xf1, 0xc4, 0x0f) : QColor(theme::kYellow));

    QList<QTextEdit::ExtraSelection> selections;
    selections.reserve(m_hits.size());
    for (int i = 0; i < m_hits.size(); ++i) {
        QTextEdit::ExtraSelection selection;
        selection.cursor = QTextCursor(m_editor->document());
        selection.cursor.setPosition(m_hits.at(i).start);
        selection.cursor.setPosition(m_hits.at(i).start + m_hits.at(i).length, QTextCursor::KeepAnchor);
        selection.format = i == m_hit ? current : all;
        selections.append(selection);
    }
    m_editor->setExtraSelections(selections);
    m_hitLabel->setText(QStringLiteral("%1/%2").arg(m_hit + 1).arg(m_hits.size()));
}

void TextPreviewPanel::gotoHit(int step)
{
    if (m_hits.isEmpty())
        return;
    const int count = int(m_hits.size());
    m_hit = ((m_hit + step) % count + count) % count;
    applyHitHighlights();
    revealCurrentHit();
    m_search->setFocus(Qt::OtherFocusReason);
}

// Holt den aktuellen Treffer in die Mitte und zeigt rechts dessen Seite.
void TextPreviewPanel::revealCurrentHit()
{
    if (m_hit < 0 || m_hit >= m_hits.size())
        return;
    const Hit hit = m_hits.at(m_hit);
    const QScopedValueRollback<SyncSource> leading(m_syncSource, SyncSource::Text);
    QTextCursor cursor = m_editor->textCursor();
    cursor.setPosition(hit.start + hit.length);
    m_editor->setTextCursor(cursor);
    m_editor->centerCursor();
    if (!syncActive())
        return;
    const int page = pageOfBlock(cursor.blockNumber());
    if (page > 0)
        movePdfToPage(page);
    m_textPage = pageAtReadingLine();
}

void TextPreviewPanel::replaceHits()
{
    if (m_hits.isEmpty())
        return;
    const QString replacement = m_replace->text();
    const QList<Hit> hits = m_hits;

    // Von hinten nach vorn, damit die vorderen Positionen gültig bleiben; ein einziger Undo-Schritt.
    QTextCursor cursor(m_editor->document());
    cursor.beginEditBlock();
    for (auto it = hits.crbegin(); it != hits.crend(); ++it) {
        cursor.setPosition(it->start);
        cursor.setPosition(it->start + it->length, QTextCursor::KeepAnchor);
        if (cursor.selectedText() != replacement)
            cursor.insertText(replacement);
    }
    cursor.endEditBlock();

    cursor.setPosition(hits.first().start + int(replacement.size()));
    m_editor->setTextCursor(cursor);
    m_editor->setFocus();
    m_editor->ensureCursorVisible();
    refreshHits(true);
}

// ---------------------------------------------------------------------------
// Rechte Seite der geteilten Ansicht
// ---------------------------------------------------------------------------

void TextPreviewPanel::setSplitEnabled(bool enabled)
{
    if (m_splitEnabled == enabled)
        return;
    m_splitEnabled = enabled;
    updateSplitButton();
    updateSide();
    if (enabled)
        m_splitter->setSizes({10000, 10000});
    emit splitToggled(enabled);
}

void TextPreviewPanel::updateSplitButton()
{
    theme::setButtonRole(m_splitButton, m_splitEnabled ? theme::ButtonRole::Green : theme::ButtonRole::Neutral);
}

void TextPreviewPanel::updateSide()
{
    // Das Laden und Schließen bewegt die PDF-Ansicht; davon darf nichts auf den Text zurückwirken.
    const QScopedValueRollback<SyncSource> quiet(m_syncSource, SyncSource::Text);
    m_side->setVisible(m_splitEnabled);

    QString pdfPath;
    if (m_splitEnabled && !m_txtPath.isEmpty()) {
        pdfPath = existingPath({m_splitSource, m_origPath}, {"pdf"});
        if (pdfPath.isEmpty() && m_txtPath.endsWith(QLatin1String(".pdf.txt"), Qt::CaseInsensitive)
            && QFileInfo::exists(m_txtPath.chopped(4)))
            pdfPath = m_txtPath.chopped(4);
    }

    if (!pdfPath.isEmpty()) {
        if (m_sideMode != SideMode::Pdf || m_sidePath != pdfPath || !m_pdf->isLoaded()) {
            if (!m_pdf->load(pdfPath)) {
                m_sidePath.clear();
                setSideMode(SideMode::Placeholder, QStringLiteral("The PDF preview could not be loaded."));
                return;
            }
            m_sidePath = pdfPath;
            m_pdfPageWidth = 0;
            for (int i = 0; i < m_pdf->pageCount(); ++i)
                m_pdfPageWidth = qMax(m_pdfPageWidth, m_pdf->document()->pagePointSize(i).width());
            m_pdfAutoFit = true;
            setSideMode(SideMode::Pdf);
            applyPdfFit();
        }
        // Der Text kann schon weiter unten stehen (Split wieder eingeschaltet): die PDF zieht nach.
        m_textPage = pageAtReadingLine();
        if (syncActive() && m_textPage > 0)
            movePdfToPage(m_textPage);
        updatePageTab();
        return;
    }

    // Ohne PDF-Anzeige die Datei freigeben, damit sie umbenannt oder gelöscht werden kann.
    if (m_pdf->isLoaded())
        m_pdf->closeDocument();
    m_sidePath.clear();
    if (!m_splitEnabled)
        return;

    const QString imagePath = m_txtPath.isEmpty()
        ? QString()
        : existingPath({m_splitSource, m_origPath}, {"jpg", "jpeg", "png", "gif", "bmp", "webp"});
    QImage image;
    if (!imagePath.isEmpty()) {
        QImageReader reader(imagePath);
        reader.setAutoTransform(true);
        image = reader.read();
    }
    if (image.isNull()) {
        setSideMode(SideMode::Placeholder, kNoPreview);
        return;
    }
    static_cast<FitImageView *>(m_imageView)->setImage(image);
    m_sidePath = imagePath;
    setSideMode(SideMode::Image);
}

void TextPreviewPanel::setSideMode(SideMode mode, const QString &placeholder)
{
    m_sideMode = mode;
    if (mode == SideMode::Placeholder)
        m_placeholder->setText(placeholder);
    if (mode != SideMode::Image)
        static_cast<FitImageView *>(m_imageView)->setImage(QImage());
    m_sideStack->setCurrentWidget(mode == SideMode::Pdf ? static_cast<QWidget *>(m_pdf)
                                  : mode == SideMode::Image ? m_imageView : m_placeholder);
    m_pageTab->setVisible(mode == SideMode::Pdf);
    updatePageTab();
}

// Mehrseitige PDFs füllen die Breite, eine einzelne Seite wird ganz gezeigt.
void TextPreviewPanel::applyPdfFit()
{
    if (!m_pdfAutoFit || m_sideMode != SideMode::Pdf || !m_pdf->isLoaded())
        return;
    double zoom = 0;
    if (m_pdf->pageCount() == 1) {
        zoom = m_pdf->fitFactor(0);
    } else {
        const int width = m_pdf->maximumViewportSize().width() - m_pdf->verticalScrollBar()->sizeHint().width()
                          - 2 * kPdfMargin;
        if (width <= 0 || m_pdfPageWidth <= 0)
            return;
        zoom = width / (m_pdfPageWidth * m_pdf->logicalDpiY() / 72.0);
    }
    const QScopedValueRollback<bool> applying(m_applyingFit, true);
    const QScopedValueRollback<SyncSource> quiet(m_syncSource, SyncSource::Text);
    const int page = m_pdf->currentPage();
    m_pdf->setZoom(zoom);
    if (m_pdf->currentPage() != page)
        m_pdf->jumpToPage(page);
}

void TextPreviewPanel::updatePageTab()
{
    const bool known = m_sideMode == SideMode::Pdf && m_pdf->isLoaded();
    m_pageTab->setText(known ? QStringLiteral("Page: %1").arg(m_pdf->currentPage() + 1) : QStringLiteral("Page: -"));
    placePageTab();
}

void TextPreviewPanel::placePageTab()
{
    m_pageTab->move(qMax(0, (m_side->width() - m_pageTab->width()) / 2),
                    qMax(0, m_side->height() - m_pageTab->height()));
    m_pageTab->raise();
}

// ---------------------------------------------------------------------------
// Seitengleichlauf Text <-> PDF
//
// Regeln:
//  - Bewegt der Benutzer den Text, wird die Seite unter der Leselinie bestimmt; wechselt sie,
//    springt die PDF dorthin.
//  - Wechselt in der PDF die aktuelle Seite, rückt der Marker dieser Seite an den oberen Textrand.
//  - m_syncSource nennt die Seite, die gerade führt; die nachgeführte Seite löst nichts aus.
// ---------------------------------------------------------------------------

bool TextPreviewPanel::syncActive() const
{
    return m_splitEnabled && m_sideMode == SideMode::Pdf && m_pdf->isLoaded() && m_pdf->pageCount() > 1;
}

void TextPreviewPanel::ensureMarkers()
{
    if (!m_markersDirty)
        return;
    m_markersDirty = false;
    m_markers.clear();
    for (QTextBlock block = m_editor->document()->begin(); block.isValid(); block = block.next()) {
        const QString line = block.text();
        if (!line.contains(QLatin1Char('=')))
            continue;
        if (const auto page = strictScannedPageMarkerNumber(line)) {
            m_markers.append({block.blockNumber(), *page, true});
            continue;
        }
        // Marker, den die Texterkennung auf zwei Zeilen verteilt hat
        const QTextBlock next = block.next();
        if (next.isValid() && isMarkerFragment(line) && isMarkerFragment(next.text())) {
            if (const auto page = strictScannedPageMarkerNumber(line + QLatin1Char(' ') + next.text())) {
                m_markers.append({block.blockNumber(), *page, true});
                continue;
            }
        }
        if (const auto page = scannedPageMarkerNumber(line))
            m_markers.append({block.blockNumber(), *page, false});
    }
}

// Seite, zu der eine Textzeile gehört: der letzte Marker davor; vor dem ersten Marker die Seite davor.
int TextPreviewPanel::pageOfBlock(int blockNumber)
{
    ensureMarkers();
    if (m_markers.isEmpty())
        return 0;
    const auto after = std::upper_bound(m_markers.cbegin(), m_markers.cend(), blockNumber,
                                        [](int number, const Marker &m) { return number < m.block; });
    if (after == m_markers.cbegin())
        return qMax(1, m_markers.first().page - 1);
    return std::prev(after)->page;
}

int TextPreviewPanel::markerBlock(int page)
{
    ensureMarkers();
    for (const Marker &marker : std::as_const(m_markers)) {
        if (marker.strict && marker.page == page)
            return marker.block;
    }
    return -1;
}

// Die Leselinie wandert mit dem Rollbalken vom oberen zum unteren Rand des Sichtfensters.
// So gilt am Textanfang die oberste Zeile, und am Textende sind auch kurze letzte Seiten erreichbar.
int TextPreviewPanel::pageAtReadingLine()
{
    const QScrollBar *bar = m_editor->verticalScrollBar();
    const int range = bar->maximum() - bar->minimum();
    const double progress = range > 0 ? double(bar->value() - bar->minimum()) / range : 0.0;
    const int y = qRound(progress * qMax(0, m_editor->viewport()->height() - 1));
    return pageOfBlock(m_editor->cursorForPosition(QPoint(0, y)).blockNumber());
}

bool TextPreviewPanel::scrollTextToPage(int page)
{
    const int number = markerBlock(page);
    if (number < 0)
        return false;
    const QTextBlock block = m_editor->document()->findBlockByNumber(number);
    // Der senkrechte Rollbalken des Editors zählt in Zeilen.
    m_editor->verticalScrollBar()->setValue(block.firstLineNumber());
    m_editor->horizontalScrollBar()->setValue(0);
    return true;
}

void TextPreviewPanel::movePdfToPage(int page)
{
    const QScopedValueRollback<SyncSource> leading(m_syncSource, SyncSource::Text);
    const int index = qBound(0, page - 1, m_pdf->pageCount() - 1);
    if (m_pdf->currentPage() != index)
        m_pdf->jumpToPage(index);
}

void TextPreviewPanel::onTextScrolled()
{
    if (m_syncSource != SyncSource::None || !syncActive())
        return;
    const int page = pageAtReadingLine();
    if (page <= 0 || page == m_textPage)
        return;
    m_textPage = page;
    movePdfToPage(page);
}

void TextPreviewPanel::onPdfPageChanged()
{
    updatePageTab();
    if (m_syncSource != SyncSource::None || !syncActive())
        return;
    const QScopedValueRollback<SyncSource> leading(m_syncSource, SyncSource::Pdf);
    if (scrollTextToPage(m_pdf->currentPage() + 1))
        m_textPage = pageAtReadingLine();
}

} // namespace jv
