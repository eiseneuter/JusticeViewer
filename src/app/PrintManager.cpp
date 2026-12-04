// Druckwarteschlange: ein Auftrag nach dem anderen. Die Art des Drucks (Text,
// Bild, PDF, erst umwandeln) ergibt sich aus der Datei, nicht aus der Ansicht.
//
// Testhilfe: Ist die Umgebungsvariable JV_PRINT_TO_FILE=<pfad.pdf> gesetzt,
// drucken stille Aufträge (ohne Dialog) in diese PDF-Datei statt auf den
// Standarddrucker. Die Variable wird bei jedem Auftrag neu gelesen. Im normalen
// Betrieb ist sie nicht gesetzt und hat keine Wirkung.
#include "app/PrintManager.h"

#include "core/PdfTools.h"
#include "core/TextFormat.h"

#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QLineEdit>
#include <QPainter>
#include <QPdfDocument>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QPrinterInfo>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <memory>

namespace jv {

namespace {

const int kMaxRasterSide = 6000;   // längste Seite eines gerenderten PDF-Bildes in Pixeln

enum class Mode { Text, Image, Pdf };
enum class Setup { Ok, Failed, Cancelled, Gone };   // Gone: inzwischen heruntergefahren oder zerstört

bool isViewableImage(const QString &suffix)
{
    static const QStringList kSuffixes{QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"),
                                       QStringLiteral("gif"), QStringLiteral("bmp"),  QStringLiteral("webp")};
    return kSuffixes.contains(suffix);
}

QString printErrorTitle()
{
    return QStringLiteral("Print Error");
}

QString printErrorText(const QString &reason)
{
    return QStringLiteral("An error occurred during printing:\n%1").arg(reason);
}

QString loadErrorText(const QString &path)
{
    return QStringLiteral("Could not load document for printing:\n%1").arg(path);
}

// Ein laufender Auftrag mit allem, was er an Betriebsmitteln hält.
struct Job {
    PrintRequest request;
    Mode mode = Mode::Pdf;
    QString text;                              // Mode::Text
    QString pdfPath;                           // Mode::Pdf (Original oder umgewandelte Datei)
    std::unique_ptr<QTemporaryDir> tempDir;    // für die Umwandlung
    std::unique_ptr<QPdfDocument> document;
    std::unique_ptr<QPrinter> printer;
    QPainter painter;
    int pageCount = 0;
    int firstPage = 0;                         // 0-basiert
    int lastPage = -1;
    int nextPage = 0;

    ~Job() { release(); }

    // Reihenfolge ist wichtig: erst der Painter, dann Drucker und Dokument.
    void release(bool abortPrinter = false)
    {
        if (painter.isActive()) {
            if (abortPrinter && printer)
                printer->abort();
            painter.end();
        }
        if (document) {
            document->close();
            document.reset();
        }
        printer.reset();
        tempDir.reset();
    }
};

} // namespace

class PrintManager::Private
{
public:
    PrintManager *q = nullptr;
    QPointer<QWidget> dialogParent;
    std::function<QString()> exportDir;

    QList<PrintRequest> queue;
    std::shared_ptr<Job> active;
    bool scheduled = false;
    QPointer<QPrintDialog> dialog;
    QString lastPrintDir;      // gilt nur für diese Sitzung

    void schedule();
    void processNext();
    void runJob(const std::shared_ptr<Job> &job);
    bool prepare(Job &job, QString *error);
    Setup setupPrinter(const std::shared_ptr<Job> &job, QString *error);
    QString defaultOutputFile(const QString &path) const;
    bool printText(Job &job, QString *error);
    bool printImage(Job &job, QString *error);
    void startPdf(const std::shared_ptr<Job> &job);
    void printNextPdfPage(const std::shared_ptr<Job> &job);
    void finish(const std::shared_ptr<Job> &job, bool success, const QString &errorText = QString());
};

void PrintManager::Private::schedule()
{
    if (scheduled)
        return;
    scheduled = true;
    QTimer::singleShot(0, q, [this] { processNext(); });
}

void PrintManager::Private::processNext()
{
    scheduled = false;
    if (active || queue.isEmpty())
        return;
    auto job = std::make_shared<Job>();
    job->request = queue.takeFirst();
    active = job;

    QPointer<PrintManager> guard(q);
    emit q->jobStarted(job->request.path, job->request.queuePath);
    if (!guard || active != job)
        return;
    runJob(job);
}

// Art des Drucks bestimmen und die Vorlage laden. false mit leerem *error
// heißt: still scheitern.
bool PrintManager::Private::prepare(Job &job, QString *error)
{
    const QString path = job.request.path;
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isFile())
        return false;

