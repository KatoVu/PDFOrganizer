#include "readerpane.h"

#include "database/databasemanager.h"
#include "utils/pdfopener.h"
#include "utils/shortcuts.h"
#include "views/readerstyle.h"

#include <QApplication>
#include <QMimeData>
#include <QClipboard>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPdfBookmarkModel>
#include <QPdfDocument>
#include <QPdfPageRenderer>
#include <QPdfSearchModel>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

using ReaderStyle::Icon;

namespace {

QToolButton* iconButton(Icon icon, const QString& tip, const QString& objectName, QWidget* parent)
{
    auto* button = new QToolButton(parent);
    button->setObjectName(objectName);
    button->setIcon(ReaderStyle::icon(icon));
    button->setIconSize(QSize(18, 18));
    button->setToolTip(tip);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
}

QString cleanTitle(const QString& metadataTitle, const QString& filePath)
{
    static const QRegularExpression junk(QStringLiteral(R"((\.(docx?|tex|dvi|pdf|indd)$)|^untitled$|^microsoft word)"),
                                         QRegularExpression::CaseInsensitiveOption);
    const QString title = metadataTitle.simplified();
    if (title.size() > 3 && !junk.match(title).hasMatch())
        return title;
    return QFileInfo(filePath).completeBaseName();
}

constexpr int kThumbWidth = 120;
constexpr int kThumbHeightRole = Qt::UserRole + 1;
constexpr int kBookmarkedRole = Qt::UserRole + 2;
const QColor kAccent(0x4d, 0x8e, 0xff);

/// A page in the Pages drawer: centered, with its label under it, the
/// current page ringed and bookmarked pages flagged.
class ThumbDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
        return QSize(view ? view->viewport()->width() : kThumbWidth + 40, index.data(kThumbHeightRole).toInt() + 42);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF image(option.rect.center().x() - kThumbWidth / 2.0, option.rect.top() + 12, kThumbWidth,
                           index.data(kThumbHeightRole).toInt());
        const bool current = option.state & QStyle::State_Selected;
        const bool hover = option.state & QStyle::State_MouseOver;

        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(0, 0, 0, 90));
        painter->drawRoundedRect(image.adjusted(-1, 0, 1, 3), 2, 2);
        // Pages render onto transparency, so the paper's white goes under them.
        painter->fillRect(image, Qt::white);
        const QPixmap pixmap = index.data(Qt::DecorationRole).value<QPixmap>();
        if (!pixmap.isNull())
            painter->drawPixmap(image, pixmap, QRectF(pixmap.rect()));
        if (current || hover) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(current ? kAccent : QColor(0x5a, 0x5d, 0x65), current ? 2 : 1));
            painter->drawRoundedRect(image.adjusted(-4, -4, 4, 4), 4, 4);
        }
        if (index.data(kBookmarkedRole).toBool()) {
            const QRectF r(image.right() - 18, image.top(), 11, 16);
            QPainterPath ribbon;
            ribbon.moveTo(r.topLeft());
            ribbon.lineTo(r.topRight());
            ribbon.lineTo(r.bottomRight());
            ribbon.lineTo(r.center().x(), r.bottom() - 4);
            ribbon.lineTo(r.bottomLeft());
            ribbon.closeSubpath();
            painter->setPen(Qt::NoPen);
            painter->setBrush(kAccent);
            painter->drawPath(ribbon);
        }
        QFont font = option.font;
        font.setPointSizeF(8);
        font.setWeight(current ? QFont::DemiBold : QFont::Normal);
        painter->setFont(font);
        painter->setPen(current ? QColor(0x8a, 0xb4, 0xff) : QColor(0x8a, 0x8d, 0x95));
        painter->drawText(QRectF(option.rect.left(), image.bottom() + 8, option.rect.width(), 16),
                          Qt::AlignHCenter | Qt::AlignTop, index.data(Qt::DisplayRole).toString());
        painter->restore();
    }
};

}

ReaderPane::ReaderPane(const QString& filePath, DatabaseManager* db, QWidget* parent)
    : QWidget(parent)
    , m_filePath(filePath)
    , m_title(QFileInfo(filePath).completeBaseName())
    , m_db(db)
    , m_doc(new QPdfDocument(this))
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(buildStrip());

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setHandleWidth(1);

    m_center = new QWidget(m_splitter);
    auto* centerLayout = new QVBoxLayout(m_center);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    m_centerStack = new QStackedWidget(m_center);
    centerLayout->addWidget(m_centerStack);

    m_view = new PageView(m_centerStack);
    m_view->setDocument(m_doc);
    m_view->viewport()->installEventFilter(this);
    m_centerStack->addWidget(m_view);

    auto* errorPage = new QWidget(m_centerStack);
    auto* errorLayout = new QVBoxLayout(errorPage);
    errorLayout->addStretch();
    m_errorLabel = new QLabel(errorPage);
    m_errorLabel->setObjectName(QStringLiteral("readerEmpty"));
    m_errorLabel->setAlignment(Qt::AlignCenter);
    m_errorLabel->setWordWrap(true);
    errorLayout->addWidget(m_errorLabel);
    auto* external = new QPushButton(tr("Open in system viewer"), errorPage);
    connect(external, &QPushButton::clicked, this, [this] { PdfOpener::open(m_filePath); });
    errorLayout->addWidget(external, 0, Qt::AlignHCenter);
    errorLayout->addStretch();
    m_centerStack->addWidget(errorPage);

    m_splitter->addWidget(buildLeftDrawer());
    m_splitter->addWidget(m_center);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_leftDrawer->hide();
    layout->addWidget(m_splitter, 1);
    connect(m_splitter, &QSplitter::splitterMoved, this, &ReaderPane::saveSplitter);

    buildPill(m_center);
    m_toast = new QLabel(m_center);
    m_toast->setObjectName(QStringLiteral("readerToast"));
    m_toast->hide();
    m_toastTimer = new QTimer(this);
    m_toastTimer->setSingleShot(true);
    m_toastTimer->setInterval(2600);
    connect(m_toastTimer, &QTimer::timeout, m_toast, &QWidget::hide);
    buildPopover(m_center);
    buildSearch(m_center);
    installShortcuts();
    const QColor saved(QSettings().value(QStringLiteral("reader/markColor")).toString());
    setMarkColor(saved.isValid() ? saved : ReaderStyle::markColors().first().color);

    auto* positionSaver = new QTimer(this);
    positionSaver->setSingleShot(true);
    positionSaver->setInterval(1500);
    connect(positionSaver, &QTimer::timeout, this, &ReaderPane::savePosition);
    connect(m_view, &PageView::currentPageChanged, this, &ReaderPane::updatePageLabel);
    connect(m_view, &PageView::zoomChanged, this, &ReaderPane::updateZoomLabel);
    connect(m_view, &PageView::currentPageChanged, positionSaver, qOverload<>(&QTimer::start));
    connect(m_view, &PageView::zoomChanged, positionSaver, qOverload<>(&QTimer::start));
    connect(m_view, &PageView::pointerMoved, this, &ReaderPane::bumpPill);
    connect(m_view, &PageView::selectionFinished, this, &ReaderPane::showPopover);
    connect(m_view, &PageView::selectionCleared, m_popover, &QWidget::hide);
    connect(m_view->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (m_popover->isVisible())
            showPopover();
        requestVisibleThumbnails();
    });

    addPopoverAction(CopySlot, tr("Copy"), [this] {
        if (m_view->selectionIsArea() && !m_view->selectionShapes().isEmpty()) {
            const QImage area = m_view->renderArea(m_view->selectionPage(),
                                                   m_view->selectionShapes().first().boundingRect(), 1400);
            auto* data = new QMimeData;
            data->setImageData(area);
            data->setText(m_view->selectedText());
            QApplication::clipboard()->setMimeData(data);
        } else {
            QApplication::clipboard()->setText(m_view->selectedText());
        }
        m_view->clearSelection();
    });

    load();
}

