#pragma once
#include <QSet>
#include <QSortFilterProxyModel>
#include <QStringList>
#include <QDateTime>

/**
 * @brief Proxy model that applies full-text search (by name) and
 *        tag-based filtering on top of PdfModel.
 *
 * Filtering rules:
 *  - If m_searchText is non-empty, only rows whose file name or tag list
 *    contains the text (case-insensitive) are shown.
 *  - If m_activeTags is non-empty, only rows that have ALL active tags
 *    are shown (AND semantics – use OR if preferred by changing acceptsRow).
 *  - Both filters are combined with AND.
 */
class SearchFilterProxy : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    /// The sidebar's library rows: everything, opened in the last 30 days, never opened.
    enum class Collection { All, Recent, Unread };

    explicit SearchFilterProxy(QObject* parent = nullptr);

    void setCollection(Collection collection);
    [[nodiscard]] Collection collection() const { return m_collection; }
    static bool inCollection(Collection collection, const QDateTime& lastOpened);

    void setSearchText  (const QString& text);
    void setActiveTags  (const QStringList& tags);
    void setFolderFilter(const QString& folderPath);  ///< "" = show all folders
    /// Paths whose page text matched the current search, shown alongside
    /// name and tag matches.
    void setTextMatches (const QSet<QString>& paths);
    [[nodiscard]] bool matchedOnlyByText(const QString& path) const;
    void clearFilters   ();

    [[nodiscard]] QString     searchText()   const { return m_searchText; }
    [[nodiscard]] QStringList activeTags()   const { return m_activeTags; }
    [[nodiscard]] QString     folderFilter() const { return m_folderFilter; }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;

private:
    QString     m_searchText;
    QStringList m_activeTags;
    QString     m_folderFilter;
    Collection  m_collection = Collection::All;
    QSet<QString> m_textMatches;
};
