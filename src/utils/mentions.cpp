#include "mentions.h"

#include <QRegularExpression>
#include <QUrl>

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

QString Mentions::html(const QString& body, const QHash<QString, QString>& pathsBySlug)
{
    static const QRegularExpression mention(QStringLiteral(R"((?<![\w@])@([\p{L}\p{N}][\p{L}\p{N}_.\-]*))"));
    QString out;
    qsizetype last = 0;
    QRegularExpressionMatchIterator it = mention.globalMatch(body);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        // A sentence may end right after the name.
        const QString slug = trimmed(match.captured(1));
        const QString path = pathsBySlug.value(slug.toLower());
        if (path.isEmpty())
            continue;
        out += body.mid(last, match.capturedStart() - last).toHtmlEscaped();
        out += QStringLiteral("<a href=\"paper:%1\" style=\"color:#8ab4ff; text-decoration:none;\">@%2</a>")
                   .arg(QString::fromLatin1(QUrl::toPercentEncoding(path)), slug.toHtmlEscaped());
        last = match.capturedStart(1) + slug.size();
    }
    out += body.mid(last).toHtmlEscaped();
    out.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    return QStringLiteral("<div style=\"line-height:140%;\">%1</div>").arg(out);
}
