#include "PdfTools.h"

#include "Paths.h"
#include "TextFormat.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextDocument>

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFWriter.hh>

#include <memory>
#include <vector>

namespace jv::pdftools {

namespace {

void setError(QString *error, const QString &text)
{
    if (error)
        *error = text;
}

// qpdf arbeitet mit Bytepfaden; unter Windows erwartet es UTF-8.
std::string nativePath(const QString &path)
{
#ifdef Q_OS_WIN
    return path.toUtf8().toStdString();
#else
    return QFile::encodeName(path).toStdString();
#endif
}

QString suffixOf(const QString &path) { return QFileInfo(path).suffix().toLower(); }

QString tempSibling(const QString &target)
{
    const QFileInfo info(target);
    return info.absolutePath() + QStringLiteral("/.") + info.completeBaseName() + QStringLiteral(".jvtmp.pdf");
}

} // namespace

bool overwriteInPlace(const QString &from, const QString &to, QString *error)
{
    QFile in(from);
    if (!in.open(QIODevice::ReadOnly)) {
        setError(error, in.errorString());
        return false;
    }
    QFile out(to);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setError(error, out.errorString());
        return false;
    }
    while (!in.atEnd()) {
        const QByteArray chunk = in.read(1 << 20);
        if (out.write(chunk) != chunk.size()) {
            setError(error, out.errorString());
            return false;
        }
    }
    return out.flush();
}

bool extractPages(const QString &input, const QList<int> &pages1Based, const QString &output, QString *error)
{
    try {
        QPDF in;
        in.processFile(nativePath(input).c_str());
        QPDFPageDocumentHelper inPages(in);
        const std::vector<QPDFPageObjectHelper> all = inPages.getAllPages();
        QPDF out;
        out.emptyPDF();
        QPDFPageDocumentHelper outPages(out);
        QSet<int> used;
        for (int page : pages1Based) {
            if (page < 1 || page > int(all.size())) {
                setError(error, QStringLiteral("Page %1 is out of range (1-%2).").arg(page).arg(all.size()));
                return false;
            }
            QPDFPageObjectHelper source = all[size_t(page - 1)];
            // Dieselbe Seite ein zweites Mal braucht eine eigene Kopie des Seitenobjekts.
            if (used.contains(page))
                source = source.shallowCopyPage();
            used.insert(page);
            outPages.addPage(source, false);
        }
        QPDFWriter writer(out, nativePath(output).c_str());
        writer.write();
        return true;
    } catch (const std::exception &e) {
        QFile::remove(output);
        setError(error, QString::fromUtf8(e.what()));
        return false;
    }
}

bool merge(const QStringList &inputs, const QString &output, QString *error)
{
    try {
        std::vector<std::unique_ptr<QPDF>> sources;   // müssen bis zum Schreiben leben
        QPDF out;
        out.emptyPDF();
        QPDFPageDocumentHelper outPages(out);
        for (const QString &input : inputs) {
            auto in = std::make_unique<QPDF>();
            in->processFile(nativePath(input).c_str());
            for (QPDFPageObjectHelper &page : QPDFPageDocumentHelper(*in).getAllPages())
                outPages.addPage(page, false);
            sources.push_back(std::move(in));
        }
        QPDFWriter writer(out, nativePath(output).c_str());
        writer.write();
        return true;
    } catch (const std::exception &e) {
        QFile::remove(output);
        setError(error, QString::fromUtf8(e.what()));
        return false;
    }
}

bool rotatePages(const QString &path, const QHash<int, int> &quarterTurns, QString *error)
{
    const QString temp = tempSibling(path);
    try {
        {
            QPDF pdf;
            pdf.processFile(nativePath(path).c_str());
            std::vector<QPDFPageObjectHelper> pages = QPDFPageDocumentHelper(pdf).getAllPages();
            for (auto it = quarterTurns.constBegin(); it != quarterTurns.constEnd(); ++it) {
                const int turns = ((it.value() % 4) + 4) % 4;
                if (turns == 0 || it.key() < 0 || it.key() >= int(pages.size()))
                    continue;
                pages[size_t(it.key())].rotatePage(turns * 90, true);
            }
            QPDFWriter writer(pdf, nativePath(temp).c_str());
            writer.write();
        }   // Quelldatei wieder freigeben, bevor sie überschrieben wird
        const bool ok = overwriteInPlace(temp, path, error);
        QFile::remove(temp);
        return ok;
    } catch (const std::exception &e) {
        QFile::remove(temp);
        setError(error, QString::fromUtf8(e.what()));
        return false;
    }
}

bool isDirectTextFile(const QString &path)
{
    static const QSet<QString> exts{QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("csv"), QStringLiteral("log"),
                                    QStringLiteral("json"), QStringLiteral("xml"), QStringLiteral("html"), QStringLiteral("htm"),
                                    QStringLiteral("ini"), QStringLiteral("cfg"), QStringLiteral("conf"), QStringLiteral("yml"),
                                    QStringLiteral("yaml"), QStringLiteral("rtf")};
    return exts.contains(suffixOf(path));
}

