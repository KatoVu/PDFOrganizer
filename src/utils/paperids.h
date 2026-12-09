#pragma once
#include <QString>

/// Identifiers a paper prints about itself, found in its text.
struct PaperIds
{
    QString doi;
    QString arxivId;

    [[nodiscard]] bool isEmpty() const { return doi.isEmpty() && arxivId.isEmpty(); }
};

/// The first DOI and arXiv id in @p text. An arXiv DOI (10.48550/arXiv.…)
/// also gives the arXiv id.
PaperIds findPaperIds(const QString& text);
