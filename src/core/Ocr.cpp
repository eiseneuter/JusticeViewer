#include "Ocr.h"

#include "Paths.h"
#include "TextFormat.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPdfDocument>
#include <QProcess>
#include <QThread>
#include <QtConcurrent>

namespace jv {

namespace {

bool hasSuffix(const QString &path, std::initializer_list<const char *> suffixes)
{
    const QString lower = path.toLower();
    for (const char *s : suffixes)
        if (lower.endsWith(QLatin1String(s)))
            return true;
    return false;
}

// Graustufen, Kontrast spreizen, schärfen – dieselbe Vorbereitung wie bisher.
QImage preprocess(const QImage &source)
{
    QImage gray = source.convertToFormat(QImage::Format_Grayscale8);
    const int w = gray.width(), h = gray.height();
    if (w < 3 || h < 3)
        return gray;
    int lo = 255, hi = 0;
    for (int y = 0; y < h; ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            lo = qMin<int>(lo, line[x]);
            hi = qMax<int>(hi, line[x]);
        }
    }
    if (hi > lo && (lo > 0 || hi < 255)) {
        uchar lut[256];
        for (int i = 0; i < 256; ++i)
            lut[i] = uchar(qBound(0, (i - lo) * 255 / (hi - lo), 255));
        for (int y = 0; y < h; ++y) {
            uchar *line = gray.scanLine(y);
            for (int x = 0; x < w; ++x)
                line[x] = lut[line[x]];
        }
    }
    QImage out = gray.copy();
    for (int y = 1; y < h - 1; ++y) {
        const uchar *a = gray.constScanLine(y - 1), *b = gray.constScanLine(y), *c = gray.constScanLine(y + 1);
        uchar *dst = out.scanLine(y);
        for (int x = 1; x < w - 1; ++x) {
            const int sum = 32 * b[x] - 2 * (a[x - 1] + a[x] + a[x + 1] + b[x - 1] + b[x + 1] + c[x - 1] + c[x] + c[x + 1]);
            dst[x] = uchar(qBound(0, sum / 16, 255));
        }
    }
    return out;
}

QProcessEnvironment ocrEnvironment(bool singleThread)
{
    QProcessEnvironment env = cleanExternalEnvironment();
    const QString bundled = resourcePath(QStringLiteral("tessdata"));
    if (!bundled.startsWith(QLatin1Char(':')) && QDir(bundled).exists())
        env.insert(QStringLiteral("TESSDATA_PREFIX"), bundled);
    if (singleThread)
        env.insert(QStringLiteral("OMP_THREAD_LIMIT"), QStringLiteral("1"));
    return env;
}

QImage renderPdfPage(QPdfDocument &doc, int page)
{
    const QSizeF pt = doc.pagePointSize(page);
    const QSize size((pt * (kScanDpi / 72.0)).toSize().expandedTo(QSize(1, 1)));
    const QImage rendered = doc.render(page, size);
    QImage out(size, QImage::Format_RGB32);
    out.fill(Qt::white);
    QPainter p(&out);
    p.drawImage(0, 0, rendered);
    return out;
}

QStringList ocrPages(QPdfDocument &doc, const QList<int> &pages, const std::atomic_bool *cancel, QString *error)
{
    QStringList texts;
    const int workers = qBound(1, QThread::idealThreadCount() / 2, 6);
    for (int start = 0; start < pages.size(); start += workers * 2) {
        if (cancel && cancel->load())
            break;
        QList<QImage> batch;
        for (int i = start; i < qMin<int>(pages.size(), start + workers * 2); ++i)
            batch << renderPdfPage(doc, pages.at(i));
        QThreadPool pool;
        pool.setMaxThreadCount(workers);
        QMutex mutex;
        const QStringList part = QtConcurrent::blockingMapped<QStringList>(&pool, batch, [&](const QImage &img) {
            QString err;
            const QString text = cleanOcrText(ocrImage(img, &err, workers > 1));
            if (!err.isEmpty() && error) {
                QMutexLocker lock(&mutex);
                if (error->isEmpty())
                    *error = err;
            }
            return text;
        });
        texts << part;
    }
    return texts;
}

} // namespace