bool isConvertibleImage(const QString &path)
{
    static const QSet<QString> exts{QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"), QStringLiteral("gif"),
                                    QStringLiteral("bmp"), QStringLiteral("webp"), QStringLiteral("tif"), QStringLiteral("tiff")};
    return exts.contains(suffixOf(path));
}

bool isOfficeFile(const QString &path)
{
    static const QSet<QString> exts{QStringLiteral("doc"), QStringLiteral("docx"), QStringLiteral("odt"), QStringLiteral("ods"),
                                    QStringLiteral("xls"), QStringLiteral("xlsx"), QStringLiteral("ppt"), QStringLiteral("pptx"),
                                    QStringLiteral("odp"), QStringLiteral("odg")};
    return exts.contains(suffixOf(path));
}

bool isPdfConvertible(const QString &path)
{
    return QFileInfo::exists(path) && (isDirectTextFile(path) || isConvertibleImage(path) || isOfficeFile(path));
}

QString findOfficeConverter()
{
    for (const QString &name : {QStringLiteral("soffice"), QStringLiteral("libreoffice"), QStringLiteral("soffice.bin")}) {
        const QString found = QStandardPaths::findExecutable(name);
        if (!found.isEmpty())
            return found;
    }
#ifdef Q_OS_WIN
    for (const QString &base : {qEnvironmentVariable("ProgramFiles"), qEnvironmentVariable("ProgramFiles(x86)")}) {
        const QString candidate = base + QStringLiteral("/LibreOffice/program/soffice.exe");
        if (!base.isEmpty() && QFileInfo::exists(candidate))
            return candidate;
    }
#endif
    return {};
}

bool textFileToPdf(const QString &source, const QString &output, QString *error)
{
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error, file.errorString());
        return false;
    }
    const QString content = QString::fromUtf8(file.readAll());
    QPdfWriter writer(output);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setPageMargins(QMarginsF(12, 12, 12, 12), QPageLayout::Millimeter);
    QTextDocument document;
    document.setPlainText(content);
    document.print(&writer);
    return QFileInfo::exists(output);
}

bool imageFileToPdf(const QString &source, const QString &output, QString *error)
{
    QImageReader reader(source);
    reader.setAutoTransform(true);   // EXIF-Ausrichtung
    const QImage image = reader.read();
    if (image.isNull()) {
        setError(error, reader.errorString());
        return false;
    }
    // Wie im Original: das Bild füllt die Seite, 150 dpi bestimmen die Seitengröße.
    const QSizeF points(image.width() * 72.0 / kScanDpi, image.height() * 72.0 / kScanDpi);
    QPdfWriter writer(output);
    writer.setResolution(kScanDpi);
    writer.setPageSize(QPageSize(points, QPageSize::Point, QString(), QPageSize::ExactMatch));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    QPainter painter(&writer);
    if (!painter.isActive()) {
        setError(error, QStringLiteral("Could not write %1").arg(QFileInfo(output).fileName()));
        return false;
    }
    painter.drawImage(QRect(0, 0, writer.width(), writer.height()), image.convertToFormat(QImage::Format_RGB888));
    painter.end();
    return QFileInfo::exists(output);
}

bool officeFileToPdf(const QString &source, const QString &output, QString *error)
{
    const QString soffice = findOfficeConverter();
    if (soffice.isEmpty()) {
        setError(error, QStringLiteral("LibreOffice/soffice was not found."));
        return false;
    }
    // In einen eigenen Ordner umwandeln, damit nichts Vorhandenes überschrieben wird.
    QTemporaryDir work(QFileInfo(output).absolutePath() + QStringLiteral("/.jvconvert-XXXXXX"));
    if (!work.isValid()) {
        setError(error, work.errorString());
        return false;
    }
    QProcess process;
#ifndef Q_OS_WIN
    process.setProcessEnvironment(cleanExternalEnvironment());
#endif
    process.start(soffice, {QStringLiteral("--headless"), QStringLiteral("--convert-to"), QStringLiteral("pdf"),
                            QStringLiteral("--outdir"), work.path(), source});
    if (!process.waitForStarted(15000) || !process.waitForFinished(300000) || process.exitCode() != 0) {
        process.kill();
        const QString details = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
        setError(error, details.isEmpty() ? QStringLiteral("LibreOffice could not convert the file.") : details);
        return false;
    }
    const QString converted = work.filePath(QFileInfo(source).completeBaseName() + QStringLiteral(".pdf"));
    if (!QFileInfo::exists(converted)) {
        setError(error, QStringLiteral("LibreOffice did not produce a PDF file."));
        return false;
    }
    QFile::remove(output);
    if (!QFile::rename(converted, output)) {
        setError(error, QStringLiteral("Could not write %1").arg(QFileInfo(output).fileName()));
        return false;
    }
    return true;
}

bool convertToPdf(const QString &source, const QString &output, QString *error)
{
    if (isDirectTextFile(source))
        return textFileToPdf(source, output, error);
    if (isConvertibleImage(source))
        return imageFileToPdf(source, output, error);
    if (isOfficeFile(source))
        return officeFileToPdf(source, output, error);
    setError(error, QStringLiteral("Unsupported file type for PDF conversion: %1").arg(QFileInfo(source).fileName()));
    return false;
}

} // namespace jv::pdftools
