#include "mentions.h"

#include <QRegularExpression>

namespace {

const QString kTrailing = QStringLiteral("-_.");

QString trimmed(QString slug)
{
    while (!slug.isEmpty() && kTrailing.contains(slug.back()))
        slug.chop(1);
    while (!slug.isEmpty() && kTrailing.contains(slug.front()))
        slug.remove(0, 1);
    return slug;
}

}

QString Mentions::slugFor(const QString& fileName)
{
    QString base = fileName;
    if (base.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive))
        base.chop(4);
    static const QRegularExpression unsafe(QStringLiteral(R"([^\p{L}\p{N}_.\-]+)"));
    static const QRegularExpression dashes(QStringLiteral("-{2,}"));
    return trimmed(base.simplified().replace(unsafe, QStringLiteral("-")).replace(dashes, QStringLiteral("-")));
}
