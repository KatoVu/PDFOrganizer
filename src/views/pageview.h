#pragma once
#include <QAbstractScrollArea>
#include <QFuture>
#include <QHash>
#include <QPdfDocument>
#include <QPdfLink>
#include <QPdfSearchModel>
#include <QPointer>
#include <QPolygonF>

class QPdfLinkModel;
class QThreadPool;
class QTimer;

/// Something drawn over a page. Coordinates are fractions of the page (0..1),
/// so they survive zoom, DPI and re-rendering.
struct PageMark
{
    QString          id;
    int              page = -1;
    QString          kind;        ///< "highlight", "underline", "note", "ink", "area", or "ai" for a private AI thread
    QList<QPolygonF> shapes;      ///< quads, ink strokes, or one point for a note
    QColor           color;
    bool             mine = false;
    bool             hasThread = false;
    int              comments = 0;    ///< messages in its thread, shown on its marker
    bool             busy = false;    ///< its marker spins: an answer is being written
};

class PageView : public QAbstractScrollArea
{
    Q_OBJECT
    Q_PROPERTY(QColor groundColor READ groundColor WRITE setGroundColor)

public:
    enum class Tool { Select, Highlight, Underline, Note, Pen, Eraser, Area };

    explicit PageView(QWidget* parent = nullptr);
    ~PageView() override;

    void setDocument(QPdfDocument* document);
    QPdfDocument* document() const { return m_doc; }

    int  currentPage() const { return m_currentPage; }
    void goToPage(int page, QPointF location = {});

    qreal zoom() const { return m_zoom; }
    bool  fitsWidth() const { return m_fitWidth; }
    void  setZoom(qreal zoom);
    void  zoomBy(qreal factor);
    void  fitWidth();

    Tool tool() const { return m_tool; }
    void setTool(Tool tool);

    void setSearchModel(QPdfSearchModel* model);
    void showSearchResult(int index);

    void setOwnColor(const QColor& color) { m_ownColor = color; }
    void setMarks(const QList<PageMark>& marks);
    /// Marks kept apart from setMarks(), such as the reader's AI threads.
    void setExtraMarks(const QList<PageMark>& marks);
    void setFocusedMark(const QString& id);
    QString focusedMark() const { return m_focusedMark; }
    /// Scroll so the mark is on screen.
    void revealMark(const QString& id);
    /// Where a mark and its margin marker are, in viewport pixels; empty when it is not drawn.
    QRect markRect(const QString& id) const;
    /// Where page fractions on @p page are, in viewport pixels.
    QRect shapesRect(int page, const QList<QPolygonF>& shapes) const;

    QString          selectedText() const { return m_selectionText; }
    int              selectionPage() const { return m_selectionPage; }
    QList<QPolygonF> selectionShapes() const;
    QRect            selectionRect() const;
    /// The selection is a box dragged with the Area tool rather than a run of text.
    bool             selectionIsArea() const { return m_selectionArea; }
    /// Part of @p page, as page fractions, drawn @p width pixels wide.
    QImage           renderArea(int page, const QRectF& fractions, int width) const;
    void             clearSelection();

    QColor groundColor() const { return m_ground; }
    void   setGroundColor(const QColor& color) { m_ground = color; viewport()->update(); }

signals:
    void currentPageChanged(int page);
    void zoomChanged();
    void selectionFinished();
    void selectionCleared();
    void markActivated(const QString& id);
    void markRequested(PageView::Tool tool, int page, const QList<QPolygonF>& shapes, const QString& quote);
    void notePlaced(int page, QPointF position);
    void markErased(const QString& id);
    void markMenuRequested(const QString& id, QPoint globalPos);
    void pointerMoved();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool viewportEvent(QEvent* event) override;

private:
    void   relayout();
    void   updateScrollRanges();
    void   updateCurrentPage();
    void   zoomAround(qreal zoom, QPoint anchor);
    qreal  pixelsPerPoint() const;
    QRectF pageRect(int page) const;
    int    pageAt(QPoint pos) const;
    QPointF toPoints(int page, QPoint pos) const;
    QPointF toFraction(int page, QPoint pos) const;
    QPointF fromFraction(const QRectF& pageRect, QPointF fraction) const;
    QString markAt(QPoint pos) const;
    void    eraseAt(QPoint pos);
    QPdfLink linkAt(QPoint pos) const;
    struct RenderJob
    {
        int   page = -1;
        QSize full;   ///< the whole page in device pixels
        QRect clip;   ///< empty: the whole page, else one tile of it
    };
    static QImage render(QPdfDocument* doc, const RenderJob& job);
    void   paintPage(QPainter& painter, int page, const QRectF& rect);
    void   pumpRenders();
    void   waitForRender();
    void   startZooming();
    void   paintMarks(QPainter& painter, int page, const QRectF& rect);
    void   paintSearchHits(QPainter& painter, int page, const QRectF& rect);
    QRectF markBounds(const PageMark& mark, const QRectF& rect) const;
    /// Where each thread's marker sits in the margin beside @p page, nudged apart so none overlap.
    QHash<QString, QRectF> threadMarkers(int page, const QRectF& rect) const;
    void paintBubble(QPainter& painter, const QRectF& box, const PageMark& mark, bool loud) const;
    void paintAiMarker(QPainter& painter, const QRectF& box, const PageMark& mark, bool loud) const;

    QPointer<QPdfDocument>    m_doc;
    QThreadPool*              m_pool = nullptr;
    QPdfLinkModel*            m_links = nullptr;
    QPointer<QPdfSearchModel> m_search;
    int                       m_searchIndex = -1;

    QList<QSizeF>             m_pointSizes;
    QList<QRectF>             m_pages;     ///< document coordinates at the current zoom
    QSizeF                    m_docSize;
    QHash<int, QImage>        m_cache;     ///< whole pages, kept as previews while zoom changes
    QHash<quint64, QImage>    m_tiles;
    QList<RenderJob>          m_wanted;
    QFuture<QImage>           m_rendering;
    bool                      m_busy = false;
    bool                      m_zooming = false;
    QTimer*                   m_settle = nullptr;

    qreal m_zoom = 1.0;
    bool  m_fitWidth = true;
    int   m_currentPage = 0;
    Tool  m_tool = Tool::Select;
    QColor m_ground = QColor(0xd4, 0xd6, 0xda);
    QColor m_ownColor = QColor(0xf5, 0xc2, 0x1b);

    QList<PageMark> m_marks;
    QList<PageMark> m_extraMarks;
    QTimer*         m_spinner = nullptr;
    QString         m_focusedMark;
    QString         m_hoverMark;

    bool          m_pressed = false;
    bool          m_dragged = false;
    QPoint        m_pressPos;
    int           m_pressPage = -1;
    QPointF       m_selectionStart;
    int           m_selectionPage = -1;
    QString          m_selectionText;
    QList<QPolygonF> m_selectionBounds;   ///< page points
    bool          m_selectionArea = false;
    QPolygonF     m_ink;
};