ReaderPane::~ReaderPane()
{
    savePosition();
    m_view->setDocument(nullptr);
}

void ReaderPane::savePosition()
{
    if (isLoaded() && !m_restorePending) {
        const qreal zoom = m_view->fitsWidth() ? 0.0 : m_view->zoom();
        m_db->saveReadingPosition(m_filePath, {m_view->currentPage(), zoom});
        QSettings().setValue(QStringLiteral("reader/zoom"), zoom);
    }
}

bool ReaderPane::isLoaded() const
{
    return m_doc->status() == QPdfDocument::Status::Ready;
}

void ReaderPane::load()
{
    const QPdfDocument::Error error = m_doc->load(m_filePath);
    if (error != QPdfDocument::Error::None) {
        switch (error) {
        case QPdfDocument::Error::FileNotFound:
            m_errorLabel->setText(tr("This file is no longer on disk.\nIt may have been moved or deleted."));
            break;
        case QPdfDocument::Error::IncorrectPassword:
            m_errorLabel->setText(tr("This PDF is password-protected.\nOpen it in your system viewer to unlock it."));
            break;
        default:
            m_errorLabel->setText(tr("This PDF could not be read. It may be damaged or use an unsupported format."));
            break;
        }
        m_centerStack->setCurrentIndex(1);
        m_pill->hide();
        return;
    }

    m_title = cleanTitle(m_doc->metaData(QPdfDocument::MetaDataField::Title).toString(), m_filePath);
    m_titleLabel->setText(m_title);
    m_titleLabel->setToolTip(m_filePath);

    m_outline->setDocument(m_doc);
    m_outlineStack->setCurrentIndex(m_outline->rowCount() > 0 ? 0 : 1);
    if (m_outline->rowCount() == 0)
        m_leftDrawer->setCurrentIndex(1);

    m_thumbs->clear();
    m_thumbsRequested.clear();
    for (int i = 0; i < m_doc->pageCount(); ++i) {
        const QSizeF size = m_doc->pagePointSize(i);
        const int height = size.width() > 0 ? int(kThumbWidth * size.height() / size.width()) : kThumbWidth;
        const QString label = m_doc->pageLabel(i);
        auto* item = new QListWidgetItem(label.isEmpty() ? QString::number(i + 1) : label, m_thumbs);
        item->setData(kThumbHeightRole, height);
    }
    refreshBookmarks();
    updatePageLabel();
    updateZoomLabel();
}

void ReaderPane::restorePosition()
{
    m_restorePending = false;
    if (!isLoaded())
        return;
    const DatabaseManager::ReadingPosition position = m_db->readingPosition(m_filePath);
    const qreal zoom = position.saved ? position.zoom : QSettings().value(QStringLiteral("reader/zoom"), 0.0).toReal();
    if (zoom > 0)
        m_view->setZoom(zoom);
    if (position.page > 0)
        m_view->goToPage(position.page);
    updatePageLabel();
    updateZoomLabel();
}

QWidget* ReaderPane::buildStrip()
{
    m_strip = new QWidget(this);
    m_strip->setObjectName(QStringLiteral("readerStrip"));
    m_strip->setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout(m_strip);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(4);

    m_leftToggle = iconButton(Icon::PanelLeft, {}, QStringLiteral("readerStripButton"), m_strip);
    Shortcuts::tip(m_leftToggle, tr("Contents and pages"), QStringLiteral("reader.outline"));
    m_leftToggle->setCheckable(true);
    connect(m_leftToggle, &QToolButton::clicked, this, &ReaderPane::toggleLeftDrawer);
    layout->addWidget(m_leftToggle);

    m_titleLabel = new QLabel(m_title, m_strip);
    m_titleLabel->setObjectName(QStringLiteral("readerTitle"));
    m_titleLabel->setMinimumWidth(40);
    m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addSpacing(4);
    layout->addWidget(m_titleLabel, 1);

    m_stripExtras = new QHBoxLayout;
    m_stripExtras->setSpacing(4);
    layout->addLayout(m_stripExtras);

    m_statusLabel = new QLabel(m_strip);
    m_statusLabel->setObjectName(QStringLiteral("readerStatus"));
    m_statusLabel->hide();
    layout->addWidget(m_statusLabel);

    m_pageLabel = new QLabel(m_strip);
    m_pageLabel->setObjectName(QStringLiteral("readerPageLabel"));
    layout->addSpacing(8);
    layout->addWidget(m_pageLabel);
    layout->addSpacing(4);

    m_bookmarkButton = iconButton(Icon::Bookmark, {}, QStringLiteral("readerStripButton"), m_strip);
    m_bookmarkButton->setCheckable(true);
    Shortcuts::tip(m_bookmarkButton, tr("Bookmark this page"), QStringLiteral("reader.bookmark"));
    connect(m_bookmarkButton, &QToolButton::clicked, this, &ReaderPane::toggleBookmark);
    layout->addWidget(m_bookmarkButton);

    auto* search = iconButton(Icon::Search, {}, QStringLiteral("readerStripButton"), m_strip);
    Shortcuts::tip(search, tr("Find in paper"), QStringLiteral("reader.find"));
    connect(search, &QToolButton::clicked, this, &ReaderPane::openSearch);
    layout->addWidget(search);

    auto* more = iconButton(Icon::More, tr("More"), QStringLiteral("readerStripButton"), m_strip);
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more);
    const auto listed = [menu](QAction* action, const QString& id) {
        // The keys are listed for discovery; the pane's own shortcuts handle them.
        action->setShortcutContext(Qt::WidgetShortcut);
        action->setShortcut(Shortcuts::key(id));
        connect(Shortcuts::instance(), &Shortcuts::changed, action, [action, id] { action->setShortcut(Shortcuts::key(id)); });
    };
    listed(menu->addAction(tr("Open another PDF…"), this, &ReaderPane::openFileRequested), QStringLiteral("reader.open"));
    menu->addAction(tr("Library"), this, &ReaderPane::libraryRequested);
    menu->addSeparator();
    menu->addAction(tr("Open in system viewer"), this, [this] { PdfOpener::open(m_filePath); });
    menu->addAction(tr("Show in folder"), this, [this] { PdfOpener::reveal(m_filePath); });
    menu->addSeparator();
    listed(menu->addAction(tr("Keyboard shortcuts"), this, [this] { showShortcuts(); }), QStringLiteral("reader.help"));
    listed(menu->addAction(tr("Focus mode"), this, [this] { setFocusMode(!m_focusMode); }), QStringLiteral("reader.focus"));
    listed(menu->addAction(tr("Full screen"), this, [this] {
        window()->setWindowState(window()->windowState() ^ Qt::WindowFullScreen);
    }), QStringLiteral("reader.fullScreen"));
    m_surfaceButtons = new QHBoxLayout;
    m_surfaceButtons->setSpacing(2);
    layout->addLayout(m_surfaceButtons);
    more->setMenu(menu);
    layout->addWidget(more);
    return m_strip;
}

