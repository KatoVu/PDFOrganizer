#pragma once
#include <QColor>
#include <QIcon>

namespace ReaderStyle {

enum class Icon {
    Select,
    Highlight,
    Underline,
    Note,
    Pen,
    Eraser,
    ZoomIn,
    ZoomOut,
    Search,
    PanelLeft,
    PanelRight,
    Close,
    Up,
    Down,
    Right,
    Focus,
    More,
    Comments,
    Sparkle,
    Info,
    Graph,
    Open,
    List,
    Grid,
    Add,
    Papers,
    Clock,
    Unread,
    Tag,
    Bookmark,
    Area,
};

QIcon icon(Icon which);

/// Stable mark color for a user; -1 (signed out) gets the first hue.
QColor authorColor(int userId);

struct Swatch
{
    QString name;
    QColor  color;
};
/// The colors a highlight, underline, drawing or note can take.
const QList<Swatch>& markColors();
/// A filled dot of @p color, ringed when @p current.
QIcon swatchIcon(const QColor& color, bool current = false);

QString styleSheet();

}
