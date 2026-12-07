#include "paperids.h"

#include <QRegularExpression>

PaperIds findPaperIds(const QString& text)
{
    static const QRegularExpression doiPattern(
        QStringLiteral(R"((?<![\w/])(10\.\d{4,9}/[^\s"<>]+))"));
    static const QRegularExpression arxivPattern(
        QStringLiteral(R"((?:arXiv:\s*|arxiv\.org/(?:abs|pdf)/|10\.48550/arXiv\.)(\d{4}\.\d{4,5})(?:v\d+)?)"),
        QRegularExpression::CaseInsensitiveOption);

    PaperIds ids;
    const QRegularExpressionMatch doi = doiPattern.match(text);
    if (doi.hasMatch()) {
        ids.doi = doi.captured(1);
        while (!ids.doi.isEmpty() && QStringLiteral(".,;:)]}'").contains(ids.doi.back()))
            ids.doi.chop(1);
    }
    const QRegularExpressionMatch arxiv = arxivPattern.match(text);
    if (arxiv.hasMatch())
        ids.arxivId = arxiv.captured(1);
    return ids;
}