bool isPdfPath(const QString &path) { return hasSuffix(path, {".pdf"}); }
bool isImportOcrImage(const QString &path) { return hasSuffix(path, {".jpg", ".jpeg", ".png", ".gif", ".bmp", ".webp"}); }
bool isScanImage(const QString &path) { return isImportOcrImage(path) || hasSuffix(path, {".tif", ".tiff"}); }

int pdfPageCount(const QString &path)
{
    QPdfDocument doc;
    if (doc.load(path) != QPdfDocument::Error::None)
        return 0;
    return doc.pageCount();
}

QStringList pdfTextLayer(const QString &path)
{
    QStringList pages;
    QPdfDocument doc;
    if (doc.load(path) != QPdfDocument::Error::None)
        return pages;
    for (int i = 0; i < doc.pageCount(); ++i)
        pages << normalizeEmbeddedPdfText(doc.getAllText(i).text());
    return pages;
}

QString ocrImage(const QImage &image, QString *error, bool singleThread)
{
    const QString exe = findExecutable(QStringLiteral("tesseract"));
    if (exe.isEmpty()) {
        if (error)
            *error = QStringLiteral("tesseract is not installed or it's not in your PATH.");
        return {};
    }
    QByteArray png;
    {
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        preprocess(image).save(&buffer, "PNG");
    }
    QProcess proc;
    proc.setProcessEnvironment(ocrEnvironment(singleThread));
    proc.start(exe, {QStringLiteral("stdin"), QStringLiteral("stdout"), QStringLiteral("-l"), kOcrLangs,
                     QStringLiteral("--dpi"), QString::number(kScanDpi)});
    if (!proc.waitForStarted(15000)) {
        if (error)
            *error = QStringLiteral("Could not start tesseract: %1").arg(proc.errorString());
        return {};
    }
    proc.write(png);
    proc.closeWriteChannel();
    if (!proc.waitForFinished(10 * 60 * 1000)) {
        proc.kill();
        if (error)
            *error = QStringLiteral("tesseract timed out.");
        return {};
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (error)
            *error = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        return {};
    }
    QString text = QString::fromUtf8(proc.readAllStandardOutput());
    text.remove(QChar(0x0c));
    return text;
}

ScanOutcome scanPdf(const QString &path, const std::atomic_bool *cancel)
{
    ScanOutcome out;
    QPdfDocument doc;
    if (doc.load(path) != QPdfDocument::Error::None) {
        out.error = QStringLiteral("Could not open PDF: %1").arg(QFileInfo(path).fileName());
        return out;
    }
    out.pageCount = doc.pageCount();
    QList<int> pages;
    for (int i = 0; i < out.pageCount; ++i)
        pages << i;
    QString ocrError;
    const QString ocrText = formatScannedPagesText(ocrPages(doc, pages, cancel, &ocrError));

    QStringList layer;
    bool anyLayer = false;
    for (int i = 0; i < out.pageCount; ++i) {
        layer << normalizeEmbeddedPdfText(doc.getAllText(i).text());
        anyLayer = anyLayer || !layer.last().trimmed().isEmpty();
    }
    const QString layerText = anyLayer ? formatScannedPagesText(layer) : QString();

    // Die Erkennung gewinnt nur, wenn sie deutlich mehr Text liefert als die eingebettete Textebene.
    out.text = ocrText.trimmed().size() > layerText.trimmed().size() * 1.5 ? ocrText : layerText;
    if (out.text.trimmed().isEmpty())
        out.text = ocrText;
    if (out.text.trimmed().isEmpty()) {
        out.error = ocrError.isEmpty() ? QStringLiteral("Both text layer and OCR failed to extract text.") : ocrError;
        return out;
    }
    out.ok = true;
    return out;
}

