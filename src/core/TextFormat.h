// Format der Begleit-TXT-Dateien: Kopfzeile "#<Seiten>; Tag; Tag", Seitenmarker
// "============= N =============", dazu die OCR-Nachbereitung.
#pragma once

#include <QString>
#include <QStringList>
#include <optional>

namespace jv {

inline constexpr int kScanDpi = 150;
inline const QString kOcrLangs =
    QStringLiteral("deu+ita+ron+eng+fra+spa+ell+ukr+rus+chi_sim+nld+pol+tur+hun+ces+por");
inline const QString kUntagged = QStringLiteral("Untagged");
inline const QString kDonationUrl = QStringLiteral("https://buymeacoffee.com/eisenvibe");

struct TxtHeader {
    int pageCount = 0;
    QStringList tags{kUntagged};
};

bool isReservedPageTag(const QString &tag);
std::optional<int> scannedPageMarkerNumber(const QString &text);        // tolerant
std::optional<int> strictScannedPageMarkerNumber(const QString &text);  // nur ganze Markerzeile

QStringList normalizeDocumentTags(const QStringList &tags, bool preserveExplicitUntagged = false);
bool isTxtHeaderLine(const QString &line);
TxtHeader parseTxtHeader(const QString &firstLine);
TxtHeader readTxtHeader(const QString &txtPath);
bool hasValidTxtTagHeader(const QString &txtPath);
QString buildTxtHeaderLine(int pageCount, const QStringList &tags, bool preserveExplicitUntagged = false);
QString buildTxtDocumentContent(int pageCount, const QStringList &tags, const QString &text,
                                bool preserveExplicitUntagged = false);

QString formatScannedPagesText(const QStringList &pageTexts);
QStringList parseScannedPageTexts(const QString &documentContent, int expectedPageCount = 0);

QString normalizeEmbeddedPdfText(const QString &text);
QString cleanOcrText(const QString &text);

// Datei-Helfer (UTF-8, tolerant)
QString readTextFile(const QString &path, bool *ok = nullptr);
bool writeTextFile(const QString &path, const QString &content);
QString readFirstLine(const QString &path);

} // namespace jv
