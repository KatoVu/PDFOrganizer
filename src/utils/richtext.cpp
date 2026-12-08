#include "richtext.h"

#include <QCache>
#include <QCoreApplication>
#include <QColor>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QPainter>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QUrl>
#include <cmath>
#include <memory>

#include "imagestore.h"
#include "latex.h"
#include "platform/qt/graphic_qt.h"

static void initMicrotexResources()
{
    Q_INIT_RESOURCE(microtex);
}

namespace {

const QChar kOpen(0xE000);
const qreal kPictureWidth = 260;
// Qt's Markdown reader drops an image it cannot load, so pictures stand in as these too.
const QChar kPictureOpen(0xE002);
const QChar kPictureClose(0xE003);
const QChar kClose(0xE001);

// MicroTeX reads its fonts and tables from files, so they are unpacked once from the app.
bool ready()
{
    static const bool ok = [] {
        initMicrotexResources();
        const QString from = QStringLiteral(":/microtex/res");
        const QString root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                             + QStringLiteral("/microtex/res");
        QDirIterator it(from, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString source = it.next();
            const QString target = root + source.mid(from.size());
            if (QFileInfo(target).size() == QFileInfo(source).size())
                continue;
            QDir().mkpath(QFileInfo(target).absolutePath());
            QFile::remove(target);
            if (!QFile::copy(source, target))
                return false;
        }
        // shortcut: MicroTeX opens files by narrow path, so a non-ASCII profile path on Windows
        // fails here and math shows as its source; move the unpacked folder if that is reported.
        try {
            tex::RES_BASE = QDir::toNativeSeparators(root).toStdString();
            tex::LaTeX::init(tex::RES_BASE);
        } catch (...) {
            return false;
        }
        return true;
    }();
    return ok;
}

bool slugChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('.') || c == QLatin1Char('-');
}