QWidget* ReaderPane::buildLeftDrawer()
{
    m_leftDrawer = new QTabWidget(this);
    m_leftDrawer->setObjectName(QStringLiteral("readerDrawer"));
    m_leftDrawer->setDocumentMode(true);
    m_leftDrawer->setMinimumWidth(200);

    m_outline = new QPdfBookmarkModel(this);
    m_outlineStack = new QStackedWidget(m_leftDrawer);
    m_outlineView = new QTreeView(m_outlineStack);
    m_outlineView->setObjectName(QStringLiteral("readerOutline"));
    m_outlineView->setModel(m_outline);
    m_outlineView->setHeaderHidden(true);
    m_outlineView->setUniformRowHeights(true);
    m_outlineView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_outlineView->setExpandsOnDoubleClick(false);
    connect(m_outlineView, &QTreeView::activated, this, [this](const QModelIndex& index) {
        m_view->goToPage(index.data(int(QPdfBookmarkModel::Role::Page)).toInt(),
                         index.data(int(QPdfBookmarkModel::Role::Location)).toPointF());
    });
    connect(m_outlineView, &QTreeView::clicked, m_outlineView, &QTreeView::activated);
    m_outlineStack->addWidget(m_outlineView);
    auto* noOutline = new QLabel(tr("This PDF has no outline."), m_outlineStack);
    noOutline->setObjectName(QStringLiteral("readerEmpty"));
    noOutline->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_outlineStack->addWidget(noOutline);
    m_leftDrawer->addTab(m_outlineStack, tr("Outline"));

    m_thumbs = new QListWidget(m_leftDrawer);
    m_thumbs->setObjectName(QStringLiteral("readerThumbs"));
    m_thumbs->setViewMode(QListView::ListMode);
    m_thumbs->setUniformItemSizes(false);
    m_thumbs->setResizeMode(QListView::Adjust);
    m_thumbs->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_thumbs->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_thumbs->setMouseTracking(true);
    m_thumbs->viewport()->setAttribute(Qt::WA_Hover);
    m_thumbs->setItemDelegate(new ThumbDelegate(m_thumbs));
    m_thumbs->setFocusPolicy(Qt::NoFocus);
    connect(m_thumbs, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item) { m_view->goToPage(m_thumbs->row(item)); });
    connect(m_thumbs->verticalScrollBar(), &QScrollBar::valueChanged, this, &ReaderPane::requestVisibleThumbnails);
    m_leftDrawer->addTab(m_thumbs, tr("Pages"));
    m_leftDrawer->addTab(buildBookmarks(), tr("Bookmarks"));
    connect(m_leftDrawer, &QTabWidget::currentChanged, this, &ReaderPane::requestVisibleThumbnails);

    m_thumbRenderer = new QPdfPageRenderer(this);
    m_thumbRenderer->setRenderMode(QPdfPageRenderer::RenderMode::MultiThreaded);
    m_thumbRenderer->setDocument(m_doc);
    connect(m_thumbRenderer, &QPdfPageRenderer::pageRendered, this,
            [this](int page, QSize, const QImage& image) {
                if (QListWidgetItem* item = m_thumbs->item(page)) {
                    QPixmap pix = QPixmap::fromImage(image);
                    pix.setDevicePixelRatio(devicePixelRatioF());
                    item->setData(Qt::DecorationRole, pix);
                }
            });
    return m_leftDrawer;
}

QWidget* ReaderPane::buildBookmarks()
{
    m_bookmarkStack = new QStackedWidget(m_leftDrawer);
    m_bookmarkList = new QTreeWidget(m_bookmarkStack);
    m_bookmarkList->setObjectName(QStringLiteral("readerBookmarks"));
    m_bookmarkList->setColumnCount(2);
    m_bookmarkList->setHeaderHidden(true);
    m_bookmarkList->setRootIsDecorated(false);
    m_bookmarkList->setUniformRowHeights(true);
    m_bookmarkList->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_bookmarkList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_bookmarkList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_bookmarkList->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_bookmarkList->header()->setStretchLastSection(false);
    m_bookmarkStack->addWidget(m_bookmarkList);
    m_bookmarkEmpty = new QLabel(m_bookmarkStack);
    m_bookmarkEmpty->setObjectName(QStringLiteral("readerEmpty"));
    m_bookmarkEmpty->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_bookmarkEmpty->setWordWrap(true);
    m_bookmarkStack->addWidget(m_bookmarkEmpty);

    const auto pageOf = [](QTreeWidgetItem* item) { return item->data(0, Qt::UserRole).toInt(); };
    connect(m_bookmarkList, &QTreeWidget::itemClicked, this,
            [this, pageOf](QTreeWidgetItem* item) { m_view->goToPage(pageOf(item)); });
    connect(m_bookmarkList, &QTreeWidget::itemChanged, this, [this, pageOf](QTreeWidgetItem* item, int column) {
        if (column != 0)
            return;
        const QString title = item->text(0).simplified();
        if (title.isEmpty()) {
            refreshBookmarks();
            return;
        }
        m_db->saveBookmark(m_filePath, {pageOf(item), title});
    });
    const auto removeCurrent = [this, pageOf] {
        if (QTreeWidgetItem* item = m_bookmarkList->currentItem()) {
            m_db->removeBookmark(m_filePath, pageOf(item));
            refreshBookmarks();
        }
    };
    auto* remove = new QShortcut(QKeySequence::Delete, m_bookmarkList);
    remove->setContext(Qt::WidgetShortcut);
    connect(remove, &QShortcut::activated, this, removeCurrent);
    connect(m_bookmarkList, &QWidget::customContextMenuRequested, this, [this, removeCurrent](QPoint pos) {
        QTreeWidgetItem* item = m_bookmarkList->itemAt(pos);
        if (!item)
            return;
        m_bookmarkList->setCurrentItem(item);
        QMenu menu(this);
        menu.addAction(tr("Rename"), this, [this, item] { m_bookmarkList->editItem(item, 0); });
        menu.addAction(tr("Remove"), this, removeCurrent);
        menu.exec(m_bookmarkList->viewport()->mapToGlobal(pos));
    });
    return m_bookmarkStack;
}

