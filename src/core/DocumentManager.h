// Bestand einer Dokumentendatenbank (= ein Ordner): Dateien, Begleit-TXT, Tags, Filter.
#pragma once

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <optional>

namespace jv {

struct Document {
    QString txtFilename;      // leer, wenn keine Begleit-TXT existiert
    QString origFilename;
    QString nameOnly;
    QString fileType;
    QString origPath;
    QString content;          // kleingeschrieben
    QString searchBlob;       // Dateiname + Inhalt, kleingeschrieben
    QStringList tags;
    QSet<QString> tagsSet;
    int pages = 0;
    QString date;             // yy-MM-dd aus dem Dateinamen
    std::optional<double> addedTs, editedTs;
    QString addedText, editedText;
};

class DocumentManager
{
public:
    explicit DocumentManager(const QString &docDir);

    const QString &docDir() const { return m_docDir; }
    const QStringList &tags() const { return m_tags; }
    QList<Document> &documents() { return m_documents; }
    const QList<Document> &documents() const { return m_documents; }

    void loadTags();
    void scanDocuments();
    bool hasUntaggedDocuments() const;
    std::optional<Document> buildDocumentEntryForPath(const QString &origPath) const;
    QList<const Document *> filterDocuments(const QSet<QString> &includeTags, const QStringList &searchTerms,
                                            const QSet<QString> &excludeTags) const;

private:
    QStringList resolveEffectiveTags(const QStringList &docTags) const;
    Document buildMainEntry(const QString &fileName) const;
    Document buildOrphanTxtEntry(const QString &txtFile) const;
    void fillFromText(Document &doc, const QString &txtPath, const QString &lowerFileName) const;

    QString m_docDir;
    QStringList m_tags;
    QList<Document> m_documents;
};

} // namespace jv
