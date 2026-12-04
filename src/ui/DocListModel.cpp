#include "DocListModel.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace jv {

namespace {

// Gleichstand: rückwärts alphabetisch (absteigend sortierte Listen laufen so von A nach Z).
int compareReversedName(const QString &a, const QString &b)
{
    const qsizetype n = qMin(a.size(), b.size());
    for (qsizetype i = 0; i < n; ++i) {
        if (a[i] != b[i])
            return a[i] > b[i] ? -1 : 1;
    }
    return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
}

template <typename T>
int compareValues(const T &a, const T &b)
{
    return a < b ? -1 : (b < a ? 1 : 0);
}

} // namespace

DocListModel::DocListModel(QObject *parent) : QAbstractTableModel(parent) {}

int DocListModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : int(m_rows.size()); }
int DocListModel::columnCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : ColumnCount; }

QString DocListModel::displayNameFor(const Document &doc)
{
    QString name = QFileInfo(doc.origFilename).completeBaseName();
    if (!doc.date.isEmpty() && name.startsWith(doc.date)) {
        name = name.mid(doc.date.size());
        qsizetype i = 0;
        while (i < name.size() && (name[i] == QLatin1Char('-') || name[i] == QLatin1Char('_') || name[i] == QLatin1Char(' ')))
            ++i;
        name = name.mid(i);
    }
    return name;
}

Qt::ItemFlags DocListModel::flags(const QModelIndex &index) const
{
    return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled : Qt::NoItemFlags;
}

QVariant DocListModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal)
        return {};
    static const char *labels[] = {"Index", "Added", "Created", "Issued", "Filename", "Pages", "Type"};
    static const char *tips[] = {"Static position index of the current list order",
                                 "When the document was added to the database",
                                 "File creation date reported by the file metadata",
                                 "Issue date (extracted from filename prefix)",
                                 "Filename without date prefix",
                                 "Page count from the connected .txt metadata",
                                 "Document file type"};
    if (section < 0 || section >= ColumnCount)
        return {};
    if (role == Qt::DisplayRole)
        return QString::fromLatin1(labels[section]);
    if (role == Qt::ToolTipRole)
        return QString::fromLatin1(tips[section]);
    if (role == Qt::TextAlignmentRole)
        return int(Qt::AlignCenter);
    return {};
}

QVariant DocListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Entry &e = m_all[m_rows[index.row()]];
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case IndexColumn: return QString::number(index.row() + 1);
        case AddedColumn: return e.doc.addedText;
        case CreatedColumn: return e.doc.editedText;
        case IssuedColumn: return e.doc.date;
        case FilenameColumn: return e.displayName;
        case PagesColumn: return e.doc.pages > 0 ? QString::number(e.doc.pages) : QString();
        case TypeColumn: return e.doc.fileType;
        }
        return {};
    case Qt::TextAlignmentRole:
        return index.column() == FilenameColumn ? int(Qt::AlignLeft | Qt::AlignVCenter) : int(Qt::AlignCenter);
    case Qt::ToolTipRole:
        return index.column() == FilenameColumn ? QVariant(e.doc.origFilename) : QVariant();
    case PathRole: return e.doc.origPath;
    case DisplayNameRole: return e.displayName;
    case HighlightTermRole:
        return (!m_highlight.isEmpty() && e.displayLower.contains(m_highlight)) ? m_highlight : QString();
    case MissingTextRole: return e.doc.txtFilename.isEmpty();
    case MarkerColorRole: {
        auto it = m_markers.constFind(e.doc.origPath);
        return it == m_markers.constEnd() ? QVariant() : QVariant(*it);
    }
    case NeedsDateRole: return e.doc.date.isEmpty();
    case TypeShadedRole: return e.doc.fileType != QLatin1String("pdf");
    }
    return {};
}

bool DocListModel::lessThan(const Entry &a, const Entry &b) const
{
    const Document &x = a.doc, &y = b.doc;
    int c = 0;
    switch (m_sortColumn) {
    case AddedColumn:
        c = compareValues(!x.addedText.isEmpty(), !y.addedText.isEmpty());
        if (!c) c = compareValues(x.addedTs.value_or(0), y.addedTs.value_or(0));
        break;
    case CreatedColumn:
        c = compareValues(!x.editedText.isEmpty(), !y.editedText.isEmpty());
        if (!c) c = compareValues(x.editedTs.value_or(0), y.editedTs.value_or(0));
        break;
    case IssuedColumn:
        c = compareValues(!x.date.isEmpty(), !y.date.isEmpty());
        if (!c) c = compareValues(x.date, y.date);
        break;
    case PagesColumn:
        c = compareValues(x.pages > 0, y.pages > 0);
        if (!c) c = compareValues(x.pages, y.pages);
        break;
    case TypeColumn:
        return x.fileType < y.fileType;   // ohne Gleichstandsregel, die Sortierung ist stabil
    case FilenameColumn:
    default:
        return a.displayLower < b.displayLower;
    }
    if (!c)
        c = compareReversedName(a.displayLower, b.displayLower);
    return c < 0;
}

