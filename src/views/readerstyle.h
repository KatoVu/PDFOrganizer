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
};

QIcon icon(Icon which);

/// Stable mark color for a user; -1 (signed out) gets the first hue.
QColor authorColor(int userId);

QString styleSheet();

}
