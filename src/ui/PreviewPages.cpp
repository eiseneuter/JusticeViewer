#include "PreviewPages.h"

#include "Theme.h"
#include "Widgets.h"

#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>

namespace jv {

QPixmap loadPreviewPixmap(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    return image.isNull() ? QPixmap(path) : QPixmap::fromImage(image);
}

// ------------------------------------------------------------------ AboutPage --

namespace {

QString hotkeysHtml()
{
    static const QList<QPair<QString, QString>> rows{
        {QStringLiteral("F1"), QStringLiteral("About")},
        {QStringLiteral("F2"), QStringLiteral("Rename file")},
        {QStringLiteral("F3"), QStringLiteral("Text / Preview switch")},
        {QStringLiteral("F4"), QStringLiteral("Open / close Preview")},
        {QStringLiteral("F5"), QStringLiteral("Refresh file list")},
        {QStringLiteral("F6"), QStringLiteral("Scan / Re-scan")},
        {QStringLiteral("F7"), QStringLiteral("Set issue date")},
        {QStringLiteral("Del"), QStringLiteral("Delete file")},
        {QStringLiteral("Ctrl+F"), QStringLiteral("Search")},
        {QStringLiteral("Enter"), QStringLiteral("Pin search results")},
        {QStringLiteral("Ctrl+Backspace"), QStringLiteral("Delete Pin/\"tags\" in search box")},
        {QStringLiteral("Ctrl+P"), QStringLiteral("Print")},
        {QStringLiteral("Ctrl+Shift+P"), QStringLiteral("Quick Print")},
        {QStringLiteral("Ctrl+Shift+R"), QStringLiteral("Remove all tags")},
        {QStringLiteral("Ctrl+Shift+E"), QStringLiteral("Quick Export")},
        {QStringLiteral("Ctrl+1-5"), QStringLiteral("Send file(s) to Tab")},
        {QStringLiteral("Ctrl+T"), QStringLiteral("Add new tag")},
        {QStringLiteral("Ctrl+D"), QStringLiteral("Open database")},
        {QStringLiteral("Ctrl+E"), QStringLiteral("Open export")},
    };
    QString html = QStringLiteral(
        "<div style='color: %1; font-size: 14px; line-height: 1.4; text-align: left;'>"
        "<div style='font-weight: bold; margin-bottom: 10px;'>Hotkeys</div>"
        "<table style='border-collapse: collapse; width: 100%;'>").arg(theme::kText);
    for (const auto &[key, label] : rows) {
        html += QStringLiteral(
                    "<tr><td style='padding: 2px 12px 2px 0; color: %3; white-space: nowrap; vertical-align: top;'><b>%1</b></td>"
                    "<td style='padding: 2px 0; color: %4; vertical-align: top;'>%2</td></tr>")
                    .arg(key, label.toHtmlEscaped(), theme::kHotkey, theme::kText);
    }
    return html + QStringLiteral("</table></div>");
}

const char *kAboutHtml = R"HTML(
<div style="color: @TEXT@; font-size: 14px; line-height: 1; text-align: left;">
<p style="margin: 0 0 12px 0; line-height: 1;">JusticeViewer was created by Tobi/Eisen in March 2026 - a challenging time for my family. I vibe-coded this tool to support my partner in her ongoing legal struggle, enabling her to organize extensive paperwork more efficiently.</p>
<p>For the best experience, name your files using the format <b>&quot;YY-MM-DD filename.pdf&quot;</b>. This part of the filename is automatically recognized as the document's issue date.</p>
<p>How it works:<br>
JusticeViewer uses a local folder as database for your documents (PDFs, images and other files). Scannable file types are scanned to generate a corresponding txt-file with text content of that file. This allows for lightning-fast content-based searches across your entire library. Each document is being scanned twice to catch all content. Be patient.</p>
<p>Tips:<br>
- Import: Drop your files on the JusticeViewer file list<br>
- Export: export in 'Collector' / right mouse click or drop files directly into your system folders, messenger apps or prompt boxes<br>
- Switch databases with the Set DB button's dropdown list<br>
- Use the power of smart search filters: combine multi-levelled search-strings ('Pin results') with inclusive or exclusive tags<br>
- Tag buttons: add, remove and rename tags globally in their drop-down menus. Add as many as you want and drag them in desired postions<br>
- Drag your files on the tabs to activate the according Tab-Tools. Those can also be used for documents from outside of the database and be dragged in preferred order.<br>
- Context menus: right click column header for additional columns and file list entries to perform instant actions on single or multiple files<br>
- Tag your documents individually (above preview) or in a batch (right click &gt; Tags)<br>
- Drag entries up and down in Merger and Printer to bring them in the desired position<br>
- Select individual pages at their thumbnails to split those into a new file<br>
- Undo multiple steps at once in the Undo-list</p>
<p><b>WARNING</b>: always use a new (emtpy) folder as database! JusticeViewer duplicates<br>
your original files to leave originals untouched. Keep your Export folder clean to avoid confusion.</p>
<p>Please let me know of bugs, you encounter.</p>
<p>Contact:<br>
<a style="color: @LINK@;" href='mailto:rostrausch@gmail.com'>rostrausch@gmail.com</a><br>
<a style="color: @LINK@;" href='https://eisenvibe.vercel.app'>https://eisenvibe.vercel.app</a></p>
</div>
)HTML";

} // namespace

