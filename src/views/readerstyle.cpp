#include "readerstyle.h"

#include <QAction>
#include <QLineEdit>

#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>

namespace ReaderStyle {

namespace {

QPainterPath polyline(std::initializer_list<QPointF> points, bool closed = false)
{
    QPainterPath path;
    auto it = points.begin();
    path.moveTo(*it);
    for (++it; it != points.end(); ++it)
        path.lineTo(*it);
    if (closed)
        path.closeSubpath();
    return path;
}

QPainterPath pathFor(Icon which)
{
    QPainterPath p;
    switch (which) {
    case Icon::Select:
        return polyline({{6, 3}, {6, 19}, {10.5, 14.8}, {13.4, 21}, {16, 19.8}, {13.2, 13.8}, {19, 13.6}}, true);
    case Icon::Highlight:
        p.addPath(polyline({{14.5, 3.5}, {20.5, 9.5}, {11, 19}, {5, 13}}, true));
        p.addPath(polyline({{5, 13}, {3.5, 19.5}, {4.5, 20.5}, {11, 19}}));
        p.addPath(polyline({{13, 21}, {21, 21}}));
        return p;
    case Icon::Underline:
        p.moveTo(7, 4);
        p.lineTo(7, 11);
        p.arcTo(QRectF(7, 6, 10, 10), 180, 180);
        p.lineTo(17, 4);
        p.addPath(polyline({{5, 20}, {19, 20}}));
        return p;
    case Icon::Note:
        p.addRoundedRect(QRectF(4, 4, 16, 12.5), 2.5, 2.5);
        p.addPath(polyline({{8, 16.5}, {8, 20.5}, {12.5, 16.5}}));
        p.addPath(polyline({{8, 8.5}, {16, 8.5}}));
        p.addPath(polyline({{8, 12}, {13, 12}}));
        return p;
    case Icon::Pen:
        p.addPath(polyline({{16.5, 3.5}, {20.5, 7.5}, {8, 20}, {4, 20}, {4, 16}}, true));
        p.addPath(polyline({{14, 6}, {18, 10}}));
        return p;
    case Icon::Eraser:
        p.addPath(polyline({{8.5, 20}, {3.5, 15}, {14, 4.5}, {20.5, 11}, {11.5, 20}}, true));
        p.addPath(polyline({{8.5, 9.5}, {15, 16}}));
        p.addPath(polyline({{11.5, 20}, {20, 20}}));
        return p;
    case Icon::ZoomIn:
        p.addPath(polyline({{12, 5}, {12, 19}}));
        p.addPath(polyline({{5, 12}, {19, 12}}));
        return p;
    case Icon::ZoomOut:
        return polyline({{5, 12}, {19, 12}});
    case Icon::Search:
        p.addEllipse(QPointF(10.5, 10.5), 6, 6);
        p.addPath(polyline({{15, 15}, {20, 20}}));
        return p;
    case Icon::PanelLeft:
        p.addRoundedRect(QRectF(3, 4.5, 18, 15), 2.5, 2.5);
        p.addPath(polyline({{9, 4.5}, {9, 19.5}}));
        return p;
    case Icon::PanelRight:
        p.addRoundedRect(QRectF(3, 4.5, 18, 15), 2.5, 2.5);
        p.addPath(polyline({{15, 4.5}, {15, 19.5}}));
        return p;
    case Icon::Close:
        p.addPath(polyline({{6.5, 6.5}, {17.5, 17.5}}));
        p.addPath(polyline({{17.5, 6.5}, {6.5, 17.5}}));
        return p;
    case Icon::Up:
        return polyline({{6, 15}, {12, 9}, {18, 15}});
    case Icon::Down:
        return polyline({{6, 9}, {12, 15}, {18, 9}});
    case Icon::Right:
        return polyline({{9, 6}, {15, 12}, {9, 18}});
    case Icon::Focus:
        p.addPath(polyline({{4, 9}, {4, 4}, {9, 4}}));
        p.addPath(polyline({{15, 4}, {20, 4}, {20, 9}}));
        p.addPath(polyline({{20, 15}, {20, 20}, {15, 20}}));
        p.addPath(polyline({{9, 20}, {4, 20}, {4, 15}}));
        return p;
    case Icon::More:
        p.addEllipse(QPointF(5.5, 12), 0.9, 0.9);
        p.addEllipse(QPointF(12, 12), 0.9, 0.9);
        p.addEllipse(QPointF(18.5, 12), 0.9, 0.9);
        return p;
    case Icon::Comments:
        p.moveTo(7, 18.5);
        p.lineTo(4, 21);
        p.lineTo(4, 7);
        p.quadTo(4, 4, 7, 4);
        p.lineTo(17, 4);
        p.quadTo(20, 4, 20, 7);
        p.lineTo(20, 15.5);
        p.quadTo(20, 18.5, 17, 18.5);
        p.closeSubpath();
        return p;
    case Icon::Sparkle:
        p.addPath(polyline({{10, 3.5}, {11.6, 8.4}, {16.5, 10}, {11.6, 11.6}, {10, 16.5}, {8.4, 11.6}, {3.5, 10},
                            {8.4, 8.4}}, true));
        p.addPath(polyline({{17.5, 14.5}, {18.3, 16.7}, {20.5, 17.5}, {18.3, 18.3}, {17.5, 20.5}, {16.7, 18.3},
                            {14.5, 17.5}, {16.7, 16.7}}, true));
        return p;
    case Icon::Info:
        p.addEllipse(QPointF(12, 12), 8.5, 8.5);
        p.addPath(polyline({{12, 11}, {12, 16.5}}));
        p.addEllipse(QPointF(12, 7.8), 0.6, 0.6);
        return p;
    case Icon::Graph:
        p.addEllipse(QPointF(6, 7), 2.2, 2.2);
        p.addEllipse(QPointF(18, 6), 2.2, 2.2);
        p.addEllipse(QPointF(12, 17.5), 2.6, 2.6);
        p.addPath(polyline({{7.6, 8.6}, {10.5, 15.4}}));
        p.addPath(polyline({{16.6, 7.8}, {13.5, 15.3}}));
        p.addPath(polyline({{8.2, 6.8}, {15.8, 6.2}}));
        return p;
    case Icon::Open:
        p.addPath(polyline({{3.5, 18.5}, {3.5, 5.5}, {9, 5.5}, {11, 7.5}, {18.5, 7.5}, {18.5, 10}}));
        p.addPath(polyline({{3.5, 18.5}, {6.5, 10.5}, {21, 10.5}, {18, 18.5}}, true));
        return p;
    case Icon::List:
        for (const qreal y : {6.5, 12.0, 17.5}) {
            p.addEllipse(QPointF(5, y), 0.7, 0.7);
            p.addPath(polyline({{9, y}, {20, y}}));
        }
        return p;
    case Icon::Grid:
        p.addRoundedRect(QRectF(4, 4, 6.5, 6.5), 1.5, 1.5);
        p.addRoundedRect(QRectF(13.5, 4, 6.5, 6.5), 1.5, 1.5);
        p.addRoundedRect(QRectF(4, 13.5, 6.5, 6.5), 1.5, 1.5);
        p.addRoundedRect(QRectF(13.5, 13.5, 6.5, 6.5), 1.5, 1.5);
        return p;
    case Icon::Add:
        p.addPath(polyline({{12, 5}, {12, 19}}));
        p.addPath(polyline({{5, 12}, {19, 12}}));
        return p;
    case Icon::Papers:
        p.addPath(polyline({{8, 3.5}, {15, 3.5}, {19, 7.5}, {19, 17.5}, {8, 17.5}}, true));
        p.addPath(polyline({{15, 3.5}, {15, 7.5}, {19, 7.5}}));
        p.addPath(polyline({{5, 7}, {5, 20.5}, {15.5, 20.5}}));
        return p;
    case Icon::Clock:
        p.addEllipse(QPointF(12, 12), 8.5, 8.5);
        p.addPath(polyline({{12, 7}, {12, 12}, {15.5, 14}}));
        return p;
    case Icon::Unread:
        p.addPath(polyline({{6, 3.5}, {14, 3.5}, {18.5, 8}, {18.5, 20.5}, {6, 20.5}}, true));
        p.addEllipse(QPointF(12.2, 13.5), 2.4, 2.4);
        return p;
    case Icon::Tag:
        p.addPath(polyline({{3.5, 3.5}, {11.5, 3.5}, {20.5, 12.5}, {12.5, 20.5}, {3.5, 11.5}}, true));
        p.addEllipse(QPointF(8, 8), 1.3, 1.3);
        return p;
    case Icon::Bookmark:
        return polyline({{6.5, 3.5}, {17.5, 3.5}, {17.5, 20.5}, {12, 16}, {6.5, 20.5}}, true);
    case Icon::Area:
        // Crop corners round a picture: a screenshot of part of the page.
        p.addPath(polyline({{4, 9}, {4, 4}, {9, 4}}));
        p.addPath(polyline({{15, 4}, {20, 4}, {20, 9}}));
        p.addPath(polyline({{20, 15}, {20, 20}, {15, 20}}));
        p.addPath(polyline({{9, 20}, {4, 20}, {4, 15}}));
        p.addPath(polyline({{8, 16}, {11, 12}, {13, 14}, {14.5, 12.5}, {16.5, 16}}));
        return p;
    }
    return p;
}

bool darkTheme()
{
    return qApp->styleSheet().contains(QLatin1String("#1e2024"));
}

QColor colorFor(QIcon::Mode mode, QIcon::State state)
{
    const bool dark = darkTheme();
    if (mode == QIcon::Disabled)
        return dark ? QColor(0x5a, 0x5d, 0x65) : QColor(0xa0, 0xa3, 0xa8);
    if (state == QIcon::On)
        return dark ? QColor(0x6e, 0xa8, 0xff) : QColor(0x1f, 0x5f, 0xd6);
    if (mode == QIcon::Active)
        return dark ? QColor(0xe0, 0xe3, 0xe8) : QColor(0x1e, 0x20, 0x24);
    return dark ? QColor(0xb0, 0xb3, 0xb8) : QApplication::palette().color(QPalette::ButtonText);
}

class StrokeIconEngine : public QIconEngine
{
public:
    explicit StrokeIconEngine(Icon which) : m_which(which) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
    {
        const qreal side = qMin(rect.width(), rect.height());
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->translate(rect.center().x() - side / 2 + 0.5, rect.center().y() - side / 2 + 0.5);
        painter->scale(side / 24.0, side / 24.0);
        QPen pen(colorFor(mode, state), 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter->setPen(pen);
        painter->setBrush(m_which == Icon::Bookmark && state == QIcon::On ? QBrush(pen.color()) : Qt::NoBrush);
        painter->drawPath(pathFor(m_which));
        painter->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        QPixmap pix(size * scale);
        pix.setDevicePixelRatio(scale);
        pix.fill(Qt::transparent);
        QPainter painter(&pix);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return pix;
    }

    QIconEngine* clone() const override { return new StrokeIconEngine(m_which); }

private:
    Icon m_which;
};

}

QIcon icon(Icon which)
{
    return QIcon(new StrokeIconEngine(which));
}

void clearButton(QLineEdit* edit)
{
    edit->setClearButtonEnabled(true);
    if (auto* clear = edit->findChild<QAction*>(QStringLiteral("_q_qlineeditclearaction")))
        clear->setIcon(icon(Icon::Close));
}

QColor authorColor(int userId)
{
    static const QColor hues[] = {
        QColor(0xf5, 0xc2, 0x1b),
        QColor(0x4d, 0x8e, 0xff),
        QColor(0x3f, 0xbf, 0x6f),
        QColor(0xff, 0x6b, 0xa8),
        QColor(0xff, 0x8a, 0x3d),
        QColor(0xa0, 0x7b, 0xff),
        QColor(0x22, 0xb8, 0xc8),
        QColor(0xff, 0x5a, 0x5a),
    };
    if (userId < 0)
        return hues[0];
    return hues[(static_cast<quint32>(userId) * 2654435761u >> 16) % 8];
}

const QList<Swatch>& markColors()
{
    static const QList<Swatch> colors{
        {QObject::tr("Yellow"), QColor(0xff, 0xd4, 0x00)},
        {QObject::tr("Red"), QColor(0xff, 0x66, 0x66)},
        {QObject::tr("Green"), QColor(0x5f, 0xb2, 0x36)},
        {QObject::tr("Blue"), QColor(0x2e, 0xa8, 0xe5)},
        {QObject::tr("Purple"), QColor(0xa2, 0x8a, 0xe5)},
    };
    return colors;
}

QIcon swatchIcon(const QColor& color, bool current)
{
    QIcon icon;
    for (const qreal scale : {1.0, 2.0}) {
        QPixmap pix(QSize(18, 18) * scale);
        pix.setDevicePixelRatio(scale);
        pix.fill(Qt::transparent);
        QPainter painter(&pix);
        painter.setRenderHint(QPainter::Antialiasing);
        if (current) {
            painter.setPen(QPen(QColor(0xe0, 0xe3, 0xe8), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(QRectF(1, 1, 16, 16));
        }
        painter.setPen(QPen(color.darker(130), 1));
        painter.setBrush(color);
        painter.drawEllipse(QRectF(4, 4, 10, 10));
        icon.addPixmap(pix);
    }
    return icon;
}

QString styleSheet()
{
    return QStringLiteral(R"(
        QWidget#readerStrip {
            background: #1e2024;
            border-bottom: 1px solid #27292e;
        }
        QLabel#readerTitle { color: #b0b3b8; font-size: 9pt; }
        QLabel#readerPageLabel { color: #8a8d95; font-size: 8pt; }
        QToolButton#readerStripButton::menu-indicator { image: none; width: 0; }
        QToolButton#readerStripButton, QToolButton#readerPillButton {
            background: transparent;
            border: none;
            border-radius: 6px;
            padding: 4px;
        }
        QToolButton#readerStripButton:hover, QToolButton#readerPillButton:hover {
            background: #2d3035;
        }
        QToolButton#readerStripButton:checked, QToolButton#readerPillButton:checked {
            background: #2b4060;
        }
        QFrame#readerPill, QFrame#readerPopover, QFrame#readerSearch {
            background: #27292e;
            border: 1px solid #3a3d42;
            border-radius: 10px;
        }
        QFrame#readerPillDivider { background: #3a3d42; }
        QToolButton#readerZoomLabel {
            background: transparent;
            border: none;
            color: #b0b3b8;
            font-size: 8pt;
            min-width: 44px;
            padding: 4px 2px;
        }
        QToolButton#readerZoomLabel:hover { color: #e0e3e8; }
        QPushButton#readerPopoverButton {
            background: transparent;
            border: none;
            border-radius: 6px;
            padding: 5px 10px;
            color: #e0e3e8;
        }
        QPushButton#readerPopoverButton:hover { background: #2b4060; color: #ffffff; }
        QToolButton#readerSwatch {
            background: transparent;
            border: none;
            border-radius: 6px;
            padding: 3px;
        }
        QToolButton#readerSwatch:hover { background: #33363c; }
        QFrame#readerPopoverDivider { background: #3a3d42; }
        QFrame#readerSearch QLineEdit {
            background: transparent;
            border: none;
            padding: 3px 4px;
            min-width: 200px;
        }
        QFrame#readerSearch QLabel, QFrame#readerPill QLabel, QFrame#readerPopover QLabel {
            background: transparent;
        }
        QLabel#readerSearchCount { color: #8a8d95; font-size: 8pt; padding: 0 4px; }
        QLabel#readerStatus { color: #8a8d95; font-size: 8pt; padding: 0 6px; }
        QLabel#readerToast {
            background: #27292e;
            color: #e0e3e8;
            border: 1px solid #3a3d42;
            border-radius: 8px;
            padding: 6px 12px;
        }
        QFrame#readerShortcuts {
            background: #23252a;
            border: 1px solid #3a3d42;
            border-radius: 12px;
        }
        QFrame#readerShortcuts QWidget { background: transparent; }
        QFrame#readerShortcuts QLabel { color: #c4c7cc; }
        QLabel#readerShortcutsHeading { color: #e0e3e8; font-weight: 600; padding-bottom: 4px; }
        QLabel#readerShortcutsFooter { color: #8a8d95; font-size: 8pt; }
        QLabel#readerShortcutsKey {
            color: #e0e3e8;
            background: #2f3237;
            border: 1px solid #3a3d42;
            border-radius: 4px;
            padding: 1px 6px;
            font-size: 8pt;
        }
        QTabWidget#readerDrawer { background: #1b1d21; }
        QTabWidget#readerDrawer::pane { border: none; border-right: 1px solid #2d3035; }
        QTabWidget#readerDrawer QTabBar { background: #1b1d21; }
        QTabWidget#readerDrawer QTabBar::tab {
            background: transparent;
            color: #8a8d95;
            padding: 7px 12px;
            border: none;
            border-bottom: 2px solid transparent;
        }
        QTabWidget#readerDrawer QTabBar::tab:selected {
            color: #e0e3e8;
            border-bottom: 2px solid #4d8eff;
        }
        QTabWidget#readerDrawer QTabBar::tab:hover { color: #e0e3e8; }
        QTreeView#readerOutline, QListWidget#readerThumbs, QTreeWidget#readerBookmarks {
            background: #1b1d21;
            border: none;
            outline: none;
        }
        QTabWidget#readerDrawer QStackedWidget, QTabWidget#readerDrawer QLabel#readerEmpty { background: #1b1d21; }
        QTreeView#readerOutline::item, QTreeWidget#readerBookmarks::item { padding: 5px 4px; color: #b0b3b8; }
        QTreeView#readerOutline::item:hover, QTreeWidget#readerBookmarks::item:hover { color: #e0e3e8; }
        QTreeView#readerOutline::item:selected, QTreeWidget#readerBookmarks::item:selected {
            background: #2b4060;
            color: #e0e3e8;
        }
        QTreeWidget#readerBookmarks { padding: 4px 6px; }
        QTreeWidget#readerBookmarks QLineEdit { background: #27292e; border: 1px solid #4d8eff; padding: 1px 3px; }
        QLabel#readerEmpty { color: #8a8d95; padding: 16px; }
        QTabWidget#readerTabs::pane { border: none; }
        QTabWidget#readerTabs QTabBar::tab {
            background: #1e2024;
            color: #8a8d95;
            padding: 6px 14px;
            border: none;
            border-right: 1px solid #27292e;
            max-width: 240px;
        }
        QTabWidget#readerTabs QTabBar::tab:selected { background: #27292e; color: #e0e3e8; }
        QTabWidget#readerTabs QTabBar::tab:hover { color: #e0e3e8; }
        PageView { qproperty-groundColor: #1e2024; }
        QLabel#readerAvatar {
            color: #1e2024;
            border-radius: 10px;
            font-size: 8pt;
            font-weight: 600;
        }
        QWidget#threadPanel, QWidget#threadBar, QWidget#threadList, QScrollArea#threadScroll {
            background: #1e2024;
        }
        QToolButton#threadToggle {
            background: transparent;
            border: 1px solid #3a3d42;
            border-radius: 5px;
            padding: 4px 9px;
            color: #b0b3b8;
        }
        QToolButton#threadToggle:hover { color: #e0e3e8; border-color: #4a4d52; }
        QToolButton#threadToggle:checked { background: #2b4060; border-color: #3d5f8f; color: #e0e3e8; }
        QFrame#threadComposer { background: #24262b; border-bottom: 1px solid #33363c; }
        QFrame#threadComposer QLabel, QFrame#threadCard QLabel, QWidget#threadEntry { background: transparent; }
        QLineEdit#threadSearch {
            background: #27292e;
            border: 1px solid #33363c;
            border-radius: 6px;
            padding: 5px 6px;
            color: #e0e3e8;
        }
        QLineEdit#threadSearch:focus { border-color: #4d8eff; }
        QComboBox#threadFilter {
            background: transparent;
            border: 1px solid #3a3d42;
            border-radius: 5px;
            padding: 3px 8px;
            color: #b0b3b8;
        }
        QComboBox#threadFilter:hover { color: #e0e3e8; border-color: #4a4d52; }
        QComboBox#threadFilter::drop-down { border: none; width: 14px; }
        QLabel#threadPageHeader {
            color: #8a8d95;
            font-size: 8pt;
            font-weight: 600;
            padding: 8px 2px 0 2px;
            background: transparent;
        }
        QFrame#threadCard {
            background: #24262b;
            border: 1px solid #2b2e33;
            border-radius: 8px;
        }
        QFrame#threadCard:hover { border-color: #3a3d42; }
        QFrame#threadCard[focused="true"] { background: #272a30; border-color: #3d5f8f; }
        QFrame#threadRule { background: #33363c; border: none; }
        QLabel#threadAvatar { color: #1e2024; font-size: 8pt; font-weight: 700; }
        QLabel#threadAuthor { color: #e0e3e8; font-weight: 600; font-size: 9pt; }
        QLabel#threadMeta { color: #8a8d95; font-size: 8pt; }
        QLabel#threadPending, QLabel#threadStale { color: #d0a24c; font-size: 8pt; }
        QLabel#threadResolved { color: #7fbf8a; font-size: 8pt; }
        QLabel#threadQuote {
            color: #c9ccd2;
            background: #2a2d33;
            border-radius: 5px;
            padding: 6px 9px;
        }
        #threadBody { color: #e6e8ec; font-size: 10pt; background: transparent; border: none; }
        QPlainTextEdit#threadEditor {
            background: #2d3035;
            border: 1px solid #474b52;
            border-radius: 6px;
            padding: 4px;
            color: #e0e3e8;
        }
        QFrame#threadPopup {
            background: #24262b;
            border: 1px solid #3f434a;
            border-radius: 10px;
        }
        QFrame#threadPopup QWidget#threadPanel, QFrame#threadPopup QWidget#threadList,
        QFrame#threadPopup QScrollArea#threadScroll, QWidget#threadPopupHeader { background: transparent; }
        QFrame#threadPopup QFrame#threadCard, QFrame#threadPopup QFrame#threadComposer {
            background: transparent;
            border: none;
        }
        QLabel#threadPopupTitle { color: #8a8d95; font-size: 8pt; font-weight: 600; background: transparent; }
        QListView#mentionPopup {
            background: #27292e;
            border: 1px solid #3f434a;
            border-radius: 6px;
            color: #e0e3e8;
            padding: 3px;
            outline: none;
        }
        QListView#mentionPopup::item { padding: 4px 8px; border-radius: 4px; }
        QListView#mentionPopup::item:selected { background: #2b4060; color: #e0e3e8; }
        QPlainTextEdit#threadEditor:focus { border-color: #4d8eff; }
        QWidget#threadPictureStrip { background: transparent; }
        QFrame#askSignedOut { background: #2a2820; border-bottom: 1px solid #3a3d42; }
        QFrame#askSignedOut QLabel { color: #d8c99a; background: transparent; }
        QToolButton#threadPicture {
            background: #2a2d33;
            border: 1px solid #3f434a;
            border-radius: 6px;
            color: #8a8d95;
        }
        QToolButton#threadPicture:hover { border-color: #5a5e66; }
        QToolButton#threadPictureRemove {
            background: rgba(20, 21, 24, 210);
            border: none;
            border-radius: 9px;
        }
        QToolButton#threadPictureRemove:hover { background: #c0392b; }
        QPushButton#threadAction {
            background: transparent;
            border: none;
            border-radius: 5px;
            padding: 3px 7px;
            color: #8a8d95;
            font-size: 8pt;
        }
        QPushButton#threadAction:hover { background: #2d3035; color: #e0e3e8; }
        QPushButton#threadPost {
            background: #2b4060;
            border: 1px solid #3d5f8f;
            border-radius: 5px;
            padding: 4px 12px;
            color: #e0e3e8;
        }
        QPushButton#threadPost:hover { background: #34507a; }
        QPushButton#threadPost:disabled { background: #2a2d33; border-color: #33363c; color: #6a6d75; }
        QPushButton#threadAction:disabled { color: #6a6d75; }
        QWidget#askPanel, QFrame#askSetup { background: #1e2024; }
        QFrame#askSetup QLabel { background: transparent; }
        QLabel#askTitle { color: #e0e3e8; font-weight: 600; font-size: 11pt; background: transparent; }
        #askBody { color: #e0e3e8; font-size: 10pt; background: transparent; border: none; }
        QLabel#askError { color: #ff8a80; font-size: 8pt; background: transparent; }
        QLabel#askDone { color: #7fbf8a; font-size: 8pt; background: transparent; }
        QPushButton#askCta {
            background: #4d8eff;
            color: #ffffff;
            border: none;
            border-radius: 7px;
            padding: 8px 14px;
            font-weight: 600;
        }
        QPushButton#askCta:hover { background: #659dff; }
        QPushButton#askCta:pressed { background: #3f7be6; }
        QPushButton#askCta:disabled { background: #2b3a55; color: #a9b4c8; }
        QPushButton#askStarter {
            background: #24262b;
            border: 1px solid #2d3035;
            border-radius: 8px;
            padding: 8px 10px;
            text-align: left;
            color: #d4d7dc;
        }
        QPushButton#askStarter:hover { background: #272a30; border-color: #3d5f8f; color: #e0e3e8; }
        QFrame#askNote { background: #24262b; border: 1px solid #3d5f8f; border-radius: 8px; }
        QFrame#askNote QLabel { background: transparent; }
        QFrame#askComposer { background: #1e2024; border-top: 1px solid #2d3035; }
        QFrame#askComposer QLabel { background: transparent; }
        QLabel#askQuestion {
            background: #2b4060;
            color: #e0e3e8;
            border-radius: 8px;
            padding: 7px 10px;
            margin-left: 28px;
        }
        QFrame#askAnswer { background: transparent; border: none; }
        QFrame#askAnswer QLabel { background: transparent; }
        QLabel#paperTitle { color: #e0e3e8; font-size: 12pt; font-weight: 600; background: transparent; }
        QLabel#paperLinks { color: #8a8d95; background: transparent; }
        QGraphicsView#graphView { background: #1b1d21; border-radius: 6px; }
        QWidget#readerStart, QWidget#readerStartColumn { background: #1b1d21; }
        QWidget#readerStart QLabel { background: transparent; }
        QLabel#readerStartTitle { color: #e0e3e8; font-size: 17pt; font-weight: 600; }
        QLabel#readerStartText { color: #8a8d95; }
        QLabel#readerStartHeading { color: #8a8d95; font-size: 8pt; font-weight: 600; padding-left: 10px; }
        QPushButton#readerStartOpen {
            background: #4d8eff;
            color: #ffffff;
            border: none;
            border-radius: 7px;
            padding: 8px 16px;
            font-weight: 600;
        }
        QPushButton#readerStartOpen:hover { background: #659dff; }
        QPushButton#readerStartLibrary {
            background: transparent;
            color: #c4c7cc;
            border: 1px solid #3a3d42;
            border-radius: 7px;
            padding: 8px 14px;
        }
        QPushButton#readerStartLibrary:hover { border-color: #5a5d65; color: #e0e3e8; }
        QPushButton#readerStartItem {
            background: transparent;
            border: none;
            border-radius: 6px;
            text-align: left;
        }
        QPushButton#readerStartItem:hover { background: #26282d; }
        QLabel#readerStartItemName { color: #e0e3e8; }
        QLabel#readerStartItemFolder { color: #6f727a; font-size: 8pt; }
        QFrame#readerSide { background: #1e2024; border-left: 1px solid #2d3035; }
        QWidget#readerSideHeader { background: #1e2024; border-bottom: 1px solid #2d3035; }
        QLabel#readerSideTitle { color: #e0e3e8; font-weight: 600; background: transparent; }
        QFrame#readerSurfacePopover {
            background: #1e2024;
            border: 1px solid #3a3d42;
            border-radius: 10px;
        }
        QWidget#askHeader { background: #1e2024; border-bottom: 1px solid #2d3035; }
        QLabel#askHeaderTitle { color: #c4c7cc; font-weight: 600; font-size: 9pt; background: transparent; }
        QFrame#askThreadCard {
            background: #24262b;
            border: 1px solid #2b2e33;
            border-radius: 8px;
        }
        QFrame#askThreadCard:hover { border-color: #4a3f73; }
        QFrame#askThreadCard[busy="true"] { border-color: #4a3f73; }
        QFrame#askThreadCard QLabel { background: transparent; }
        QLabel#askCardQuote { color: #c9ccd2; font-size: 9pt; }
        QLabel#askBusy { color: #b9a4ff; font-size: 8pt; background: transparent; }
        QFrame#askFocus { background: #1f2a3a; border-radius: 6px; }
        QLabel#askFocusQuote { color: #c4c7cc; font-size: 8pt; background: transparent; }
        QLabel#threadAiBadge {
            color: #b9a4ff;
            border: 1px solid #4a3f73;
            border-radius: 3px;
            padding: 0 4px;
            font-size: 7pt;
            font-weight: 600;
        }
    )");
}

}