QString scan(const QString& text, RichText::Split& out, const QHash<QString, QString>& pathsBySlug, bool hardBreaks)
{
    QString result;
    const qsizetype n = text.size();
    auto addMath = [&](const QString& latex, bool display) {
        const QString mark = kOpen + QString::number(out.math.size()) + kClose;
        out.math << latex.trimmed();
        out.display << display;
        result += display ? QStringLiteral("\n\n") + mark + QStringLiteral("\n\n") : mark;
    };
    qsizetype i = 0;
    while (i < n) {
        const QChar c = text[i];
        if (c == QLatin1Char('\\') && i + 1 < n) {
            const QChar d = text[i + 1];
            if (d == QLatin1Char('[') || d == QLatin1Char('(')) {
                const QString closer = d == QLatin1Char('[') ? QStringLiteral("\\]") : QStringLiteral("\\)");
                const qsizetype end = text.indexOf(closer, i + 2);
                if (end > i + 2) {
                    addMath(text.mid(i + 2, end - i - 2), d == QLatin1Char('['));
                    i = end + 2;
                    continue;
                }
            }
            result += c;
            result += d;
            i += 2;
            continue;
        }
        if (c == QLatin1Char('`')) {
            qsizetype run = 0;
            while (i + run < n && text[i + run] == QLatin1Char('`'))
                ++run;
            const qsizetype end = text.indexOf(QString(run, QLatin1Char('`')), i + run);
            const qsizetype stop = end < 0 ? i + run : end + run;
            result += text.mid(i, stop - i);
            i = stop;
            continue;
        }
        if (c == QLatin1Char('$')) {
            if (i + 1 < n && text[i + 1] == QLatin1Char('$')) {
                const qsizetype end = text.indexOf(QStringLiteral("$$"), i + 2);
                if (end > i + 2) {
                    addMath(text.mid(i + 2, end - i - 2), true);
                    i = end + 2;
                    continue;
                }
                result += QStringLiteral("$$");
                i += 2;
                continue;
            }
            // Like Pandoc: "$5 and $10" is money, "$x$" is math.
            if (i + 1 < n && !text[i + 1].isSpace()) {
                qsizetype j = i + 1;
                qsizetype end = -1;
                while (j < n && text[j] != QLatin1Char('\n')) {
                    if (text[j] == QLatin1Char('\\')) {
                        j += 2;
                        continue;
                    }
                    if (text[j] == QLatin1Char('$')) {
                        if (!text[j - 1].isSpace() && !(j + 1 < n && text[j + 1].isDigit()))
                            end = j;
                        break;
                    }
                    ++j;
                }
                if (end > i + 1) {
                    addMath(text.mid(i + 1, end - i - 1), false);
                    i = end + 1;
                    continue;
                }
            }
        }
        if (c == QLatin1Char('!') && i + 1 < n && text[i + 1] == QLatin1Char('[')) {
            static const QRegularExpression picture(
                QStringLiteral("!\\[[^\\]\n]*\\]\\(image:([0-9a-f]{64}\\.(?:png|jpg|gif))\\)"));
            const QRegularExpressionMatch found =
                picture.match(text, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (found.hasMatch()) {
                result += kPictureOpen + found.captured(1) + kPictureClose;
                i = found.capturedEnd();
                continue;
            }
        }
        if (c == QLatin1Char('@') && !pathsBySlug.isEmpty()
            && (i == 0 || !(text[i - 1].isLetterOrNumber() || text[i - 1] == QLatin1Char('_') || text[i - 1] == QLatin1Char('@')))) {
            qsizetype j = i + 1;
            while (j < n && slugChar(text[j]))
                ++j;
            // A sentence may end right after the name.
            while (j > i + 1 && QStringLiteral("-_.").contains(text[j - 1]))
                --j;
            const QString slug = text.mid(i + 1, j - i - 1);
            const QString path = slug.isEmpty() ? QString() : pathsBySlug.value(slug.toLower());
            if (!path.isEmpty()) {
                result += QStringLiteral("[@%1](paper:%2)").arg(slug, QString::fromLatin1(QUrl::toPercentEncoding(path)));
                i = j;
                continue;
            }
        }
        if (c == QLatin1Char('\n') && hardBreaks)
            result += QStringLiteral("  ");
        result += c;
        ++i;
    }
    return result;
}

QImage padded(const QImage& image, qreal ascent, qreal halfX, qreal* height)
{
    // Qt centres an inline image on the x-height; pad it so the formula's baseline lands on the text's.
    const qreal dpr = image.devicePixelRatio();
    const qreal h = image.height() / dpr;
    const qreal descent = qMax(h - ascent, ascent - halfX);
    const qreal top = descent + halfX - ascent;
    *height = 2 * descent + halfX;
    QImage out(image.width(), int(std::ceil(*height * dpr)), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter painter(&out);
    painter.drawImage(QPointF(0, std::round(top * dpr)), image);
    painter.end();
    out.setDevicePixelRatio(dpr);
    return out;
}

}

namespace RichText {

Split split(const QString& text, const QHash<QString, QString>& pathsBySlug, bool hardBreaks)
{
    Split out;
    QString prose;
    auto flush = [&] {
        out.markdown += scan(prose, out, pathsBySlug, hardBreaks);
        prose.clear();
    };
    QString fence;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString& line = lines[i];
        const QString end = i + 1 < lines.size() ? QStringLiteral("\n") : QString();
        const QString trimmed = line.trimmed();
        if (fence.isEmpty() && (trimmed.startsWith(QLatin1String("```")) || trimmed.startsWith(QLatin1String("~~~")))) {
            flush();
            fence = trimmed.left(3);
            out.markdown += line + end;
        } else if (!fence.isEmpty()) {
            out.markdown += line + end;
            if (trimmed.startsWith(fence))
                fence.clear();
        } else {
            prose += line + end;
        }
    }
    flush();
    return out;
}

QImage math(const QString& latex, bool display, qreal pixelSize, const QColor& color, qreal dpr, qreal* ascent)
{
    struct Drawn
    {
        QImage image;
        qreal  ascent;
    };
    static QCache<QString, Drawn> cache(256);
    const QString key = QStringLiteral("%1|%2|%3|%4|%5").arg(latex).arg(display).arg(pixelSize).arg(color.rgba()).arg(dpr);
    if (const Drawn* known = cache.object(key)) {
        *ascent = known->ascent;
        return known->image;
    }
    if (latex.trimmed().isEmpty() || !ready())
        return {};

    const QString source = display ? latex : QStringLiteral("\\textstyle ") + latex;
    const float size = float(pixelSize * dpr);
    std::unique_ptr<tex::TeXRender> render;
    try {
        render.reset(tex::LaTeX::parse(source.toStdWString(), 100000, size, size / 3.f, color.rgba()));
    } catch (...) {
        return {};
    }
    if (!render || render->getWidth() <= 0 || render->getHeight() <= 0 || render->getWidth() > 8000
        || render->getHeight() > 4000)
        return {};

    QImage image(render->getWidth(), render->getHeight(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    tex::Graphics2D_qt graphics(&painter);
    render->draw(graphics, 0, 0);
    painter.end();
    image.setDevicePixelRatio(dpr);

    *ascent = render->getBaseline() * render->getHeight() / dpr;
    cache.insert(key, new Drawn{image, *ascent});
    return image;
}

void render(QTextDocument* doc, const QString& text, const QFont& font, const QColor& color, qreal dpr,
            const QHash<QString, QString>& pathsBySlug, bool hardBreaks)
{
    const Split parts = split(text, pathsBySlug, hardBreaks);
    doc->setMarkdown(parts.markdown, QTextDocument::MarkdownDialectGitHub);

    QTextCharFormat link;
    link.setForeground(QColor(0x8a, 0xb4, 0xff));
    link.setFontUnderline(false);
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.charFormat().isAnchor())
                continue;
            QTextCursor cursor(doc);
            cursor.setPosition(fragment.position());
            cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(link);
        }
    }
    // Attached pictures, at most kPictureWidth wide; a click on one opens it full size.
    static const QRegularExpression pictureMark(QStringLiteral("\\x{E002}([0-9a-f.a-z]+)\\x{E003}"));
    for (QTextCursor cursor = doc->find(pictureMark); !cursor.isNull(); cursor = doc->find(pictureMark, cursor)) {
        const QString file = cursor.selectedText().mid(1).chopped(1);
        const QImage picture(ImageStore::path(file));
        if (picture.isNull()) {
            QTextCharFormat waiting;
            waiting.setForeground(QColor(0x8a, 0x8d, 0x95));
            waiting.setFontItalic(true);
            cursor.insertText(QCoreApplication::translate("RichText", "[picture, downloading]"), waiting);
            continue;
        }
        const QString name = QStringLiteral("image:") + file;
        QSizeF size = picture.size();
        if (size.width() > kPictureWidth)
            size *= kPictureWidth / size.width();
        if (size.height() > kPictureWidth * 1.5)
            size *= kPictureWidth * 1.5 / size.height();
        doc->addResource(QTextDocument::ImageResource, QUrl(name), picture);
        QTextImageFormat format;
        format.setName(name);
        format.setWidth(size.width());
        format.setHeight(size.height());
        format.setAnchor(true);
        format.setAnchorHref(name);
        format.setToolTip(QCoreApplication::translate("RichText", "Open the picture"));
        cursor.insertImage(format);
    }

    if (parts.math.isEmpty())
        return;

    static const QRegularExpression mark(QStringLiteral("\\x{E000}(\\d+)\\x{E001}"));
    const qreal halfX = QFontMetricsF(font).xHeight() / 2;
    const qreal pixelSize = QFontInfo(font).pixelSize();
    QTextCursor found = doc->find(mark);
    while (!found.isNull()) {
        const int index = found.selectedText().mid(1).chopped(1).toInt();
        const QString latex = parts.math.value(index);
        const bool display = parts.display.value(index);
        qreal ascent = 0;
        const QImage image = math(latex, display, pixelSize * (display ? 1.3 : 1.15), color, dpr, &ascent);
        if (image.isNull()) {
            QTextCharFormat code = found.charFormat();
            code.setFontFixedPitch(true);
            code.setFontFamilies({QStringLiteral("monospace")});
            const QString dollars = display ? QStringLiteral("$$") : QStringLiteral("$");
            found.insertText(dollars + latex + dollars, code);
        } else {
            qreal height = 0;
            const QImage shown = padded(image, ascent, halfX, &height);
            const QString name = QStringLiteral("math:%1").arg(
                qHash(QStringLiteral("%1|%2|%3|%4|%5").arg(latex).arg(display).arg(pixelSize).arg(color.rgba()).arg(dpr * 1000 + halfX)));
            doc->addResource(QTextDocument::ImageResource, QUrl(name), shown);
            QTextImageFormat format;
            format.setName(name);
            format.setWidth(shown.width() / shown.devicePixelRatio());
            format.setHeight(height);
            format.setVerticalAlignment(QTextCharFormat::AlignMiddle);
            format.setFont(font);
            found.insertImage(format);
            if (display) {
                QTextBlockFormat block = found.blockFormat();
                block.setAlignment(Qt::AlignHCenter);
                found.setBlockFormat(block);
            }
        }
        found = doc->find(mark, found);
    }
}

}
