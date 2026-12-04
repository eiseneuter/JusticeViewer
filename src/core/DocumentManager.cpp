#include "DocumentManager.h"

#include "Paths.h"
#include "TextFormat.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QtConcurrent>
#include <algorithm>

namespace jv {

namespace {
QString leadingDate(const QString &name)
{
    static const QRegularExpression re(QStringLiteral(R"(^(\d{2}-\d{2}-\d{2}))"));
    const auto m = re.match(name);
    return m.hasMatch() ? m.captured(1) : QString();
}
} // namespace

DocumentManager::DocumentManager(const QString &docDir) : m_docDir(docDir)
{
    loadTags();
    scanDocuments();
}

void DocumentManager::loadTags()
{
    m_tags.clear();
    const QString tagsFile = activeTagsFile(m_docDir);
    if (QFile::exists(tagsFile)) {
        for (const QString &line : readTextFile(tagsFile).split(QLatin1Char('\n'))) {
            const QString tag = line.trimmed();
            if (!tag.isEmpty() && tag != kUntagged)
                m_tags << tag;
        }
        if (m_tags.removeAll(QStringLiteral("Imported")) > 0)   // Altlast früherer Versionen
            writeTextFile(tagsFile, m_tags.isEmpty() ? QString() : m_tags.join(QLatin1Char('\n')) + QLatin1Char('\n'));
    }
    if (m_tags.isEmpty())
        m_tags << QStringLiteral("Other");
}

bool DocumentManager::hasUntaggedDocuments() const
{
    return std::any_of(m_documents.cbegin(), m_documents.cend(),
                       [](const Document &d) { return d.tagsSet.contains(kUntagged); });
}

QStringList DocumentManager::resolveEffectiveTags(const QStringList &docTags) const
{
    QStringList effective = normalizeDocumentTags(docTags, true);
    bool hasUnknown = false, hasKnown = false;
    for (const QString &tag : effective) {
        if (tag == kUntagged)
            continue;
        if (m_tags.contains(tag))
            hasKnown = true;
        else
            hasUnknown = true;
    }
    if ((hasUnknown || !hasKnown) && !effective.contains(kUntagged))
        effective << kUntagged;
    return effective;
}

void DocumentManager::fillFromText(Document &doc, const QString &txtPath, const QString &lowerFileName) const
{
    QString content;
    QStringList docTags;
    if (!txtPath.isEmpty() && QFile::exists(txtPath)) {
        content = readTextFile(txtPath);
        if (!content.isEmpty()) {
            const qsizetype nl = content.indexOf(QLatin1Char('\n'));
            const TxtHeader header = parseTxtHeader(nl < 0 ? content : content.left(nl));
            doc.pages = header.pageCount;
            docTags = header.tags;
        }
    }
    doc.tags = resolveEffectiveTags(docTags);
    doc.tagsSet = QSet<QString>(doc.tags.cbegin(), doc.tags.cend());
    doc.content = content.toLower();
    doc.searchBlob = lowerFileName + QLatin1Char('\n') + doc.content;
}

Document DocumentManager::buildMainEntry(const QString &fileName) const
{
    Document doc;
    doc.origPath = QDir(m_docDir).filePath(fileName);
    const QString txtPath = findExistingTxtPath(doc.origPath);
    const bool hasTxt = !txtPath.isEmpty() && QFile::exists(txtPath);
    if (hasTxt)
        doc.txtFilename = QFileInfo(txtPath).fileName();
    doc.origFilename = fileName;
    const qsizetype dot = fileName.lastIndexOf(QLatin1Char('.'));
    doc.nameOnly = dot > 0 ? fileName.left(dot) : fileName;
    doc.fileType = dot > 0 ? fileName.mid(dot + 1).toLower() : QStringLiteral("txt");
    doc.date = leadingDate(fileName);
    doc.addedTs = addedTimestamp(doc.origPath);
    doc.editedTs = editedTimestamp(doc.origPath);
    doc.addedText = formatDocumentTimestamp(doc.addedTs);
    doc.editedText = formatDocumentTimestamp(doc.editedTs);
    fillFromText(doc, hasTxt ? txtPath : QString(), fileName.toLower());
    return doc;
}

Document DocumentManager::buildOrphanTxtEntry(const QString &txtFile) const
{
    Document doc;
    doc.origPath = QDir(m_docDir).filePath(txtFile);
    doc.txtFilename = txtFile;
    doc.origFilename = txtFile;
    doc.nameOnly = txtFile.chopped(4);
    doc.fileType = QStringLiteral("txt");
    doc.date = leadingDate(doc.nameOnly);
    doc.addedTs = addedTimestamp(doc.origPath);
    doc.editedTs = editedTimestamp(doc.origPath);
    doc.addedText = formatDocumentTimestamp(doc.addedTs);
    doc.editedText = formatDocumentTimestamp(doc.editedTs);
    fillFromText(doc, doc.origPath, txtFile.toLower());
    return doc;
}

std::optional<Document> DocumentManager::buildDocumentEntryForPath(const QString &origPath) const
{
    if (origPath.isEmpty())
        return std::nullopt;
    const QFileInfo fi(origPath);
    if (QDir::cleanPath(fi.absolutePath()) != QDir::cleanPath(QDir(m_docDir).absolutePath()))
        return std::nullopt;
    const QString fileName = fi.fileName();
    if (fileName.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive)) {
        if (QFile::exists(QDir(m_docDir).filePath(fileName.chopped(4))) || !fi.exists())
            return std::nullopt;
        return buildOrphanTxtEntry(fileName);
    }
    if (!fi.exists())
        return std::nullopt;
    return buildMainEntry(fileName);
}