    const QString suffix = info.suffix().toLower();
    if (job.request.useText) {
        job.mode = Mode::Text;
        job.text = job.request.text;
        return true;
    }
    if (isViewableImage(suffix)) {
        job.mode = Mode::Image;
        return true;
    }
    if (suffix == QLatin1String("txt")) {
        bool ok = false;
        job.mode = Mode::Text;
        job.text = readTextFile(path, &ok);
        if (!ok)
            *error = loadErrorText(path);
        return ok;
    }

    job.mode = Mode::Pdf;
    job.pdfPath = path;
    if (suffix != QLatin1String("pdf")) {
        if (!pdftools::isPdfConvertible(path)) {
            *error = loadErrorText(path);
            return false;
        }
        // Umwandlung erst hier im Auftrag: ein Fehler betrifft nur diesen einen.
        job.tempDir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/justiceviewer_print_XXXXXX"));
        if (!job.tempDir->isValid()) {
            *error = printErrorText(job.tempDir->errorString());
            return false;
        }
        job.pdfPath = job.tempDir->filePath(info.completeBaseName() + QStringLiteral(".pdf"));
        QString reason;
        if (!pdftools::convertToPdf(path, job.pdfPath, &reason)) {
            *error = printErrorText(reason);
            return false;
        }
    }

    job.document = std::make_unique<QPdfDocument>();
    const QPdfDocument::Error loadError = job.document->load(job.pdfPath);
    job.pageCount = loadError == QPdfDocument::Error::None ? job.document->pageCount() : 0;
    if (job.pageCount <= 0) {
        *error = loadErrorText(path);
        return false;
    }
    job.firstPage = 0;
    job.lastPage = job.pageCount - 1;
    return true;
}

QString PrintManager::Private::defaultOutputFile(const QString &path) const
{
    QString base;
    if (!lastPrintDir.isEmpty() && QDir(lastPrintDir).exists()) {
        base = lastPrintDir;
    } else if (exportDir) {
        base = exportDir();
        if (!base.isEmpty())
            QDir().mkpath(base);
    }
    if (base.isEmpty())
        return {};
    return QDir(base).filePath(QFileInfo(path).completeBaseName() + QStringLiteral(".pdf"));
}

