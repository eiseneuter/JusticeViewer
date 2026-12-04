// Datenmodell der Dokumentenliste. Filter und Sortierung leben hier: das Modell
// enthält nur die sichtbaren Zeilen in der gültigen Reihenfolge.
#pragma once

#include "core/DocumentManager.h"

#include <QAbstractTableModel>
#include <QColor>
#include <QHash>
#include <QSet>

namespace jv {

class DocListModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { IndexColumn, AddedColumn, CreatedColumn, IssuedColumn, FilenameColumn, PagesColumn, TypeColumn, ColumnCount };
    enum Role {
        PathRole = Qt::UserRole,
        DisplayNameRole,
        HighlightTermRole,   // im Dateinamen hervorzuhebender Suchbegriff
        MissingTextRole,     // keine Begleit-TXT -> Warndreieck am Dateinamen
        MarkerColorRole,     // gültige QColor, wenn das Dokument in einer Tab-Liste steht
        NeedsDateRole,       // kein Ausstellungsdatum -> "Set"-Knopf
        TypeShadedRole,      // kein PDF -> Typ-Plakette nur umrandet statt gefüllt
    };

    explicit DocListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;

    static QString displayNameFor(const Document &doc);   // Name ohne Endung und Datumsvorsatz

    // Vollständiger Bestand; die Sichtbarkeit bestimmt setVisiblePaths.
    void setDocuments(const QList<Document> &documents);
    // Einzelne Einträge ersetzen, ergänzen oder (wenn nicht mehr vorhanden) entfernen.
    void updateDocuments(const QList<Document> &changed, const QStringList &removedPaths);
    void setVisiblePaths(const QSet<QString> &paths, const QString &highlightTerm);
    void setSort(int column, Qt::SortOrder order);
    int sortColumn() const { return m_sortColumn; }
    Qt::SortOrder sortOrder() const { return m_sortOrder; }
    void setMarkers(const QHash<QString, QColor> &markerByPath);

    int totalCount() const { return int(m_all.size()); }
    int rowForPath(const QString &path) const;
    QString pathAt(int row) const;
    const Document *documentAt(int row) const;
    const Document *documentForPath(const QString &path) const;
    QStringList visiblePaths() const;

signals:
    // Rahmen um jede Änderung der Zeilenmenge; die Ansicht sichert darin Auswahl und Rollposition.
    void aboutToRebuild();
    void rebuilt();

private:
    struct Entry {
        Document doc;
        QString displayName;
        QString displayLower;
    };
    void sortAll();
    void rebuildVisible();
    bool lessThan(const Entry &a, const Entry &b) const;

    QList<Entry> m_all;                 // sortiert
    QList<int> m_rows;                  // sichtbare Zeilen -> Index in m_all
    QHash<QString, int> m_rowByPath;
    QSet<QString> m_visible;
    bool m_filterActive = false;
    QString m_highlight;
    QHash<QString, QColor> m_markers;
    int m_sortColumn = IssuedColumn;
    Qt::SortOrder m_sortOrder = Qt::DescendingOrder;
};

} // namespace jv
