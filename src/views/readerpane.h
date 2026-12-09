#pragma once
#include <QWidget>
#include <functional>

#include "views/pageview.h"
#include "views/readerstyle.h"

class DatabaseManager;
class QFrame;
class QGraphicsOpacityEffect;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPdfBookmarkModel;
class QPdfDocument;
class QPdfPageRenderer;
class QPdfSearchModel;
class QPropertyAnimation;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QToolButton;
class QTreeView;
class QTreeWidget;

/// One open paper: the page view, its drawers and the floating controls.
class ReaderPane : public QWidget
{
    Q_OBJECT

public:
    /// Fixed slots in the selection popover, left to right.
    enum PopoverSlot { HighlightSlot = 10, CommentSlot = 20, ExplainSlot = 30, AskSlot = 35, CopySlot = 40, CiteSlot = 50 };

    /// Where a tool lives: a panel beside the page, a card under its button, or a tab of its own.
    enum class SurfaceKind { Side, Popover, Tab };

    ReaderPane(const QString& filePath, DatabaseManager* db, QWidget* parent = nullptr);
    ~ReaderPane() override;

    QString       filePath() const { return m_filePath; }
    QString       title() const { return m_title; }
    bool          isLoaded() const;
    PageView*     view() const { return m_view; }
    QPdfDocument* document() const { return m_doc; }

    /// Give a tool its button in the title strip, and @p key to open and close it.
    void addSurface(QWidget* widget, SurfaceKind kind, ReaderStyle::Icon icon, const QString& name,
                    const QString& shortcutId = {});
    void showSurface(QWidget* widget);
    bool surfaceVisible(QWidget* widget) const;
    /// The area over the page where floating cards go.
    QWidget* overlayHost() const { return m_center; }
    void toggleSurface(QWidget* widget);
    void addPopoverAction(PopoverSlot slot, const QString& text, std::function<void()> handler);
    void addPopoverWidget(PopoverSlot slot, QWidget* widget);
    void hidePopover();
    /// Before the paper closes, each of these may name something closing it throws away.
    void addCloseWarning(std::function<QString()> warning) { m_closeWarnings << std::move(warning); }
    QStringList closeWarnings() const;
    /// Esc asks these first, most recent last; one that returns true has used the key.
    void addEscapeHandler(std::function<bool()> handler) { m_escapeHandlers << std::move(handler); }
    /// Space in the title strip for presence avatars and similar.
    QHBoxLayout* stripExtras() const { return m_stripExtras; }

    /// Open the find bar on @p text and jump to its first hit.
    void search(const QString& text);
    void setTool(PageView::Tool tool);
    /// The color new highlights, underlines, drawings and notes take.
    QColor markColor() const { return m_markColor; }
    void   setMarkColor(const QColor& color);
    void setFocusMode(bool on);
    bool focusMode() const { return m_focusMode; }
    /// A short message above the tool pill that fades by itself.
    void showToast(const QString& text);
    /// Quiet status at the right of the title strip, such as whether marks are saved.
    void setStatus(const QString& text, const QString& tip = {});

signals:
    void toolChanged(PageView::Tool tool);
    void markColorChanged(const QColor& color);
    void focusModeChanged(bool on);
    void openFileRequested();
    void libraryRequested();
    /// A Tab surface wants showing; the window gives it a tab titled @p name.
    void tabRequested(QWidget* page, const QString& name);
    /// Another paper, named in a comment, wants opening.
    void paperRequested(const QString& path);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Surface
    {
        QWidget*     widget;
        SurfaceKind  kind;
        QToolButton* button;
        QFrame*      host;
        QString      name;
    };

    Surface* surfaceFor(QWidget* widget);
    void setSideVisible(const Surface& surface, bool visible);
    void fitPopover(const Surface& surface);
    void load();
    QWidget* buildStrip();
    QWidget* buildLeftDrawer();
    void buildPill(QWidget* host);
    void buildPopover(QWidget* host);
    void buildSearch(QWidget* host);
    void installShortcuts();
    void positionOverlays();
    void showShortcuts();
    void showPopover();
    void bumpPill();
    void fadePill();
    void toggleLeftDrawer();
    void openSearch();
    void closeSearch();
    void stepSearch(int delta);
    void updateSearchCount();
    void updateZoomLabel();
    void updatePageLabel();
    void requestVisibleThumbnails();
    QWidget* buildBookmarks();
    void toggleBookmark();
    void refreshBookmarks();
    QString sectionTitle(int page) const;
    void restorePosition();
    void savePosition();
    void saveSplitter();

    QString          m_filePath;
    QString          m_title;
    DatabaseManager* m_db;
    QPdfDocument*    m_doc;
    PageView*        m_view = nullptr;
    bool             m_restorePending = true;
    bool             m_focusMode = false;

    QWidget*      m_strip = nullptr;
    QLabel*       m_titleLabel = nullptr;
    QLabel*       m_pageLabel = nullptr;
    QLabel*       m_statusLabel = nullptr;
    QLabel*       m_toast = nullptr;
    QTimer*       m_toastTimer = nullptr;
    QFrame*       m_shortcuts = nullptr;
    QHBoxLayout*  m_stripExtras = nullptr;
    QToolButton*  m_leftToggle = nullptr;
    QHBoxLayout*  m_surfaceButtons = nullptr;
    QList<Surface> m_surfaces;
    QSplitter*    m_splitter = nullptr;
    QTabWidget*   m_leftDrawer = nullptr;
    QWidget*      m_center = nullptr;
    QList<std::function<bool()>> m_escapeHandlers;
    QList<std::function<QString()>> m_closeWarnings;
    QStackedWidget* m_centerStack = nullptr;
    QLabel*       m_errorLabel = nullptr;

    QPdfBookmarkModel* m_outline = nullptr;
    QTreeView*         m_outlineView = nullptr;
    QStackedWidget*    m_outlineStack = nullptr;
    QListWidget*       m_thumbs = nullptr;
    QPdfPageRenderer*  m_thumbRenderer = nullptr;
    QSet<int>          m_thumbsRequested;
    QTreeWidget*       m_bookmarkList = nullptr;
    QStackedWidget*    m_bookmarkStack = nullptr;
    QLabel*            m_bookmarkEmpty = nullptr;
    QToolButton*       m_bookmarkButton = nullptr;
    QSet<int>          m_bookmarked;

    QFrame*                 m_pill = nullptr;
    QGraphicsOpacityEffect* m_pillOpacity = nullptr;
    QPropertyAnimation*     m_pillFade = nullptr;
    QTimer*                 m_pillTimer = nullptr;
    QList<QToolButton*>     m_toolButtons;
    QToolButton*            m_zoomLabel = nullptr;
    QToolButton*            m_colorButton = nullptr;
    QColor                  m_markColor;

    QFrame*      m_popover = nullptr;
    QHBoxLayout* m_popoverLayout = nullptr;
    QList<int>   m_popoverSlots;

    QFrame*          m_searchBar = nullptr;
    QLineEdit*       m_searchEdit = nullptr;
    QLabel*          m_searchCount = nullptr;
    QPdfSearchModel* m_search = nullptr;
    QTimer*          m_searchDebounce = nullptr;
    int              m_searchIndex = -1;
};
