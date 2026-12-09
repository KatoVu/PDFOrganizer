#include "searchfilterproxy.h"
#include "utils/pathutils.h"
#include "models/pdfmodel.h"

#include <QFileInfo>

SearchFilterProxy::SearchFilterProxy(QObject* parent)
    : QSortFilterProxyModel(parent)
{
    setFilterCaseSensitivity(Qt::CaseInsensitive);
    setSortCaseSensitivity  (Qt::CaseInsensitive);
}

void SearchFilterProxy::setSearchText(const QString& text)
{
    m_searchText = text.trimmed();
    invalidateFilter();
}

void SearchFilterProxy::setActiveTags(const QStringList& tags)
{
    m_activeTags = tags;
    invalidateFilter();
}

void SearchFilterProxy::setCollection(Collection collection)
{
    m_collection = collection;
    invalidateFilter();
}

bool SearchFilterProxy::inCollection(Collection collection, const QDateTime& lastOpened)
{
    switch (collection) {
    case Collection::Recent:
        return lastOpened.isValid() && lastOpened.daysTo(QDateTime::currentDateTime()) <= 30;
    case Collection::Unread:
        return !lastOpened.isValid();
    case Collection::All:
        break;
    }
    return true;
}

void SearchFilterProxy::setFolderFilter(const QString& folderPath)
{
    m_folderFilter = folderPath;
    invalidateFilter();
}

void SearchFilterProxy::setTextMatches(const QSet<QString>& paths)
{
    if (paths == m_textMatches)
        return;
    m_textMatches = paths;
    invalidateFilter();
}

bool SearchFilterProxy::matchedOnlyByText(const QString& path) const
{
    return !m_searchText.isEmpty() && m_textMatches.contains(path)
           && !QFileInfo(path).fileName().contains(m_searchText, Qt::CaseInsensitive);
}

void SearchFilterProxy::clearFilters()
{
    m_searchText.clear();
    m_textMatches.clear();
    m_activeTags.clear();
    m_folderFilter.clear();
    m_collection = Collection::All;
    invalidateFilter();
}

bool SearchFilterProxy::filterAcceptsRow(int sourceRow,
                                          const QModelIndex& sourceParent) const
{
    const QModelIndex idx = sourceModel()->index(sourceRow, 0, sourceParent);

    if (!inCollection(m_collection, idx.data(PdfModel::LastOpenedRole).toDateTime()))
        return false;

    // ── Folder filter ─────────────────────────────────────────────────────────
    if (!m_folderFilter.isEmpty()) {
        const QString folder = idx.data(PdfModel::FolderPathRole).toString();
        if (!isWithin(folder, m_folderFilter))
            return false;
    }

    // ── Tag filter (AND) ──────────────────────────────────────────────────────
    if (!m_activeTags.isEmpty()) {
        const QStringList fileTags = idx.data(PdfModel::TagsRole).toStringList();
        for (const QString& required : m_activeTags) {
            if (!fileTags.contains(required, Qt::CaseInsensitive))
                return false;
        }
    }

    // ── Text search (name OR tags OR page text) ───────────────────────────────
    if (!m_searchText.isEmpty()) {
        const QString name = idx.data(PdfModel::FileNameRole).toString();
        if (name.contains(m_searchText, Qt::CaseInsensitive))
            return true;
        if (m_textMatches.contains(idx.data(PdfModel::FilePathRole).toString()))
            return true;

        const QStringList tags = idx.data(PdfModel::TagsRole).toStringList();
        for (const QString& tag : tags) {
            if (tag.contains(m_searchText, Qt::CaseInsensitive))
                return true;
        }
        return false;
    }

    return true;
}