QString ReaderPane::sectionTitle(int page) const
{
    // The first section starting on the page, else the one the page is part of.
    QString starting;
    QString ongoing;
    const std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
        for (int row = 0; row < m_outline->rowCount(parent) && starting.isEmpty(); ++row) {
            const QModelIndex index = m_outline->index(row, 0, parent);
            const int at = index.data(int(QPdfBookmarkModel::Role::Page)).toInt();
            const QString name = index.data(int(QPdfBookmarkModel::Role::Title)).toString().simplified();
            if (at > page)
                return;
            if (at == page)
                starting = name;
            else
                ongoing = name;
            walk(index);
        }
    };
    walk({});
    const QString title = starting.isEmpty() ? ongoing : starting;
    const QString label = m_doc->pageLabel(page);
    const QString pageName = tr("Page %1").arg(label.isEmpty() ? QString::number(page + 1) : label);
    return title.isEmpty() ? pageName : title;
}

void ReaderPane::toggleBookmark()
{
    if (!isLoaded())
        return;
    const int page = m_view->currentPage();
    const QString label = m_doc->pageLabel(page).isEmpty() ? QString::number(page + 1) : m_doc->pageLabel(page);
    if (m_bookmarked.contains(page)) {
        m_db->removeBookmark(m_filePath, page);
        showToast(tr("Bookmark on page %1 removed").arg(label));
    } else {
        m_db->saveBookmark(m_filePath, {page, sectionTitle(page)});
        showToast(tr("Bookmarked page %1").arg(label));
    }
    refreshBookmarks();
}

void ReaderPane::refreshBookmarks()
{
    const QSignalBlocker block(m_bookmarkList);
    m_bookmarkList->clear();
    m_bookmarked.clear();
    for (const DatabaseManager::Bookmark& bookmark : m_db->bookmarks(m_filePath)) {
        if (bookmark.page < 0 || bookmark.page >= m_doc->pageCount())
            continue;
        const QString label = m_doc->pageLabel(bookmark.page);
        auto* item = new QTreeWidgetItem(m_bookmarkList,
                                         {bookmark.title, label.isEmpty() ? QString::number(bookmark.page + 1) : label});
        item->setData(0, Qt::UserRole, bookmark.page);
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setForeground(1, QColor(0x8a, 0x8d, 0x95));
        item->setToolTip(0, tr("Double-click to rename"));
        m_bookmarked.insert(bookmark.page);
    }
    for (int i = 0; i < m_thumbs->count(); ++i)
        m_thumbs->item(i)->setData(kBookmarkedRole, m_bookmarked.contains(i));
    m_bookmarkEmpty->setText(tr("No bookmarks yet.\n\nPress %1 to bookmark the page you are on.")
                                 .arg(Shortcuts::key(QStringLiteral("reader.bookmark")).toString(QKeySequence::NativeText)));
    m_bookmarkStack->setCurrentIndex(m_bookmarked.isEmpty() ? 1 : 0);
    if (isLoaded())
        m_bookmarkButton->setChecked(m_bookmarked.contains(m_view->currentPage()));
}

void ReaderPane::requestVisibleThumbnails()
{
    if (!m_leftDrawer->isVisible() || m_leftDrawer->currentWidget() != m_thumbs || !isLoaded())
        return;
    const QRect visible = m_thumbs->viewport()->rect();
    for (int i = 0; i < m_thumbs->count(); ++i) {
        if (m_thumbsRequested.contains(i))
            continue;
        const QRect r = m_thumbs->visualItemRect(m_thumbs->item(i));
        if (r.bottom() < visible.top() - 400 || r.top() > visible.bottom() + 400)
            continue;
        m_thumbsRequested.insert(i);
        const QSizeF size = m_doc->pagePointSize(i);
        const qreal scale = devicePixelRatioF();
        const int height = size.width() > 0 ? int(kThumbWidth * size.height() / size.width()) : kThumbWidth;
        m_thumbRenderer->requestPage(i, QSize(int(kThumbWidth * scale), int(height * scale)));
    }
}