ScanOutcome scanPdfPages(const QString &path, const QList<int> &pages1Based, QMap<int, QString> *texts)
{
    ScanOutcome out;
    QPdfDocument doc;
    if (doc.load(path) != QPdfDocument::Error::None) {
        out.error = QStringLiteral("Could not open PDF: %1").arg(QFileInfo(path).fileName());
        return out;
    }
    out.pageCount = doc.pageCount();
    QList<int> pages;
    for (int p : pages1Based)
        if (p >= 1 && p <= out.pageCount)
            pages << p - 1;
    QString ocrError;
    const QStringList ocr = ocrPages(doc, pages, nullptr, &ocrError);
    for (int i = 0; i < pages.size() && i < ocr.size(); ++i) {
        const QString layer = normalizeEmbeddedPdfText(doc.getAllText(pages.at(i)).text());
        QString text = ocr.at(i).trimmed().size() > layer.trimmed().size() * 1.5 ? ocr.at(i) : layer;
        if (text.trimmed().isEmpty())
            text = ocr.at(i);
        texts->insert(pages.at(i) + 1, text);
    }
    out.ok = ocrError.isEmpty() || !texts->isEmpty();
    out.error = ocrError;
    return out;
}

ScanOutcome scanImageFile(const QString &path)
{
    ScanOutcome out;
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    if (image.isNull()) {
        out.error = QStringLiteral("Could not read image: %1").arg(reader.errorString());
        return out;
    }
    out.pageCount = 1;
    QString error;
    out.text = cleanOcrText(ocrImage(image, &error));
    out.ok = error.isEmpty();
    out.error = error;
    return out;
}

// ------------------------------------------------------------------ Import --

ImportWorker::ImportWorker(QList<ImportTask> plan, QString docDir, QMap<QString, QStringList> tagsBySource,
                           QMap<QString, QString> textBySource, bool autoScan)
    : m_plan(std::move(plan)), m_docDir(std::move(docDir)), m_tagsBySource(std::move(tagsBySource)),
      m_textBySource(std::move(textBySource)), m_autoScan(autoScan)
{
}

static bool copyKeepingTimes(const QString &source, const QString &target, QString *error)
{
    if (QFileInfo(source).absoluteFilePath() == QFileInfo(target).absoluteFilePath())
        return true;
    if (QFile::exists(target) && !QFile::remove(target)) {
        *error = QStringLiteral("Could not replace %1").arg(QFileInfo(target).fileName());
        return false;
    }
    QFile in(source);
    if (!in.copy(target)) {
        *error = in.errorString();
        return false;
    }
    QFile out(target);
    if (out.open(QIODevice::ReadWrite)) {
        out.setFileTime(QFileInfo(source).lastModified(), QFileDevice::FileModificationTime);
        out.close();
    }
    out.setPermissions(out.permissions() | QFileDevice::WriteOwner | QFileDevice::ReadOwner);
    return true;
}

