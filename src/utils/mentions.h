#pragma once
#include <QHash>
#include <QString>

/// @mentions of other papers in a comment, named by their file name.
namespace Mentions {

/// "Attention Is All You Need.pdf" → "Attention-Is-All-You-Need".
QString slugFor(const QString& fileName);
/// @p body as rich text, each @mention of a slug in @p pathsBySlug (lower case) a paper: link.
QString html(const QString& body, const QHash<QString, QString>& pathsBySlug);

}