void ReaderPane::buildPill(QWidget* host)
{
    m_pill = new QFrame(host);
    m_pill->setObjectName(QStringLiteral("readerPill"));
    auto* layout = new QHBoxLayout(m_pill);
    layout->setContentsMargins(6, 4, 6, 4);
    layout->setSpacing(2);

    const struct {
        PageView::Tool tool;
        Icon icon;
        QString label;
        QString id;
    } tools[] = {
        {PageView::Tool::Select, Icon::Select, tr("Select text"), QStringLiteral("tool.select")},
        {PageView::Tool::Highlight, Icon::Highlight, tr("Highlight"), QStringLiteral("tool.highlight")},
        {PageView::Tool::Underline, Icon::Underline, tr("Underline"), QStringLiteral("tool.underline")},
        {PageView::Tool::Note, Icon::Note, tr("Pin a note"), QStringLiteral("tool.note")},
        {PageView::Tool::Area, Icon::Area, tr("Comment on an area: drag a box round a figure, table or equation"),
         QStringLiteral("tool.area")},
        {PageView::Tool::Pen, Icon::Pen, tr("Draw"), QStringLiteral("tool.pen")},
        {PageView::Tool::Eraser, Icon::Eraser, tr("Erase your drawings and marks"), QStringLiteral("tool.eraser")},
    };
    for (const auto& entry : tools) {
        QToolButton* button = iconButton(entry.icon, {}, QStringLiteral("readerPillButton"), m_pill);
        Shortcuts::tip(button, entry.label, entry.id);
        button->setCheckable(true);
        button->setChecked(entry.tool == PageView::Tool::Select);
        const PageView::Tool tool = entry.tool;
        connect(button, &QToolButton::clicked, this, [this, tool] { setTool(tool); });
        layout->addWidget(button);
        m_toolButtons << button;
    }

    m_colorButton = new QToolButton(m_pill);
    m_colorButton->setObjectName(QStringLiteral("readerPillButton"));
    m_colorButton->setIconSize(QSize(18, 18));
    m_colorButton->setAutoRaise(true);
    m_colorButton->setCursor(Qt::PointingHandCursor);
    m_colorButton->setFocusPolicy(Qt::NoFocus);
    m_colorButton->setPopupMode(QToolButton::InstantPopup);
    m_colorButton->setToolTip(tr("Color for new marks"));
    auto* colors = new QMenu(m_colorButton);
    for (int i = 0; i < ReaderStyle::markColors().size(); ++i) {
        const ReaderStyle::Swatch swatch = ReaderStyle::markColors()[i];
        QAction* action = colors->addAction(swatch.name, this, [this, color = swatch.color] { setMarkColor(color); });
        action->setData(swatch.color);
        const QString id = QStringLiteral("color.%1").arg(i + 1);
        action->setShortcut(Shortcuts::key(id));
        action->setShortcutContext(Qt::WidgetShortcut);
        connect(Shortcuts::instance(), &Shortcuts::changed, action, [action, id] { action->setShortcut(Shortcuts::key(id)); });
    }
    m_colorButton->setMenu(colors);
    layout->addWidget(m_colorButton);

    auto* divider = new QFrame(m_pill);
    divider->setObjectName(QStringLiteral("readerPillDivider"));
    divider->setFixedSize(1, 18);
    layout->addSpacing(4);
    layout->addWidget(divider);
    layout->addSpacing(4);

    QToolButton* zoomOut = iconButton(Icon::ZoomOut, {}, QStringLiteral("readerPillButton"), m_pill);
    Shortcuts::tip(zoomOut, tr("Zoom out"), QStringLiteral("reader.zoomOut"));
    connect(zoomOut, &QToolButton::clicked, this, [this] { m_view->zoomBy(1 / 1.2); });
    layout->addWidget(zoomOut);
    m_zoomLabel = new QToolButton(m_pill);
    m_zoomLabel->setObjectName(QStringLiteral("readerZoomLabel"));
    Shortcuts::tip(m_zoomLabel, tr("Fit to width"), QStringLiteral("reader.fitWidth"));
    m_zoomLabel->setCursor(Qt::PointingHandCursor);
    m_zoomLabel->setFocusPolicy(Qt::NoFocus);
    connect(m_zoomLabel, &QToolButton::clicked, this, [this] { m_view->fitWidth(); });
    layout->addWidget(m_zoomLabel);
    QToolButton* zoomIn = iconButton(Icon::ZoomIn, {}, QStringLiteral("readerPillButton"), m_pill);
    Shortcuts::tip(zoomIn, tr("Zoom in"), QStringLiteral("reader.zoomIn"));
    connect(zoomIn, &QToolButton::clicked, this, [this] { m_view->zoomBy(1.2); });
    layout->addWidget(zoomIn);

    m_pillOpacity = new QGraphicsOpacityEffect(m_pill);
    m_pillOpacity->setOpacity(1.0);
    m_pill->setGraphicsEffect(m_pillOpacity);
    m_pillFade = new QPropertyAnimation(m_pillOpacity, "opacity", this);
    m_pillFade->setDuration(260);
    m_pillFade->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_pillFade, &QPropertyAnimation::finished, this, [this] {
        if (m_pillOpacity->opacity() < 0.01)
            m_pill->hide();
    });
    m_pillTimer = new QTimer(this);
    m_pillTimer->setSingleShot(true);
    m_pillTimer->setInterval(2400);
    connect(m_pillTimer, &QTimer::timeout, this, &ReaderPane::fadePill);
    m_pill->installEventFilter(this);
    m_pill->adjustSize();
    m_pillTimer->start();
}

void ReaderPane::bumpPill()
{
    if (!isLoaded())
        return;
    if (!m_pill->isVisible() || m_pillOpacity->opacity() < 1.0) {
        m_pillFade->stop();
        m_pill->show();
        m_pill->raise();
        m_pillFade->setStartValue(m_pillOpacity->opacity());
        m_pillFade->setEndValue(1.0);
        m_pillFade->setDuration(140);
        m_pillFade->start();
    }
    m_pillTimer->start();
}

void ReaderPane::fadePill()
{
    if (m_pill->underMouse() || m_view->tool() != PageView::Tool::Select) {
        m_pillTimer->start();
        return;
    }
    m_pillFade->stop();
    m_pillFade->setStartValue(m_pillOpacity->opacity());
    m_pillFade->setEndValue(0.0);
    m_pillFade->setDuration(420);
    m_pillFade->start();
}

void ReaderPane::buildPopover(QWidget* host)
{
    m_popover = new QFrame(host);
    m_popover->setObjectName(QStringLiteral("readerPopover"));
    m_popoverLayout = new QHBoxLayout(m_popover);
    m_popoverLayout->setContentsMargins(4, 4, 4, 4);
    m_popoverLayout->setSpacing(0);
    m_popover->hide();
}

void ReaderPane::addPopoverAction(PopoverSlot slot, const QString& text, std::function<void()> handler)
{
    auto* button = new QPushButton(text, m_popover);
    button->setObjectName(QStringLiteral("readerPopoverButton"));
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    connect(button, &QPushButton::clicked, this, [this, handler] {
        handler();
        m_popover->hide();
    });
    addPopoverWidget(slot, button);
}

void ReaderPane::addPopoverWidget(PopoverSlot slot, QWidget* widget)
{
    widget->setParent(m_popover);
    int index = 0;
    while (index < m_popoverSlots.size() && m_popoverSlots[index] < slot)
        ++index;
    m_popoverSlots.insert(index, slot);
    m_popoverLayout->insertWidget(index, widget);
    m_popover->adjustSize();
}

void ReaderPane::hidePopover()
{
    m_popover->hide();
}

void ReaderPane::setMarkColor(const QColor& color)
{
    m_markColor = color;
    QSettings().setValue(QStringLiteral("reader/markColor"), color.name());
    m_colorButton->setIcon(ReaderStyle::swatchIcon(color));
    for (QAction* action : m_colorButton->menu()->actions())
        action->setIcon(ReaderStyle::swatchIcon(action->data().value<QColor>(), action->data().value<QColor>() == color));
    m_view->setOwnColor(color);
    emit markColorChanged(color);
}

void ReaderPane::showPopover()
{
    const QRect selection = m_view->selectionRect();
    if (selection.isEmpty()) {
        m_popover->hide();
        return;
    }
    m_popover->adjustSize();
    const QPoint topLeft = m_view->viewport()->mapTo(m_center, selection.topLeft());
    const QPoint bottomLeft = m_view->viewport()->mapTo(m_center, selection.bottomLeft());
    const int width = m_popover->width();
    const int height = m_popover->height();
    int x = topLeft.x() + selection.width() / 2 - width / 2;
    int y = topLeft.y() - height - 8;
    if (y < 8)
        y = bottomLeft.y() + 8;
    x = qBound(8, x, m_center->width() - width - 8);
    y = qBound(8, y, m_center->height() - height - 8);
    m_popover->move(x, y);
    m_popover->show();
    m_popover->raise();
}

