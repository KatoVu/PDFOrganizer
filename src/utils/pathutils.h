#pragma once
#include <QString>

/// True if @p path is @p root itself or somewhere beneath it. A plain
/// startsWith() would also match the sibling "/papers2" for root "/papers".
inline bool isWithin(const QString& path, const QString& root)
{
    if (root.isEmpty()) return false;
    if (path == root) return true;
    return path.startsWith(root.endsWith(u'/') ? root : root + u'/');
}
