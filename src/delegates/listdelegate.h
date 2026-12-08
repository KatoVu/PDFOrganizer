#pragma once
#include <QStyledItemDelegate>

/**
 * @brief Paints the library table: the name cell with its page thumbnail, sync
 * badge and tags, and the other cells as quiet single-line text.
 */
class ListDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    static constexpr int kRowHeight = 44;

    explicit ListDelegate(QObject* parent = nullptr);

    void  paint   (QPainter* painter, const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index)  const override;

    /// A tag's own hue, kept to a small dot so many tags never shout.
    static QColor tagColor(const QString& tag);

private:
    void paintName(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index, bool selected) const;
};