void ReaderPane::buildSearch(QWidget* host)
{
    m_search = new QPdfSearchModel(this);
    m_search->setDocument(m_doc);
    m_view->setSearchModel(m_search);

    m_searchBar = new QFrame(host);
    m_searchBar->setObjectName(QStringLiteral("readerSearch"));
    auto* layout = new QHBoxLayout(m_searchBar);
    layout->setContentsMargins(8, 3, 4, 3);
    layout->setSpacing(2);
    m_searchEdit = new QLineEdit(m_searchBar);
    m_searchEdit->setPlaceholderText(tr("Find in paper"));
    m_searchEdit->installEventFilter(this);
    layout->addWidget(m_searchEdit);
    m_searchCount = new QLabel(m_searchBar);
    m_searchCount->setObjectName(QStringLiteral("readerSearchCount"));
    layout->addWidget(m_searchCount);
    QToolButton* previous = iconButton(Icon::Up, Shortcuts::tipText(tr("Previous"), QKeySequence(Qt::SHIFT | Qt::Key_Return)), QStringLiteral("readerStripButton"), m_searchBar);
    connect(previous, &QToolButton::clicked, this, [this] { stepSearch(-1); });
    layout->addWidget(previous);
    QToolButton* next = iconButton(Icon::Down, Shortcuts::tipText(tr("Next"), QKeySequence(Qt::Key_Return)), QStringLiteral("readerStripButton"), m_searchBar);
    connect(next, &QToolButton::clicked, this, [this] { stepSearch(1); });
    layout->addWidget(next);
    QToolButton* close = iconButton(Icon::Close, Shortcuts::tipText(tr("Close"), QKeySequence(Qt::Key_Escape)),
                                    QStringLiteral("readerStripButton"), m_searchBar);
    connect(close, &QToolButton::clicked, this, &ReaderPane::closeSearch);
    layout->addWidget(close);
    m_searchBar->hide();

    m_searchDebounce = new QTimer(this);
    m_searchDebounce->setSingleShot(true);
    m_searchDebounce->setInterval(250);
    connect(m_searchEdit, &QLineEdit::textChanged, m_searchDebounce, qOverload<>(&QTimer::start));
    connect(m_searchDebounce, &QTimer::timeout, this, [this] {
        m_searchIndex = -1;
        m_search->setSearchString(m_searchEdit->text().trimmed());
        updateSearchCount();
    });
    const auto onResults = [this] {
        if (m_searchIndex < 0 && m_search->rowCount({}) > 0) {
            m_searchIndex = 0;
            for (int i = 0; i < m_search->rowCount({}); ++i) {
                if (m_search->resultAtIndex(i).page() >= m_view->currentPage()) {
                    m_searchIndex = i;
                    break;
                }
            }
            m_view->showSearchResult(m_searchIndex);
        }
        updateSearchCount();
    };
    connect(m_search, &QAbstractItemModel::rowsInserted, this, onResults);
    connect(m_search, &QAbstractItemModel::modelReset, this, onResults);
}

void ReaderPane::openSearch()
{
    if (!isLoaded())
        return;
    m_searchBar->show();
    m_searchBar->raise();
    positionOverlays();
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
}

void ReaderPane::search(const QString& text)
{
    openSearch();
    if (m_searchBar->isVisible())
        m_searchEdit->setText(text);
}

void ReaderPane::closeSearch()
{
    m_searchBar->hide();
    m_searchEdit->clear();
    m_search->setSearchString({});
    m_searchIndex = -1;
    m_view->showSearchResult(-1);
    m_view->setFocus();
}

void ReaderPane::stepSearch(int delta)
{
    const int count = m_search->rowCount({});
    if (count == 0)
        return;
    m_searchIndex = ((m_searchIndex < 0 ? 0 : m_searchIndex + delta) % count + count) % count;
    m_view->showSearchResult(m_searchIndex);
    updateSearchCount();
}

void ReaderPane::updateSearchCount()
{
    const int count = m_search->rowCount({});
    if (m_searchEdit->text().trimmed().isEmpty())
        m_searchCount->clear();
    else if (count == 0)
        m_searchCount->setText(tr("No matches"));
    else
        m_searchCount->setText(tr("%1 of %2").arg(qMax(1, m_searchIndex + 1)).arg(count));
    m_searchBar->adjustSize();
    positionOverlays();
}

void ReaderPane::installShortcuts()
{
    const auto fixed = [this](const QKeySequence& keys, auto&& fn) {
        auto* shortcut = new QShortcut(keys, this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, fn);
    };
    const auto bind = [this](const QString& id, std::function<void()> fn) { Shortcuts::bind(this, id, std::move(fn)); };
    fixed(QKeySequence::Find, [this] { openSearch(); });
    bind(QStringLiteral("reader.find"), [this] { openSearch(); });
    fixed(QKeySequence::FindNext, [this] { stepSearch(1); });
    fixed(QKeySequence::FindPrevious, [this] { stepSearch(-1); });
    bind(QStringLiteral("tool.select"), [this] { setTool(PageView::Tool::Select); });
    bind(QStringLiteral("tool.highlight"), [this] { setTool(PageView::Tool::Highlight); });
    bind(QStringLiteral("tool.underline"), [this] { setTool(PageView::Tool::Underline); });
    bind(QStringLiteral("tool.note"), [this] { setTool(PageView::Tool::Note); });
    bind(QStringLiteral("tool.area"), [this] { setTool(PageView::Tool::Area); });
    bind(QStringLiteral("tool.pen"), [this] { setTool(PageView::Tool::Pen); });
    bind(QStringLiteral("tool.eraser"), [this] { setTool(PageView::Tool::Eraser); });
    for (int i = 0; i < ReaderStyle::markColors().size(); ++i) {
        const ReaderStyle::Swatch swatch = ReaderStyle::markColors()[i];
        bind(QStringLiteral("color.%1").arg(i + 1), [this, swatch] {
            setMarkColor(swatch.color);
            showToast(tr("New marks in %1").arg(swatch.name.toLower()));
        });
    }
    bind(QStringLiteral("reader.bookmark"), [this] { toggleBookmark(); });
    bind(QStringLiteral("reader.help"), [this] { showShortcuts(); });
    fixed(QKeySequence::HelpContents, [this] { showShortcuts(); });
    bind(QStringLiteral("reader.outline"), [this] { toggleLeftDrawer(); });
    bind(QStringLiteral("reader.focus"), [this] { setFocusMode(!m_focusMode); });
    bind(QStringLiteral("reader.zoomIn"), [this] { m_view->zoomBy(1.2); });
    fixed(QKeySequence(Qt::CTRL | Qt::Key_Equal), [this] { m_view->zoomBy(1.2); });
    bind(QStringLiteral("reader.zoomOut"), [this] { m_view->zoomBy(1 / 1.2); });
    bind(QStringLiteral("reader.fitWidth"), [this] { m_view->fitWidth(); });
    fixed(QKeySequence(Qt::Key_Escape), [this] {
        for (const auto& handler : std::as_const(m_escapeHandlers)) {
            if (handler())
                return;
        }
        if (m_popover->isVisible())
            m_view->clearSelection();
        else if (m_view->tool() != PageView::Tool::Select)
            setTool(PageView::Tool::Select);
        else if (m_focusMode)
            setFocusMode(false);
        else if (window()->isFullScreen())
            window()->setWindowState(window()->windowState() & ~Qt::WindowFullScreen);
    });
}

