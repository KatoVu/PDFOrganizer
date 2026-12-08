#pragma once
#include <QWidget>
#include <functional>

#include "views/pageview.h"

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

/// One open paper: the page view, its drawers and the floating controls.
class ReaderPane : public QWidget
{
    Q_OBJECT

public:
    /// Fixed slots in the selection popover, left to right.
    enum PopoverSlot { HighlightSlot = 10, CommentSlot = 20, ExplainSlot = 30, CopySlot = 40, CiteSlot = 50 };

    ReaderPane(const QString& filePath, DatabaseManager* db, QWidget* parent = nullptr);
    ~ReaderPane() override;

    QString       filePath() const { return m_filePath; }
    QString       title() const { return m_title; }
    bool          isLoaded() const;
    PageView*     view() const { return m_view; }
    QPdfDocument* document() const { return m_doc; }

    void addDrawerTab(QWidget* page, const QString& label);
    void showDrawerTab(QWidget* page);
    void addPopoverAction(PopoverSlot slot, const QString& text, std::function<void()> handler);
    /// Space in the title strip for presence avatars and similar.
    QHBoxLayout* stripExtras() const { return m_stripExtras; }

    /// Open the find bar on @p text and jump to its first hit.
    void search(const QString& text);
    void setTool(PageView::Tool tool);
    void setFocusMode(bool on);
    bool focusMode() const { return m_focusMode; }
    /// A short message above the tool pill that fades by itself.
    void showToast(const QString& text);
    /// Quiet status at the right of the title strip, such as whether marks are saved.
    void setStatus(const QString& text, const QString& tip = {});

signals:
    void toolChanged(PageView::Tool tool);
    void focusModeChanged(bool on);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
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
    void toggleRightDrawer();
    void openSearch();
    void closeSearch();
    void stepSearch(int delta);
    void updateSearchCount();
    void updateZoomLabel();
    void updatePageLabel();
    void requestVisibleThumbnails();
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
    QToolButton*  m_rightToggle = nullptr;
    QSplitter*    m_splitter = nullptr;
    QTabWidget*   m_leftDrawer = nullptr;
    QTabWidget*   m_rightDrawer = nullptr;
    QWidget*      m_center = nullptr;
    QStackedWidget* m_centerStack = nullptr;
    QLabel*       m_errorLabel = nullptr;

    QPdfBookmarkModel* m_outline = nullptr;
    QTreeView*         m_outlineView = nullptr;
    QStackedWidget*    m_outlineStack = nullptr;
    QListWidget*       m_thumbs = nullptr;
    QPdfPageRenderer*  m_thumbRenderer = nullptr;
    QSet<int>          m_thumbsRequested;

    QFrame*                 m_pill = nullptr;
    QGraphicsOpacityEffect* m_pillOpacity = nullptr;
    QPropertyAnimation*     m_pillFade = nullptr;
    QTimer*                 m_pillTimer = nullptr;
    QList<QToolButton*>     m_toolButtons;
    QToolButton*            m_zoomLabel = nullptr;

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