void DocListModel::sortAll()
{
    if (m_sortOrder == Qt::AscendingOrder)
        std::stable_sort(m_all.begin(), m_all.end(), [this](const Entry &a, const Entry &b) { return lessThan(a, b); });
    else
        std::stable_sort(m_all.begin(), m_all.end(), [this](const Entry &a, const Entry &b) { return lessThan(b, a); });
}

void DocListModel::rebuildVisible()
{
    m_rows.clear();
    m_rowByPath.clear();
    for (int i = 0; i < m_all.size(); ++i) {
        const QString &path = m_all[i].doc.origPath;
        if (m_filterActive && !m_visible.contains(path))
            continue;
        m_rowByPath.insert(path, int(m_rows.size()));
        m_rows << i;
    }
}

void DocListModel::setDocuments(const QList<Document> &documents)
{
    emit aboutToRebuild();
    beginResetModel();
    m_all.clear();
    m_all.reserve(documents.size());
    for (const Document &doc : documents) {
        Entry e{doc, displayNameFor(doc), {}};
        e.displayLower = e.displayName.toLower();
        m_all << e;
    }
    sortAll();
    rebuildVisible();
    endResetModel();
    emit rebuilt();
}

void DocListModel::updateDocuments(const QList<Document> &changed, const QStringList &removedPaths)
{
    emit aboutToRebuild();
    beginResetModel();
    QSet<QString> drop(removedPaths.begin(), removedPaths.end());
    for (const Document &doc : changed)
        drop.insert(doc.origPath);
    m_all.erase(std::remove_if(m_all.begin(), m_all.end(), [&](const Entry &e) { return drop.contains(e.doc.origPath); }),
                m_all.end());
    for (const Document &doc : changed) {
        Entry e{doc, displayNameFor(doc), {}};
        e.displayLower = e.displayName.toLower();
        m_all << e;
    }
    sortAll();
    rebuildVisible();
    endResetModel();
    emit rebuilt();
}

void DocListModel::setVisiblePaths(const QSet<QString> &paths, const QString &highlightTerm)
{
    const QString term = highlightTerm.trimmed().toLower();
    if (m_filterActive && paths == m_visible) {
        if (term != m_highlight) {
            m_highlight = term;
            if (!m_rows.isEmpty())
                emit dataChanged(index(0, FilenameColumn), index(int(m_rows.size()) - 1, FilenameColumn), {HighlightTermRole});
        }
        return;
    }
    emit aboutToRebuild();
    beginResetModel();
    m_filterActive = true;
    m_visible = paths;
    m_highlight = term;
    rebuildVisible();
    endResetModel();
    emit rebuilt();
}

void DocListModel::setSort(int column, Qt::SortOrder order)
{
    if (column <= IndexColumn || column >= ColumnCount)
        column = IssuedColumn;
    if (column == m_sortColumn && order == m_sortOrder)
        return;
    emit aboutToRebuild();
    beginResetModel();
    m_sortColumn = column;
    m_sortOrder = order;
    sortAll();
    rebuildVisible();
    endResetModel();
    emit rebuilt();
}

void DocListModel::setMarkers(const QHash<QString, QColor> &markerByPath)
{
    if (markerByPath == m_markers)
        return;
    m_markers = markerByPath;
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, FilenameColumn), index(int(m_rows.size()) - 1, FilenameColumn), {MarkerColorRole});
}

int DocListModel::rowForPath(const QString &path) const
{
    auto it = m_rowByPath.constFind(path);
    if (it != m_rowByPath.constEnd())
        return *it;
    return m_rowByPath.value(QDir::cleanPath(QFileInfo(path).absoluteFilePath()), -1);
}

QString DocListModel::pathAt(int row) const
{
    return row >= 0 && row < m_rows.size() ? m_all[m_rows[row]].doc.origPath : QString();
}

const Document *DocListModel::documentAt(int row) const
{
    return row >= 0 && row < m_rows.size() ? &m_all[m_rows[row]].doc : nullptr;
}

const Document *DocListModel::documentForPath(const QString &path) const
{
    for (const Entry &e : m_all)
        if (e.doc.origPath == path)
            return &e.doc;
    return nullptr;
}

QStringList DocListModel::visiblePaths() const
{
    QStringList paths;
    paths.reserve(m_rows.size());
    for (int i : m_rows)
        paths << m_all[i].doc.origPath;
    return paths;
}

} // namespace jv
