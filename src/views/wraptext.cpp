#include "wraptext.h"
#include "utils/imagestore.h"
#include "utils/richtext.h"

#include <QAbstractTextDocumentLayout>
#include <QDesktopServices>
#include <QResizeEvent>
#include <QTextDocument>
#include <cmath>
#include <memory>

WrapText::WrapText(QWidget* parent)
    : QTextBrowser(parent)
{
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setOpenLinks(false);
    setContextMenuPolicy(Qt::DefaultContextMenu);
    viewport()->setAutoFillBackground(false);
    viewport()->setCursor(Qt::IBeamCursor);
    document()->setDocumentMargin(0);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    connect(document(), &QTextDocument::contentsChanged, this, [this] {
        m_heights.clear();
        updateGeometry();
    });
    connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (url.scheme().startsWith(QLatin1String("http")))
            QDesktopServices::openUrl(url);
        else if (url.scheme() == QLatin1String("image"))
            QDesktopServices::openUrl(QUrl::fromLocalFile(ImageStore::path(url.path())));
        else
            emit linkActivated(url.toString());
    });
}

void WrapText::setRichText(const QString& text, const QHash<QString, QString>& pathsBySlug, bool hardBreaks)
{
    m_rich = text;
    m_slugs = pathsBySlug;
    m_hardBreaks = hardBreaks;
    if (!m_isRich)
        connect(ImageStore::instance(), &ImageStore::ready, this, [this](const QString& name) {
            if (m_rich.contains(name))
                renderRich();
        });
    m_isRich = true;
    renderRich();
}

void WrapText::renderRich()
{
    RichText::render(document(), m_rich, font(), palette().color(QPalette::Text), devicePixelRatioF(), m_slugs,
                     m_hardBreaks);
}

void WrapText::changeEvent(QEvent* event)
{
    QTextBrowser::changeEvent(event);
    // Math is drawn in the text colour, which a style sheet sets only once the widget is polished.
    if (m_isRich && (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange))
        renderRich();
}

int WrapText::heightForWidth(int width) const
{
    if (const auto known = m_heights.constFind(width); known != m_heights.cend())
        return *known;
    const std::unique_ptr<QTextDocument> copy(document()->clone());
    copy->setDefaultFont(font());
    copy->setTextWidth(qMax(1, width));
    const int height = int(std::ceil(copy->size().height())) + 1;
    m_heights.insert(width, height);
    return height;
}

QSize WrapText::sizeHint() const
{
    const int width = this->width() > 0 ? this->width() : 240;
    return {width, heightForWidth(width)};
}

QSize WrapText::minimumSizeHint() const
{
    return {24, heightForWidth(width() > 0 ? width() : 240)};
}

void WrapText::resizeEvent(QResizeEvent* event)
{
    QTextBrowser::resizeEvent(event);
    if (event->size().width() != event->oldSize().width())
        updateGeometry();
}