// Drucker anlegen und – außer bei stillen Aufträgen – den Druckdialog zeigen.
Setup PrintManager::Private::setupPrinter(const std::shared_ptr<Job> &job, QString *error)
{
    job->printer = std::make_unique<QPrinter>(QPrinter::HighResolution);
    QPrinter *printer = job->printer.get();
    const QPrinterInfo defaultPrinter = QPrinterInfo::defaultPrinter();
    if (!defaultPrinter.isNull())
        printer->setPrinterName(defaultPrinter.printerName());
    printer->setDocName(QFileInfo(job->request.path).fileName());

    if (job->request.silent) {
        const QString testTarget = qEnvironmentVariable("JV_PRINT_TO_FILE");   // Testhilfe, siehe oben
        if (!testTarget.isEmpty()) {
            printer->setOutputFormat(QPrinter::PdfFormat);
            printer->setOutputFileName(testTarget);
        } else if (defaultPrinter.isNull()) {
            *error = QStringLiteral("No default printer is available.");
            return Setup::Failed;
        }
        return Setup::Ok;
    }

    const bool isPdf = job->mode == Mode::Pdf;
    const int maxPage = isPdf ? job->pageCount : 1;

    auto *dlg = new QPrintDialog(printer, dialogParent);
    dialog = dlg;
    dlg->setOptions(QAbstractPrintDialog::PrintPageRange | QAbstractPrintDialog::PrintToFile
                    | QAbstractPrintDialog::PrintCollateCopies | QAbstractPrintDialog::PrintShowPageSize);
    dlg->setMinMax(1, maxPage);
    dlg->setFromTo(1, maxPage);
    if (isPdf)
        dlg->setPrintRange(QAbstractPrintDialog::PageRange);

    // Vorschlag für "In Datei drucken": Qts eigener Dialog (Linux) hat dafür das
    // Feld "filename". Es wird nur vorbelegt – das Ziel "Datei" wird damit nicht
    // vorgewählt (setOutputFileName würde genau das erzwingen). Gibt es das Feld
    // nicht (native Dialoge unter Windows/macOS), entfällt der Vorschlag.
    if (auto *fileField = dlg->findChild<QLineEdit *>(QStringLiteral("filename"))) {
        const QString suggestion = defaultOutputFile(job->request.path);
        if (!suggestion.isEmpty())
            fileField->setText(QDir::toNativeSeparators(suggestion));
    }

    QPointer<PrintManager> guard(q);
    QPointer<QPrintDialog> dlgGuard(dlg);
    const int result = dlg->exec();
    if (dlgGuard)
        delete dlgGuard.data();
    if (!guard)
        return Setup::Gone;   // keine Mitglieder mehr anfassen
    if (active != job)
        return Setup::Gone;
    if (result != QDialog::Accepted)
        return Setup::Cancelled;

    const QString outputFile = printer->outputFileName();
    if (!outputFile.isEmpty())
        lastPrintDir = QFileInfo(outputFile).absolutePath();

    if (isPdf && printer->printRange() == QPrinter::PageRange) {
        const int from = printer->fromPage();
        const int to = printer->toPage();
        if (from > 0 && to >= from) {
            job->firstPage = std::min(from, job->pageCount) - 1;
            job->lastPage = std::min(to, job->pageCount) - 1;
        }
    }
    return Setup::Ok;
}

void PrintManager::Private::runJob(const std::shared_ptr<Job> &job)
{
    QString error;
    if (!prepare(*job, &error)) {
        finish(job, false, error);
        return;
    }

    switch (setupPrinter(job, &error)) {
    case Setup::Ok:
        break;
    case Setup::Gone:
        return;
    case Setup::Cancelled:
        finish(job, false);
        return;
    case Setup::Failed:
        finish(job, false, error);
        return;
    }

    switch (job->mode) {
    case Mode::Text: {
        const bool ok = printText(*job, &error);
        finish(job, ok, error);
        break;
    }
    case Mode::Image: {
        const bool ok = printImage(*job, &error);
        finish(job, ok, error);
        break;
    }
    case Mode::Pdf:
        startPdf(job);
        break;
    }
}

bool PrintManager::Private::printText(Job &job, QString *)
{
    QTextDocument document;
    document.setPlainText(job.text);
    document.print(job.printer.get());
    return true;
}

bool PrintManager::Private::printImage(Job &job, QString *error)
{
    QImageReader reader(job.request.path);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    if (image.isNull()) {
        *error = loadErrorText(job.request.path);
        return false;
    }
    if (!job.painter.begin(job.printer.get())) {
        *error = printErrorText(QStringLiteral("Could not initialize printer painter."));
        return false;
    }
    // In den druckbaren Bereich einpassen, Seitenverhältnis erhalten, oben links.
    const QSize area = job.painter.viewport().size();
    const QSize fitted = image.size().scaled(area, Qt::KeepAspectRatio);
    job.painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    job.painter.drawImage(QRect(QPoint(0, 0), fitted), image);
    job.painter.end();
    return true;
}

void PrintManager::Private::startPdf(const std::shared_ptr<Job> &job)
{
    if (!job->painter.begin(job->printer.get())) {
        finish(job, false, printErrorText(QStringLiteral("Could not initialize printer painter.")));
        return;
    }
    job->painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    job->nextPage = job->firstPage;
    QTimer::singleShot(0, q, [this, job] { printNextPdfPage(job); });
}

