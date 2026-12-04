#include "TextFormat.h"

#include <QFile>
#include <QMap>
#include <QRegularExpression>

namespace jv {

namespace {

const QRegularExpression &markerLineRe()
{
    static const QRegularExpression re(QStringLiteral(R"(^=+\s*\(?(\d+)\)?\s*=+$)"));
    return re;
}
const QRegularExpression &markerMultilineRe()
{
    static const QRegularExpression re(QStringLiteral(R"(^=+[ \t]*\(?(\d+)\)?[ \t]*=+[ \t]*$)"),
                                       QRegularExpression::MultilineOption);
    return re;
}
const QRegularExpression &markerLooseRe()
{
    static const QRegularExpression re(QStringLiteral(R"(={5,}\s*\(?(\d+)\)?(?:\s*=+)?)"));
    return re;
}
const QRegularExpression &headerRe()
{
    static const QRegularExpression re(QStringLiteral(R"(^#(\d+)(?:\s*;\s*(.*))?$)"));
    return re;
}

QString unifyNewlines(QString text)
{
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text;
}

QString stripLeadingNewlines(const QString &text)
{
    qsizetype i = 0;
    while (i < text.size() && text.at(i) == QLatin1Char('\n'))
        ++i;
    return text.mid(i);
}

QString stripNewlines(const QString &text)
{
    qsizetype a = 0, b = text.size();
    while (a < b && text.at(a) == QLatin1Char('\n'))
        ++a;
    while (b > a && text.at(b - 1) == QLatin1Char('\n'))
        --b;
    return text.mid(a, b - a);
}

} // namespace

bool isReservedPageTag(const QString &tag)
{
    static const QRegularExpression re(QStringLiteral(R"(^#(?:[1-9]\d{0,2})$)"));
    return re.match(tag.trimmed()).hasMatch();
}

std::optional<int> strictScannedPageMarkerNumber(const QString &text)
{
    const QString normalized = text.simplified();
    if (normalized.isEmpty())
        return std::nullopt;
    const auto m = markerLineRe().match(normalized);
    if (m.hasMatch())
        return m.captured(1).toInt();
    return std::nullopt;
}

std::optional<int> scannedPageMarkerNumber(const QString &text)
{
    if (auto strict = strictScannedPageMarkerNumber(text))
        return strict;
    const QString normalized = text.simplified();
    if (normalized.isEmpty())
        return std::nullopt;
    const auto m = markerLooseRe().match(normalized);
    if (m.hasMatch())
        return m.captured(1).toInt();
    return std::nullopt;
}

QStringList normalizeDocumentTags(const QStringList &tags, bool preserveExplicitUntagged)
{
    QStringList clean;
    bool explicitUntagged = false;
    for (const QString &raw : tags) {
        const QString tag = raw.trimmed();
        if (tag.isEmpty() || isReservedPageTag(tag))
            continue;
        if (tag == kUntagged) {
            explicitUntagged = true;
            continue;
        }
        clean << tag;
    }
    if (preserveExplicitUntagged && explicitUntagged)
        clean << kUntagged;
    if (clean.isEmpty())
        clean << kUntagged;
    return clean;
}

bool isTxtHeaderLine(const QString &line)
{
    return headerRe().match(line.trimmed()).hasMatch();
}

TxtHeader parseTxtHeader(const QString &firstLine)
{
    TxtHeader header;
    const auto m = headerRe().match(firstLine.trimmed());
    if (!m.hasMatch())
        return header;
    header.pageCount = m.captured(1).toInt();
    header.tags = normalizeDocumentTags(m.captured(2).split(QLatin1Char(';')), true);
    return header;
}

TxtHeader readTxtHeader(const QString &txtPath)
{
    if (txtPath.isEmpty() || !QFile::exists(txtPath))
        return {};
    return parseTxtHeader(readFirstLine(txtPath));
}

bool hasValidTxtTagHeader(const QString &txtPath)
{
    if (txtPath.isEmpty() || !QFile::exists(txtPath))
        return false;
    return isTxtHeaderLine(readFirstLine(txtPath));
}

QString buildTxtHeaderLine(int pageCount, const QStringList &tags, bool preserveExplicitUntagged)
{
    return QStringLiteral("#%1; ").arg(qMax(0, pageCount))
           + normalizeDocumentTags(tags, preserveExplicitUntagged).join(QLatin1String("; "));
}

QString buildTxtDocumentContent(int pageCount, const QStringList &tags, const QString &text,
                                bool preserveExplicitUntagged)
{
    QString body = text;
    const qsizetype nl = body.indexOf(QLatin1Char('\n'));
    const QString first = nl < 0 ? body : body.left(nl);
    if (!body.isEmpty() && isTxtHeaderLine(first))
        body = nl < 0 ? QString() : body.mid(nl + 1);
    return buildTxtHeaderLine(pageCount, tags, preserveExplicitUntagged) + QLatin1String("\n\n")
           + stripLeadingNewlines(body);
}

QString formatScannedPagesText(const QStringList &pageTexts)
{
    QStringList pages;
    for (int i = 0; i < pageTexts.size(); ++i) {
        const QString marker = QStringLiteral("============= %1 =============").arg(i + 1);
        QString body = pageTexts.at(i);
        while (!body.isEmpty() && body.back().isSpace())
            body.chop(1);
        pages << (body.isEmpty() ? marker : marker + QLatin1Char('\n') + body);
    }
    return pages.join(QLatin1String("\n\n"));
}

QStringList parseScannedPageTexts(const QString &documentContent, int expectedPageCount)
{
    QString text = unifyNewlines(documentContent);
    const qsizetype nl = text.indexOf(QLatin1Char('\n'));
    if (isTxtHeaderLine(nl < 0 ? text : text.left(nl)))
        text = nl < 0 ? QString() : stripLeadingNewlines(text.mid(nl + 1));

    QMap<int, QString> pageMap;
    QList<QRegularExpressionMatch> matches;
    auto it = markerMultilineRe().globalMatch(text);
    while (it.hasNext())
        matches << it.next();
    for (int i = 0; i < matches.size(); ++i) {
        qsizetype start = matches.at(i).capturedEnd();
        if (start < text.size() && text.at(start) == QLatin1Char('\n'))
            ++start;
        const qsizetype end = i + 1 < matches.size() ? matches.at(i + 1).capturedStart() : text.size();
        pageMap.insert(matches.at(i).captured(1).toInt(), stripNewlines(text.mid(start, end - start)));
    }
    const int pageCount = qMax(expectedPageCount, pageMap.isEmpty() ? 0 : pageMap.lastKey());
    QStringList result;
    for (int page = 1; page <= pageCount; ++page)
        result << pageMap.value(page);
    return result;
}

QString normalizeEmbeddedPdfText(const QString &text)
{
    if (text.isEmpty())
        return {};
    static const QRegularExpression tabs(QStringLiteral(R"([ \t]*\t+[ \t]*)"));
    QString normalized = unifyNewlines(text);
    normalized.replace(tabs, QStringLiteral(" "));
    return normalized;
}

namespace {

// Senkrecht gesetzter Randtext wird von der OCR als lange Folge von
// 1–3-Zeichen-Zeilen erkannt; ab sechs solcher Zeilen am Stück fliegen sie raus.
QString stripVerticalOcrNoise(const QString &text)
{
    static const QRegularExpression noiseRe(
        QStringLiteral(R"(^[\W_]*[A-Za-z0-9€§#<>=+\-_/\\()[\]{}|.,:;!?©ÈÉÄÖÜäöüß]{1,3}[\W_]*$)"),
        QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression ws(QStringLiteral(R"(\s+)"),
                                       QRegularExpression::UseUnicodePropertiesOption);
    if (text.isEmpty())
        return {};
    QStringList cleaned, pending;
    auto flush = [&] {
        if (pending.size() < 6)
            cleaned << pending;
        pending.clear();
    };
    const QStringList lines = unifyNewlines(text).split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString stripped = raw.trimmed();
        QString compact = stripped;
        compact.remove(ws);
        const bool noise = !stripped.isEmpty() && !stripped.contains(QLatin1Char(' '))
                           && compact.size() <= 3 && noiseRe.match(stripped).hasMatch();
        if (noise) {
            pending << raw;
            continue;
        }
        flush();
        cleaned << raw;
    }
    flush();
    return cleaned.join(QLatin1Char('\n'));
}

bool isSymbolHeavyGibberishLine(const QString &line)
{
    static const QRegularExpression allowed(
        QStringLiteral(R"(^[A-Za-z0-9À-ÿ€§#<>=+\-_/\\()[\]{}|.,:;!?@&%*'";:`~^]+$)"));
    const QString stripped = line.trimmed();
    if (stripped.size() < 8 || !allowed.match(stripped).hasMatch())
        return false;
    int letters = 0, digits = 0, punctuation = 0;
    for (const QChar ch : stripped) {
        if (ch.isLetter())
            ++letters;
        else if (ch.isDigit())
            ++digits;
        if (!ch.isLetterOrNumber() && !ch.isSpace())
            ++punctuation;
    }
    const QStringList tokens = stripped.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (tokens.isEmpty())
        return false;
    int longTokens = 0;
    for (const QString &t : tokens)
        if (t.size() >= 4)
            ++longTokens;
    const double punctuationRatio = double(punctuation) / qMax<qsizetype>(1, stripped.size());
    const bool denseShortTokens = tokens.size() >= 4 && longTokens == 0;
    const bool lowLetterSignal = letters <= qMax(4, digits);
    return punctuationRatio >= 0.22 && denseShortTokens && lowLetterSignal;
}

} // namespace

QString cleanOcrText(const QString &text)
{
    const QString pass1 = stripVerticalOcrNoise(text);
    if (pass1.isEmpty())
        return {};
    QStringList kept;
    for (const QString &line : pass1.split(QLatin1Char('\n')))
        if (!isSymbolHeavyGibberishLine(line))
            kept << line;
    return kept.join(QLatin1Char('\n'));
}

QString readTextFile(const QString &path, bool *ok)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (ok)
            *ok = false;
        return {};
    }
    if (ok)
        *ok = true;
    QString text = QString::fromUtf8(f.readAll());
    if (text.startsWith(QChar(0xFEFF)))
        text.remove(0, 1);
    return unifyNewlines(text);
}

bool writeTextFile(const QString &path, const QString &content)
{
    // Bewusst an Ort und Stelle: so bleibt das Anlagedatum der Datei erhalten.
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const QByteArray data = content.toUtf8();
    return f.write(data) == data.size();
}

QString readFirstLine(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QString line = QString::fromUtf8(f.readLine(64 * 1024));
    if (line.startsWith(QChar(0xFEFF)))
        line.remove(0, 1);
    return line.trimmed();
}

} // namespace jv