void ReaderPane::setTool(PageView::Tool tool)
{
    m_view->setTool(tool);
    m_view->clearSelection();
    const PageView::Tool order[] = {PageView::Tool::Select, PageView::Tool::Highlight, PageView::Tool::Underline,
                                    PageView::Tool::Note, PageView::Tool::Area, PageView::Tool::Pen,
                                    PageView::Tool::Eraser};
    for (int i = 0; i < m_toolButtons.size(); ++i)
        m_toolButtons[i]->setChecked(order[i] == tool);
    bumpPill();
    emit toolChanged(tool);
}

void ReaderPane::setFocusMode(bool on)
{
    m_focusMode = on;
    m_strip->setVisible(!on);
    if (on) {
        m_leftDrawer->hide();
        for (const Surface& surface : std::as_const(m_surfaces)) {
            if (surface.kind == SurfaceKind::Side)
                setSideVisible(surface, false);
        }
    }
    m_leftToggle->setChecked(m_leftDrawer->isVisible());
    m_view->setFocus();
    emit focusModeChanged(on);
}

void ReaderPane::toggleLeftDrawer()
{
    m_leftDrawer->setVisible(!m_leftDrawer->isVisible());
    m_leftToggle->setChecked(m_leftDrawer->isVisible());
    updatePageLabel();
    requestVisibleThumbnails();
}

void ReaderPane::addSurface(QWidget* widget, SurfaceKind kind, Icon icon, const QString& name,
                            const QString& shortcutId)
{
    Surface surface{widget, kind, nullptr, nullptr, name};
    surface.button = iconButton(icon, name, QStringLiteral("readerStripButton"), m_strip);
    if (!shortcutId.isEmpty())
        Shortcuts::tip(surface.button, name, shortcutId);
    surface.button->setCheckable(kind == SurfaceKind::Side);
    m_surfaceButtons->insertWidget(0, surface.button);

    if (kind == SurfaceKind::Side) {
        auto* host = new QFrame(m_splitter);
        host->setObjectName(QStringLiteral("readerSide"));
        host->setMinimumWidth(260);
        auto* layout = new QVBoxLayout(host);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto* header = new QWidget(host);
        header->setObjectName(QStringLiteral("readerSideHeader"));
        auto* headerLayout = new QHBoxLayout(header);
        headerLayout->setContentsMargins(12, 6, 6, 6);
        auto* title = new QLabel(name, header);
        title->setObjectName(QStringLiteral("readerSideTitle"));
        headerLayout->addWidget(title);
        headerLayout->addStretch();
        QToolButton* close = iconButton(Icon::Close, tr("Close"), QStringLiteral("readerStripButton"), header);
        close->setIconSize(QSize(14, 14));
        headerLayout->addWidget(close);
        layout->addWidget(header);
        layout->addWidget(widget, 1);
        m_splitter->addWidget(host);
        m_splitter->setStretchFactor(m_splitter->indexOf(host), 0);
        host->hide();
        surface.host = host;
        connect(close, &QToolButton::clicked, this, [this, widget] { toggleSurface(widget); });
    } else if (kind == SurfaceKind::Popover) {
        auto* host = new QFrame(this, Qt::Popup);
        host->setObjectName(QStringLiteral("readerSurfacePopover"));
        host->setAttribute(Qt::WA_StyledBackground);
        auto* layout = new QVBoxLayout(host);
        layout->setContentsMargins(0, 4, 0, 4);
        layout->addWidget(widget);
        surface.host = host;
        // The card grows to fit details that arrive after it opens.
        if (auto* scroll = widget->findChild<QScrollArea*>(); scroll && scroll->widget())
            scroll->widget()->installEventFilter(this);
    } else {
        widget->hide();
        widget->setParent(this);
    }
    m_surfaces << surface;
    connect(surface.button, &QToolButton::clicked, this, [this, widget] { toggleSurface(widget); });
    if (!shortcutId.isEmpty())
        Shortcuts::bind(this, shortcutId, [this, widget] { toggleSurface(widget); });
}

ReaderPane::Surface* ReaderPane::surfaceFor(QWidget* widget)
{
    for (Surface& surface : m_surfaces) {
        if (surface.widget == widget)
            return &surface;
    }
    return nullptr;
}

void ReaderPane::setSideVisible(const Surface& surface, bool visible)
{
    surface.button->setChecked(visible);
    if (surface.host->isVisible() == visible)
        return;
    surface.host->setVisible(visible);
    if (!visible)
        return;
    QList<int> sizes = m_splitter->sizes();
    const int index = m_splitter->indexOf(surface.host);
    const int centerIndex = m_splitter->indexOf(m_center);
    const int want = QSettings().value(QStringLiteral("reader/side/") + surface.name, 340).toInt();
    if (sizes[index] < want && sizes[centerIndex] > want + 360) {
        sizes[centerIndex] -= want - sizes[index];
        sizes[index] = want;
        m_splitter->setSizes(sizes);
    }
}

QStringList ReaderPane::closeWarnings() const
{
    QStringList warnings;
    for (const auto& warning : m_closeWarnings) {
        if (const QString text = warning(); !text.isEmpty())
            warnings << text;
    }
    return warnings;
}

void ReaderPane::showSurface(QWidget* widget)
{
    Surface* surface = surfaceFor(widget);
    if (!surface)
        return;
    if (m_focusMode && surface->kind != SurfaceKind::Tab)
        setFocusMode(false);
    switch (surface->kind) {
    case SurfaceKind::Side:
        setSideVisible(*surface, true);
        break;
    case SurfaceKind::Popover:
        fitPopover(*surface);
        surface->host->show();
        break;
    case SurfaceKind::Tab:
        emit tabRequested(widget, surface->name);
        break;
    }
}

bool ReaderPane::surfaceVisible(QWidget* widget) const
{
    for (const Surface& surface : m_surfaces) {
        if (surface.widget == widget)
            return surface.host ? surface.host->isVisible() : widget->isVisible();
    }
    return false;
}

void ReaderPane::fitPopover(const Surface& surface)
{
    const int width = 400;
    QWidget* widget = surface.widget;
    int content = widget->sizeHint().height();
    if (auto* scroll = widget->findChild<QScrollArea*>(); scroll && scroll->widget()) {
        QWidget* inner = scroll->widget();
        const int innerHeight = inner->hasHeightForWidth() ? inner->heightForWidth(width - 2) : inner->sizeHint().height();
        content = qMax(content, innerHeight + 16);
    }
    surface.host->resize(width, qBound(160, content + 8, qMax(160, qMin(560, height() - 90))));
    QPoint at = surface.button->mapToGlobal(QPoint(surface.button->width(), surface.button->height() + 6));
    at.rx() -= width;
    surface.host->move(at);
}

void ReaderPane::toggleSurface(QWidget* widget)
{
    Surface* surface = surfaceFor(widget);
    if (!surface)
        return;
    if (surface->kind == SurfaceKind::Side && surface->host->isVisible()) {
        setSideVisible(*surface, false);
        m_view->setFocus();
    } else {
        showSurface(widget);
    }
}

