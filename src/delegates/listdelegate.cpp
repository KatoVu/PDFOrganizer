#include "listdelegate.h"
#include "models/pdfmodel.h"
#include "delegates/syncbadge.h"
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>

namespace {

constexpr int kPad = 10;
const QColor kText(0xe0, 0xe3, 0xe8);
const QColor kMuted(0xa4, 0xa7, 0xae);
const QColor kSelected(0x2b, 0x40, 0x60);
const QColor kRule(0x27, 0x29, 0x2e);

QFont sized(const QFont& base, qreal points, QFont::Weight weight = QFont::Normal)
{
    QFont f = base;
    f.setPointSizeF(points);
    f.setWeight(weight);
    return f;
}

}

ListDelegate::ListDelegate(QObject* parent)
    : QStyledItemDelegate(parent)
{}

QSize ListDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const
{
    return {-1, kRowHeight};
}

QColor ListDelegate::tagColor(const QString& tag)
{
    return QColor::fromHsl(static_cast<int>(qHash(tag.toLower()) % 360), 150, 150);
}

void ListDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                         const QModelIndex& index) const
{
    const bool selected = option.state & QStyle::State_Selected;
    painter->save();
    painter->fillRect(option.rect, selected ? kSelected : QColor(0x1e, 0x20, 0x24));
    painter->setPen(kRule);
    painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());

    // A removal can still fail, so the row fades rather than leaving.
    if (index.data(PdfModel::PendingRemovalRole).toBool())
        painter->setOpacity(0.45);

    if (index.column() == PdfModel::ColFileName) {
        paintName(painter, option, index, selected);
    } else {
        const QFont font = sized(option.font, 8.5);
        painter->setFont(font);
        painter->setPen(selected ? kText : kMuted);
        const QRect text = option.rect.adjusted(kPad, 0, -kPad, 0);
        const Qt::Alignment align = Qt::AlignVCenter
            | (index.column() == PdfModel::ColSize ? Qt::AlignRight : Qt::AlignLeft);
        painter->drawText(text, align,
                          QFontMetrics(font).elidedText(index.data().toString(), Qt::ElideMiddle, text.width()));
    }
    painter->restore();
}

void ListDelegate::paintName(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index, bool selected) const
{
    const QRect rect = option.rect;
    p->setRenderHint(QPainter::Antialiasing);
    p->setRenderHint(QPainter::SmoothPixmapTransform);

    const QRect page(rect.left() + kPad, rect.top() + (rect.height() - 32) / 2, 24, 32);
    QPainterPath clip;
    clip.addRoundedRect(page, 3, 3);
    p->save();
    p->setClipPath(clip);
    const QPixmap thumb = qvariant_cast<QPixmap>(index.data(PdfModel::ThumbnailRole));
    if (!thumb.isNull()) {
        const QPixmap scaled = thumb.scaled(page.size() * p->device()->devicePixelRatioF(),
                                            Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        p->drawPixmap(page, scaled, QRect(QPoint(0, 0), scaled.size()));
    } else {
        p->fillRect(page, QColor(0x2d, 0x30, 0x35));
        p->setPen(QColor(0x3e, 0x41, 0x47));
        for (int line = 0; line < 4; ++line)
            p->drawLine(page.left() + 5, page.top() + 8 + line * 5, page.right() - 5 - (line == 3 ? 6 : 0),
                        page.top() + 8 + line * 5);
    }
    p->restore();
    SyncBadge::paint(p, page, static_cast<PdfModel::SyncState>(index.data(PdfModel::SyncStateRole).toInt()),
                     index.data(PdfModel::PendingMetaRole).toBool());

    const int left = page.right() + kPad;
    const int width = rect.right() - kPad - left;
    const QStringList tags = index.data(PdfModel::TagsRole).toStringList();

    QFont nameFont = sized(option.font, 9, QFont::Medium);
    nameFont.setStrikeOut(index.data(PdfModel::PendingRemovalRole).toBool());
    const QFontMetrics nameMetrics(nameFont);
    const int nameTop = tags.isEmpty() ? rect.top() + (rect.height() - nameMetrics.height()) / 2 : rect.top() + 5;
    p->setFont(nameFont);
    p->setPen(kText);
    p->drawText(QRect(left, nameTop, width, nameMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                nameMetrics.elidedText(index.data(PdfModel::FileNameRole).toString(), Qt::ElideMiddle, width));
    if (tags.isEmpty())
        return;

    const QFont tagFont = sized(option.font, 8);
    const QFontMetrics tagMetrics(tagFont);
    p->setFont(tagFont);
    int x = left;
    const int y = nameTop + nameMetrics.height() + 2;
    const int h = tagMetrics.height() + 2;
    for (const QString& tag : tags) {
        const int w = tagMetrics.horizontalAdvance(tag) + 20;
        if (x + w > left + width) {
            p->setPen(kMuted);
            p->drawText(QRect(x, y, left + width - x, h), Qt::AlignLeft | Qt::AlignVCenter,
                        QStringLiteral("+%1").arg(tags.size() - tags.indexOf(tag)));
            break;
        }
        QPainterPath pill;
        pill.addRoundedRect(QRectF(x, y, w, h), h / 2.0, h / 2.0);
        p->fillPath(pill, selected ? QColor(0x35, 0x4c, 0x70) : QColor(0x2a, 0x2d, 0x33));
        p->setPen(Qt::NoPen);
        p->setBrush(tagColor(tag));
        p->drawEllipse(QPointF(x + 8, y + h / 2.0), 2.5, 2.5);
        p->setPen(QColor(0xc8, 0xcb, 0xd0));
        p->drawText(QRect(x + 13, y, w - 15, h), Qt::AlignLeft | Qt::AlignVCenter, tag);
        x += w + 4;
    }
}