// Eine Seite je Durchlauf der Ereignisschleife, damit die Oberfläche bedienbar bleibt.
void PrintManager::Private::printNextPdfPage(const std::shared_ptr<Job> &job)
{
    if (active != job)
        return;   // abgebrochen
    const int page = job->nextPage;
    if (page > job->lastPage) {
        job->painter.end();
        finish(job, true);
        return;
    }

    if (page != job->firstPage && !job->printer->newPage()) {
        finish(job, false, printErrorText(QStringLiteral("Could not start page %1.").arg(page + 1)));
        return;
    }

    // Erst die eingepasste Größe berechnen, dann genau so rendern – sonst würde
    // eine Seite mit anderem Seitenverhältnis als das Papier verzerrt.
    const QRectF pageRect = job->printer->pageRect(QPrinter::DevicePixel);
    const QSizeF area(std::max<qreal>(1.0, pageRect.width()), std::max<qreal>(1.0, pageRect.height()));
    QSizeF pointSize = job->document->pagePointSize(page);
    if (pointSize.isEmpty())
        pointSize = area;
    const QSizeF fitted = pointSize.scaled(area, Qt::KeepAspectRatio);

    QSizeF raster = fitted;
    const qreal longest = std::max(raster.width(), raster.height());
    if (longest > kMaxRasterSide)
        raster *= kMaxRasterSide / longest;
    const QSize renderSize(std::max(1, qRound(raster.width())), std::max(1, qRound(raster.height())));

    const QImage rendered = job->document->render(page, renderSize);
    if (rendered.isNull()) {
        finish(job, false, printErrorText(QStringLiteral("Could not render PDF page %1.").arg(page + 1)));
        return;
    }

    // Auf Weiß legen: das gerenderte Bild ist dort durchsichtig, wo die Seite leer ist.
    QImage sheet(rendered.size(), QImage::Format_RGB32);
    sheet.fill(Qt::white);
    {
        QPainter compose(&sheet);
        compose.drawImage(0, 0, rendered);
    }

    // Der Ursprung des Painters ist die linke obere Ecke des druckbaren Bereichs.
    const QRectF target((area.width() - fitted.width()) / 2.0, (area.height() - fitted.height()) / 2.0,
                        fitted.width(), fitted.height());
    job->painter.drawImage(target, sheet);

    job->nextPage = page + 1;
    QTimer::singleShot(0, q, [this, job] { printNextPdfPage(job); });
}

void PrintManager::Private::finish(const std::shared_ptr<Job> &job, bool success, const QString &errorText)
{
    if (active != job)
        return;
    const PrintRequest request = job->request;
    job->release();

    // Die Meldung zuerst: solange ein Hinweisfenster offen ist, gilt der Auftrag
    // noch als laufend, damit nicht darüber schon der nächste Dialog aufgeht.
    QPointer<PrintManager> guard(q);
    if (!errorText.isEmpty()) {
        emit q->errorOccurred(printErrorTitle(), errorText);
        if (!guard || active != job)
            return;
    }
    active.reset();
    emit q->jobFinished(request.path, request.queuePath, success);
    if (!guard)
        return;
    if (active || scheduled)
        return;
    if (!queue.isEmpty())
        schedule();
    else
        emit q->allJobsFinished();
}

// ---------------------------------------------------------------------------

PrintManager::PrintManager(QWidget *dialogParent, std::function<QString()> exportDir, QObject *parent)
    : QObject(parent)
    , d(new Private)
{
    d->q = this;
    d->dialogParent = dialogParent;
    d->exportDir = std::move(exportDir);
}

PrintManager::~PrintManager()
{
    shutdown();
    delete d;
}

void PrintManager::enqueue(const PrintRequest &request)
{
    d->queue.append(request);
    if (!d->active)
        d->schedule();
}

bool PrintManager::isBusy() const
{
    return d->active || !d->queue.isEmpty();
}

bool PrintManager::hasQueueJobs() const
{
    if (d->active && !d->active->request.queuePath.isEmpty())
        return true;
    return std::any_of(d->queue.cbegin(), d->queue.cend(),
                       [](const PrintRequest &r) { return !r.queuePath.isEmpty(); });
}

void PrintManager::shutdown()
{
    d->queue.clear();
    // Ist gerade der Druckdialog offen, hält dessen Aufrufer den Auftrag noch und
    // gibt ihn frei, sobald der Dialog zurückkehrt (der Dialog kennt den Drucker).
    const std::shared_ptr<Job> job = d->active;
    d->active.reset();
    if (d->dialog)
        d->dialog->reject();
    else if (job)
        job->release(true);
}

} // namespace jv