void ReaderPane::saveSplitter()
{
    for (const Surface& surface : std::as_const(m_surfaces)) {
        if (surface.kind == SurfaceKind::Side && surface.host->isVisible())
            QSettings().setValue(QStringLiteral("reader/side/") + surface.name, surface.host->width());
    }
}

void ReaderPane::updateZoomLabel()
{
    m_zoomLabel->setText(m_view->fitsWidth() ? tr("Fit") : QStringLiteral("%1%").arg(qRound(m_view->zoom() * 100)));
}

void ReaderPane::updatePageLabel()
{
    if (!isLoaded()) {
        m_pageLabel->clear();
        return;
    }
    const int page = m_view->currentPage();
    const QString label = m_doc->pageLabel(page);
    m_pageLabel->setText(tr("%1 / %2").arg(label.isEmpty() ? QString::number(page + 1) : label).arg(m_doc->pageCount()));
    m_bookmarkButton->setChecked(m_bookmarked.contains(page));
    m_bookmarkButton->setEnabled(true);
    if (m_leftDrawer->isVisible() && m_thumbs->currentRow() != page) {
        QSignalBlocker block(m_thumbs);
        m_thumbs->setCurrentRow(page);
    }
}

void ReaderPane::showToast(const QString& text)
{
    m_toast->setText(text);
    m_toast->adjustSize();
    m_toast->show();
    m_toast->raise();
    positionOverlays();
    m_toastTimer->start();
}

void ReaderPane::setStatus(const QString& text, const QString& tip)
{
    m_statusLabel->setText(text);
    m_statusLabel->setToolTip(tip);
    m_statusLabel->setVisible(!text.isEmpty());
}

void ReaderPane::showShortcuts()
{
    delete m_shortcuts;
    m_shortcuts = new QFrame(this, Qt::Popup);
    m_shortcuts->setObjectName(QStringLiteral("readerShortcuts"));
    m_shortcuts->setAttribute(Qt::WA_StyledBackground);
    m_shortcuts->installEventFilter(this);
    auto* outer = new QVBoxLayout(m_shortcuts);
    outer->setContentsMargins(24, 20, 24, 18);
    outer->setSpacing(14);
    auto* columns = new QHBoxLayout;
    columns->setSpacing(36);
    outer->addLayout(columns);

    QList<QPair<QString, QList<QPair<QString, QString>>>> sections;
    for (const Shortcuts::Entry& entry : Shortcuts::entries()) {
        if (entry.id.startsWith(QLatin1String("library.")))
            continue;
        const QKeySequence key = Shortcuts::key(entry.id);
        if (sections.isEmpty() || sections.last().first != entry.section)
            sections.append({entry.section, {}});
        sections.last().second.append({key.isEmpty() ? tr("none") : key.toString(QKeySequence::NativeText), entry.label});
    }
    const auto native = [](const QKeySequence& key) { return key.toString(QKeySequence::NativeText); };
    sections[0].second.prepend({tr("Shift+Space"), tr("Previous screen")});
    sections[0].second.prepend({tr("Space"), tr("Next screen")});
    sections[1].second.append({tr("Esc"), tr("Back to Select")});
    sections[2].second.append({native(QKeySequence::Copy), tr("Copy the selection")});

    for (const auto& [heading, keys] : std::as_const(sections)) {
        auto* box = new QWidget(m_shortcuts);
        auto* grid = new QGridLayout(box);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(14);
        grid->setVerticalSpacing(7);
        auto* title = new QLabel(heading, box);
        title->setObjectName(QStringLiteral("readerShortcutsHeading"));
        grid->addWidget(title, 0, 0, 1, 2);
        int row = 1;
        for (const auto& [key, what] : keys) {
            auto* keyLabel = new QLabel(key, box);
            keyLabel->setObjectName(QStringLiteral("readerShortcutsKey"));
            grid->addWidget(keyLabel, row, 0, Qt::AlignRight);
            grid->addWidget(new QLabel(what, box), row, 1);
            ++row;
        }
        grid->setRowStretch(row, 1);
        columns->addWidget(box);
    }
    auto* footer = new QLabel(tr("Change any of these in Settings, under Shortcuts."), m_shortcuts);
    footer->setObjectName(QStringLiteral("readerShortcutsFooter"));
    outer->addWidget(footer);

    m_shortcuts->adjustSize();
    const QPoint center = mapToGlobal(rect().center());
    m_shortcuts->move(center - QPoint(m_shortcuts->width() / 2, m_shortcuts->height() / 2));
    m_shortcuts->show();
}

void ReaderPane::positionOverlays()
{
    if (!m_center)
        return;
    const int scrollbar = m_view->verticalScrollBar()->isVisible() ? m_view->verticalScrollBar()->width() : 0;
    const int usable = m_center->width() - scrollbar;
    m_pill->adjustSize();
    m_pill->move((usable - m_pill->width()) / 2, m_center->height() - m_pill->height() - 18);
    if (m_toast->isVisible())
        m_toast->move((usable - m_toast->width()) / 2, m_pill->y() - m_toast->height() - 10);
    if (m_searchBar->isVisible()) {
        m_searchBar->adjustSize();
        m_searchBar->move(usable - m_searchBar->width() - 14, 12);
    }
}

void ReaderPane::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    positionOverlays();
}

bool ReaderPane::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_view->viewport() && event->type() == QEvent::Resize) {
        positionOverlays();
        if (m_restorePending && m_view->viewport()->width() > 100)
            QTimer::singleShot(0, this, &ReaderPane::restorePosition);
        if (m_popover->isVisible())
            showPopover();
    } else if (event->type() == QEvent::LayoutRequest) {
        for (const Surface& surface : std::as_const(m_surfaces)) {
            if (surface.kind == SurfaceKind::Popover && surface.host->isVisible()
                && surface.widget->isAncestorOf(qobject_cast<QWidget*>(watched)))
                QTimer::singleShot(0, this, [this, widget = surface.widget] {
                    if (Surface* fresh = surfaceFor(widget))
                        fitPopover(*fresh);
                });
        }
    } else if (watched == m_shortcuts && (event->type() == QEvent::KeyPress || event->type() == QEvent::MouseButtonPress)) {
        m_shortcuts->hide();
        return true;
    } else if (watched == m_pill && event->type() == QEvent::Leave) {
        m_pillTimer->start();
    } else if (watched == m_searchEdit && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            m_searchDebounce->stop();
            if (m_search->searchString() != m_searchEdit->text().trimmed()) {
                m_searchIndex = -1;
                m_search->setSearchString(m_searchEdit->text().trimmed());
            } else {
                stepSearch(key->modifiers() & Qt::ShiftModifier ? -1 : 1);
            }
            return true;
        }
        if (key->key() == Qt::Key_Escape) {
            closeSearch();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