void ImportWorker::run()
{
    const QString nbsp2 = QString(2, QChar(0x00A0));
    const int total = m_plan.size();
    for (int i = 0; i < total; ++i) {
        if (m_cancelled)
            break;
        const ImportTask &task = m_plan.at(i);
        const int percent = int(double(i + 1) / total * 100.0);
        const QString fileName = QFileInfo(task.source).fileName();
        if (task.action == ImportTask::Skip) {
            emit progress(percent, nbsp2 + QStringLiteral("Skipping: ") + fileName);
            continue;
        }
        emit progress(percent, nbsp2 + QStringLiteral("Importing: ") + fileName);

        QString error;
        if (task.action == ImportTask::Overwrite) {
            for (const QString &old : task.oldFiles) {
                for (const QString &txt : existingAssociatedTxtPaths(old))
                    QFile::moveToTrash(txt);
                if (QFile::exists(old))
                    QFile::moveToTrash(old);
            }
        }
        const QString target = QDir(m_docDir).filePath(fileName);
        if (copyKeepingTimes(task.source, target, &error)) {
            const QString sourceKey = QFileInfo(task.source).absoluteFilePath();
            const bool hasText = m_textBySource.contains(sourceKey);
            QString text;
            int pageCount = 0;
            if (hasText) {
                emit progress(percent, nbsp2 + QStringLiteral("Scanning: ") + fileName);
                text = m_textBySource.value(sourceKey);
                if (isPdfPath(task.source))
                    pageCount = pdfPageCount(task.source);
                else if (isImportOcrImage(task.source))
                    pageCount = 1;
            } else if (m_autoScan && isPdfPath(task.source)) {
                emit progress(percent, nbsp2 + QStringLiteral("Scanning: ") + fileName);
                const ScanOutcome scan = scanPdf(task.source, &m_cancelled);
                if (!scan.ok)
                    error = scan.error;
                text = scan.text;
                pageCount = scan.pageCount;
            } else if (m_autoScan && isImportOcrImage(task.source)) {
                emit progress(percent, nbsp2 + QStringLiteral("Scanning: ") + fileName);
                const ScanOutcome scan = scanImageFile(task.source);
                if (!scan.ok)
                    error = scan.error;
                text = scan.text;
                pageCount = scan.pageCount;
            }
            // Eine .txt ist ihr eigener Text: kein Begleittext "x.txt.txt", der sonst als zweites Dokument auftauchte.
            const bool isPlainTxt = fileName.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive);
            if (error.isEmpty() && (hasText || m_autoScan) && !isPlainTxt) {
                QStringList tags;
                for (const QString &tag : m_tagsBySource.value(sourceKey, {kUntagged}))
                    if (!tag.trimmed().isEmpty())
                        tags << tag.trimmed();
                if (!tags.contains(kUntagged))
                    tags << kUntagged;
                if (!writeTextFile(target + QStringLiteral(".txt"), buildTxtDocumentContent(pageCount, tags, text, true)))
                    error = QStringLiteral("Could not write text file.");
            }
        }
        if (!error.isEmpty()) {
            emit progress(percent, QStringLiteral("Error importing %1: %2").arg(fileName, error));
            QThread::sleep(2);
        }
    }
    if (m_cancelled)
        emit finished(false, QStringLiteral("Import cancelled."));
    else
        emit finished(true, QStringLiteral("Import complete!"));
}

// ------------------------------------------------------------------- Rescan --

RescanWorker::RescanWorker(QString origPath, QString txtPath, QStringList existingTags, QList<int> pages)
    : m_origPath(std::move(origPath)), m_txtPath(std::move(txtPath)), m_pages(std::move(pages))
{
    for (const QString &tag : existingTags)
        if (!tag.trimmed().isEmpty())
            m_tags << tag;
}

void RescanWorker::run()
{
    QString text;
    int pageCount = 0;
    if (isPdfPath(m_origPath)) {
        if (!m_pages.isEmpty() && QFile::exists(m_txtPath)) {
            QMap<int, QString> fresh;
            const ScanOutcome scan = scanPdfPages(m_origPath, m_pages, &fresh);
            if (!scan.ok) {
                emit finished(false, QStringLiteral("An error occurred during scan: ") + scan.error);
                return;
            }
            pageCount = scan.pageCount;
            QStringList pageTexts = parseScannedPageTexts(readTextFile(m_txtPath), pageCount);
            while (pageTexts.size() < pageCount)
                pageTexts << QString();
            for (auto it = fresh.cbegin(); it != fresh.cend(); ++it)
                pageTexts[it.key() - 1] = it.value();
            text = formatScannedPagesText(pageTexts);
        } else {
            const ScanOutcome scan = scanPdf(m_origPath);
            if (!scan.ok) {
                emit finished(false, QStringLiteral("An error occurred during scan: ") + scan.error);
                return;
            }
            text = scan.text;
            pageCount = scan.pageCount;
        }
    } else if (isScanImage(m_origPath)) {
        const ScanOutcome scan = scanImageFile(m_origPath);
        if (!scan.ok) {
            emit finished(false, QStringLiteral("An error occurred during scan: ") + scan.error);
            return;
        }
        text = scan.text;
        pageCount = 1;
    } else {
        emit finished(false, QStringLiteral("Unsupported file type for scan: ") + QFileInfo(m_origPath).fileName());
        return;
    }
    if (!writeTextFile(m_txtPath, buildTxtDocumentContent(pageCount, m_tags, text))) {
        emit finished(false, QStringLiteral("An error occurred during scan: could not write text file."));
        return;
    }
    emit finished(true, QStringLiteral("Scan complete!"));
}

} // namespace jv