AboutPage::AboutPage(QWidget *parent) : QWidget(parent)
{
    auto *pageLayout = new QVBoxLayout(this);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget;
    content->setStyleSheet(QStringLiteral("background: transparent;"));
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(24, 24, 24, 24);
    contentLayout->addStretch();
    auto *row = new QHBoxLayout;
    row->setSpacing(0);
    row->addStretch();
    const QString style = QStringLiteral("background: transparent; color: %1; font-size: 14px;").arg(theme::kText);
    auto *about = new QLabel;
    about->setTextFormat(Qt::RichText);
    about->setOpenExternalLinks(true);
    about->setWordWrap(true);
    about->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    about->setStyleSheet(style);
    about->setMaximumWidth(900);
    // Farben des Schemas einsetzen (Verweise im hellen Schema dunkler, damit sie lesbar bleiben).
    about->setText(QString::fromUtf8(kAboutHtml)
                       .replace(QLatin1String("@TEXT@"), theme::kText)
                       .replace(QLatin1String("@LINK@"), theme::isLight() ? theme::kFocusRing : theme::kAccent));
    row->addWidget(about);
    row->addSpacing(30);
    auto *hotkeys = new QLabel;
    hotkeys->setTextFormat(Qt::RichText);
    hotkeys->setWordWrap(true);
    hotkeys->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    hotkeys->setStyleSheet(style);
    hotkeys->setMaximumWidth(360);
    hotkeys->setText(hotkeysHtml());
    row->addWidget(hotkeys);
    row->addStretch();
    contentLayout->addLayout(row);
    contentLayout->addStretch();
    scroll->setWidget(content);
    pageLayout->addWidget(scroll);
}

// ----------------------------------------------------------- ImagePreviewPage --

ImagePreviewPage::ImagePreviewPage(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_scroll = new QScrollArea;
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    // Durchscheinend, damit das Bild auf der Fläche liegt, die die Vorschau umgibt.
    m_scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    m_scroll->viewport()->setStyleSheet(QStringLiteral("background: transparent;"));
    m_label = new ScaledImageLabel;
    m_label->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    m_scroll->setWidget(m_label);
    layout->addWidget(m_scroll);

    auto *controls = new QHBoxLayout;
    controls->addStretch();
    m_slider = new QSlider(Qt::Horizontal);
    m_slider->setRange(0, 20);
    m_slider->setSingleStep(1);
    m_slider->setPageStep(1);
    m_slider->setFixedWidth(350);
    m_slider->setStyleSheet(QStringLiteral(
        "QSlider::groove:horizontal { height: 6px; background: %1; border: none; border-radius: 3px; }"
        "QSlider::sub-page:horizontal { background: %2; border-radius: 3px; }"
        "QSlider::add-page:horizontal { background: %1; border-radius: 3px; }"
        "QSlider::handle:horizontal { background: %3; border: none; width: 16px; margin: -5px 0; border-radius: 8px; }"
        "QSlider::handle:horizontal:hover { background: %4; }")
                                .arg(theme::kBorder, theme::kAccent, theme::kText, theme::isLight() ? theme::kAccent : QStringLiteral("#ffffff")));
    connect(m_slider, &QSlider::valueChanged, this, &ImagePreviewPage::applyZoom);
    controls->addWidget(m_slider);
    controls->addStretch();
    layout->addLayout(controls);
}

void ImagePreviewPage::showImage(const QString &path)
{
    m_label->setPixmap(loadPreviewPixmap(path));
    m_slider->setValue(0);
    applyZoom(0);
}

void ImagePreviewPage::clear() { m_label->setPixmap(QPixmap()); }

void ImagePreviewPage::applyZoom(int sliderValue)
{
    const double factor = 1.0 + (sliderValue / 20.0) * 1.5;
    m_label->setScaleFactor(factor);
    m_scroll->setWidgetResizable(factor == 1.0);
    m_label->updateScaled();
}

// ---------------------------------------------------------------- MessagePage --

MessagePage::MessagePage(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    m_label = new QLabel;
    m_label->setAlignment(Qt::AlignCenter);
    m_label->setWordWrap(true);
    m_label->setStyleSheet(QStringLiteral("color: %1; font-size: 15px;").arg(theme::kMuted));
    layout->addWidget(m_label);
}

void MessagePage::setMessage(const QString &text) { m_label->setText(text); }

} // namespace jv
