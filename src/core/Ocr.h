// Texterkennung: Seitenbilder aus QtPdf, Erkennung über das tesseract-Programm,
// dazu die beiden Hintergrund-Arbeiter für Import und (Neu-)Scan.
#pragma once

#include <QImage>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <atomic>

namespace jv {

bool isPdfPath(const QString &path);
bool isImportOcrImage(const QString &path);   // jpg jpeg png gif bmp webp
bool isScanImage(const QString &path);        // zusätzlich tif tiff
int pdfPageCount(const QString &path);
QStringList pdfTextLayer(const QString &path);   // je Seite, normalisiert

struct ScanOutcome {
    bool ok = false;
    QString text;        // ohne Kopfzeile
    int pageCount = 0;
    QString error;
};

QString ocrImage(const QImage &image, QString *error = nullptr, bool singleThread = false);
ScanOutcome scanPdf(const QString &path, const std::atomic_bool *cancel = nullptr);
ScanOutcome scanPdfPages(const QString &path, const QList<int> &pages1Based, QMap<int, QString> *texts);
ScanOutcome scanImageFile(const QString &path);

struct ImportTask {
    enum Action { Import, Overwrite, Skip } action = Import;
    QString source;
    QStringList oldFiles;   // bei Overwrite: zu ersetzende Dateien in der Datenbank
};

class ImportWorker : public QObject
{
    Q_OBJECT
public:
    ImportWorker(QList<ImportTask> plan, QString docDir, QMap<QString, QStringList> tagsBySource,
                 QMap<QString, QString> textBySource, bool autoScan);
    void cancel() { m_cancelled = true; }

public slots:
    void run();

signals:
    void progress(int percent, const QString &message);
    void finished(bool success, const QString &message);

private:
    QList<ImportTask> m_plan;
    QString m_docDir;
    QMap<QString, QStringList> m_tagsBySource;
    QMap<QString, QString> m_textBySource;
    bool m_autoScan;
    std::atomic_bool m_cancelled{false};
};

class RescanWorker : public QObject
{
    Q_OBJECT
public:
    // pages leer = ganzes Dokument; sonst werden nur diese Seiten (1-basiert) neu erkannt.
    RescanWorker(QString origPath, QString txtPath, QStringList existingTags, QList<int> pages = {});

public slots:
    void run();

signals:
    void finished(bool success, const QString &message);

private:
    QString m_origPath, m_txtPath;
    QStringList m_tags;
    QList<int> m_pages;
};

} // namespace jv