void DocumentManager::scanDocuments()
{
    m_documents.clear();
    const QDir dir(m_docDir);
    if (m_docDir.isEmpty() || !dir.exists())
        return;

    QHash<QString, QString> txtByTarget;
    QStringList mainFiles;
    const QStringList names = dir.entryList(QDir::Files | QDir::Hidden | QDir::System, QDir::NoSort);
    for (const QString &name : names) {
        if (name.startsWith(QLatin1String(".jvsync-")))
            continue; // Zwischendatei einer laufenden Sync-Übertragung
        if (name.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive)) {
            if (!txtByTarget.contains(name.chopped(4)))
                txtByTarget.insert(name.chopped(4), name);
        } else {
            mainFiles << name;
        }
    }
    auto isPdf = [](const QString &f) { return f.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive); };
    std::sort(mainFiles.begin(), mainFiles.end(), [&](const QString &a, const QString &b) {
        const bool pa = isPdf(a), pb = isPdf(b);
        if (pa != pb)
            return pa;
        return a.toLower() < b.toLower();
    });

    const QSet<QString> mainSet(mainFiles.cbegin(), mainFiles.cend());
    QStringList orphans;
    for (auto it = txtByTarget.cbegin(); it != txtByTarget.cend(); ++it)
        if (!mainSet.contains(it.key()))
            orphans << it.key();
    std::sort(orphans.begin(), orphans.end(),
              [](const QString &a, const QString &b) { return a.toLower() < b.toLower(); });

    // Das Einlesen der Begleittexte dominiert die Startzeit – parallel erledigen.
    struct Job { QString name; bool orphan; };
    QList<Job> jobs;
    jobs.reserve(mainFiles.size() + orphans.size());
    for (const QString &f : mainFiles)
        jobs.append({f, false});
    for (const QString &t : orphans)
        jobs.append({txtByTarget.value(t), true});
    m_documents = QtConcurrent::blockingMapped<QList<Document>>(jobs, [this](const Job &job) {
        return job.orphan ? buildOrphanTxtEntry(job.name) : buildMainEntry(job.name);
    });
}

QList<const Document *> DocumentManager::filterDocuments(const QSet<QString> &includeTags,
                                                         const QStringList &searchTerms,
                                                         const QSet<QString> &excludeTags) const
{
    QStringList terms;
    for (const QString &term : searchTerms)
        if (!term.trimmed().isEmpty())
            terms << term.toLower();
    QList<const Document *> results;
    for (const Document &doc : m_documents) {
        if (!includeTags.isEmpty() && !doc.tagsSet.contains(includeTags))
            continue;
        if (!excludeTags.isEmpty() && doc.tagsSet.intersects(excludeTags))
            continue;
        bool all = true;
        for (const QString &term : terms) {
            if (!doc.searchBlob.contains(term)) {
                all = false;
                break;
            }
        }
        if (all)
            results << &doc;
    }
    return results;
}

} // namespace jv
