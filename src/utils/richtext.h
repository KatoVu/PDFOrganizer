#pragma once
#include <QHash>
#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>

class QColor;
class QFont;
class QTextDocument;

/// Markdown with LaTeX math, as comments, notes and AI answers are written.
/// Math is $inline$, \(inline\), $$display$$ or \[display\]; MicroTeX draws it.
namespace RichText {

struct Split
{
    QString     markdown;   ///< the text with each formula replaced by a placeholder
    QStringList math;       ///< the formulas, in order
    QList<bool> display;    ///< whether each one stands on its own line
};

/// Pulls the math out of @p text so Markdown cannot mangle it, links each @mention found in
/// @p pathsBySlug (lower case) as paper:, and with @p hardBreaks keeps single line breaks.
Split split(const QString& text, const QHash<QString, QString>& pathsBySlug = {}, bool hardBreaks = true);

/// @p latex drawn at @p pixelSize in @p color, with @p ascent above its baseline (logical pixels).
/// A null image when MicroTeX cannot parse it.
QImage math(const QString& latex, bool display, qreal pixelSize, const QColor& color, qreal dpr, qreal* ascent);

/// Fills @p doc with @p text rendered: Markdown, math as images, @mentions as links.
void render(QTextDocument* doc, const QString& text, const QFont& font, const QColor& color, qreal dpr,
            const QHash<QString, QString>& pathsBySlug = {}, bool hardBreaks = true);

}
