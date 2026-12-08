#include "pageview.h"

#include <tuple>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QKeyEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPdfLinkModel>
#include <QPdfSearchModel>
#include <QPdfSelection>
#include <QSet>
#include <QScrollBar>
#include <QThreadPool>
#include <QTime>
#include <QTimer>
#include <QWheelEvent>
#include <QtConcurrent>
#include <cmath>

namespace {
constexpr qreal kMargin = 36;
constexpr qreal kSpacing = 14;
constexpr qreal kMinZoom = 0.25;
constexpr qreal kMaxZoom = 6.0;
const QColor kSelection(77, 142, 255, 80);
const QColor kSearchHit(77, 142, 255, 46);
const QColor kSearchCurrent(77, 142, 255, 130);
// Above this many device pixels a page is drawn in tiles, so deep zoom never renders a whole huge page.
constexpr qint64 kWholePageBudget = 2400 * 3200;
constexpr int kTile = 512;

QCursor eraserCursor()
{
    QPixmap pixmap(20, 20);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(Qt::white, 3));
    painter.drawEllipse(QRectF(3, 3, 14, 14));
    painter.setPen(QPen(QColor(30, 32, 36), 1.5));
    painter.drawEllipse(QRectF(3, 3, 14, 14));
    return QCursor(pixmap, 10, 10);
}

qreal distanceToSegment(QPointF p, QPointF a, QPointF b)
{
    const QPointF ab = b - a;
    const qreal length = QPointF::dotProduct(ab, ab);
    const qreal t = length > 0 ? qBound(0.0, QPointF::dotProduct(p - a, ab) / length, 1.0) : 0.0;
    return QLineF(p, a + t * ab).length();
}

quint64 tileKey(int page, int fullWidth, int column, int row)
{
    return (quint64(page) << 48) | (quint64(fullWidth & 0xffff) << 32) | (quint64(column & 0xffff) << 16)
        | quint64(row & 0xffff);
}
}

PageView::PageView(QWidget* parent)
    : QAbstractScrollArea(parent)
    , m_pool(new QThreadPool(this))
    , m_links(new QPdfLinkModel(this))
    , m_settle(new QTimer(this))
{
    // PDFium renders one page at a time anyway; one worker keeps the queue ours to reorder.
    m_pool->setMaxThreadCount(1);
    m_settle->setSingleShot(true);
    m_settle->setInterval(120);
    connect(m_settle, &QTimer::timeout, this, [this] {
        m_zooming = false;
        viewport()->update();
    });

    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    verticalScrollBar()->setSingleStep(40);
    horizontalScrollBar()->setSingleStep(40);
}

PageView::~PageView()
{
    waitForRender();
}

void PageView::waitForRender()
{
    m_wanted.clear();
    m_rendering.waitForFinished();
}

void PageView::setDocument(QPdfDocument* document)
{
    waitForRender();
    if (m_doc)
        disconnect(m_doc, nullptr, this, nullptr);
    m_doc = document;
    if (document)
        m_links->setDocument(document);
    m_cache.clear();
    m_tiles.clear();
    m_pointSizes.clear();
    clearSelection();
    if (m_doc) {
        connect(m_doc, &QPdfDocument::statusChanged, this, [this](QPdfDocument::Status status) {
            waitForRender();
            m_cache.clear();
            m_tiles.clear();
            m_pointSizes.clear();
            if (status == QPdfDocument::Status::Ready) {
                for (int i = 0; i < m_doc->pageCount(); ++i)
                    m_pointSizes << m_doc->pagePointSize(i);
            }
            relayout();
            viewport()->update();
        });
        if (m_doc->status() == QPdfDocument::Status::Ready) {
            for (int i = 0; i < m_doc->pageCount(); ++i)
                m_pointSizes << m_doc->pagePointSize(i);
        }
    }
    relayout();
    viewport()->update();
}

qreal PageView::pixelsPerPoint() const
{
    return m_zoom * logicalDpiY() / 72.0;
}

void PageView::relayout()
{
    m_pages.clear();
    if (m_pointSizes.isEmpty()) {
        m_docSize = {};
        updateScrollRanges();
        return;
    }

    QList<QSizeF> sizes = m_pointSizes;

    if (m_fitWidth) {
        qreal widest = 0;
        for (const QSizeF& size : sizes)
            widest = qMax(widest, size.width());
        const qreal available = viewport()->width() - 2 * kMargin;
        if (widest > 0 && available > 64)
            m_zoom = qBound(kMinZoom, available / (widest * logicalDpiY() / 72.0), kMaxZoom);
    }

    const qreal scale = pixelsPerPoint();
    qreal widest = 0;
    for (QSizeF& size : sizes) {
        size *= scale;
        widest = qMax(widest, size.width());
    }
    const qreal docWidth = widest + 2 * kMargin;
    const qreal span = qMax(docWidth, qreal(viewport()->width()));
    qreal y = kMargin;
    for (const QSizeF& size : sizes) {
        m_pages << QRectF(std::floor((span - size.width()) / 2), std::floor(y), std::round(size.width()),
                          std::round(size.height()));
        y += size.height() + kSpacing;
    }
    m_docSize = QSizeF(docWidth, y - kSpacing + kMargin);
    updateScrollRanges();
}

void PageView::updateScrollRanges()
{
    const QSize vp = viewport()->size();
    horizontalScrollBar()->setRange(0, qMax(0, int(std::ceil(m_docSize.width())) - vp.width()));
    horizontalScrollBar()->setPageStep(vp.width());
    verticalScrollBar()->setRange(0, qMax(0, int(std::ceil(m_docSize.height())) - vp.height()));
    verticalScrollBar()->setPageStep(vp.height());
}

QRectF PageView::pageRect(int page) const
{
    if (page < 0 || page >= m_pages.size())
        return {};
    return m_pages[page].translated(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
}

int PageView::pageAt(QPoint pos) const
{
    for (int i = 0; i < m_pages.size(); ++i) {
        if (pageRect(i).contains(pos))
            return i;
    }
    return -1;
}

QPointF PageView::toPoints(int page, QPoint pos) const
{
    const QRectF r = pageRect(page);
    const qreal scale = pixelsPerPoint();
    return QPointF((pos.x() - r.left()) / scale, (pos.y() - r.top()) / scale);
}

QPointF PageView::toFraction(int page, QPoint pos) const
{
    const QRectF r = pageRect(page);
    if (r.isEmpty())
        return {};
    return QPointF((pos.x() - r.left()) / r.width(), (pos.y() - r.top()) / r.height());
}

QPointF PageView::fromFraction(const QRectF& rect, QPointF fraction) const
{
    return QPointF(rect.left() + fraction.x() * rect.width(), rect.top() + fraction.y() * rect.height());
}

void PageView::updateCurrentPage()
{
    if (m_pages.isEmpty())
        return;
    const qreal probe = verticalScrollBar()->value() + viewport()->height() / 3.0;
    int page = 0;
    for (int i = 0; i < m_pages.size(); ++i) {
        if (m_pages[i].top() <= probe)
            page = i;
        else
            break;
    }
    if (page != m_currentPage) {
        m_currentPage = page;
        emit currentPageChanged(page);
    }
}

void PageView::goToPage(int page, QPointF location)
{
    if (m_pages.isEmpty())
        return;
    page = qBound(0, page, int(m_pages.size()) - 1);
    const QRectF r = m_pages[page];
    const qreal scale = pixelsPerPoint();
    if (location.isNull()) {
        verticalScrollBar()->setValue(int(r.top() - kMargin / 2));
    } else {
        verticalScrollBar()->setValue(int(r.top() + location.y() * scale - 48));
        if (horizontalScrollBar()->maximum() > 0)
            horizontalScrollBar()->setValue(int(r.left() + location.x() * scale - 48));
    }
    updateCurrentPage();
}

void PageView::zoomAround(qreal zoom, QPoint anchor)
{
    int page = pageAt(anchor);
    if (page < 0)
        page = m_currentPage;
    const QPointF fraction = toFraction(page, anchor);

    const qreal before = m_zoom;
    m_zoom = qBound(kMinZoom, zoom, kMaxZoom);
    relayout();
    if (!qFuzzyCompare(before, m_zoom))
        startZooming();

    if (page >= 0 && page < m_pages.size()) {
        const QPointF doc = fromFraction(m_pages[page], fraction);
        horizontalScrollBar()->setValue(int(std::round(doc.x() - anchor.x())));
        verticalScrollBar()->setValue(int(std::round(doc.y() - anchor.y())));
    }
    viewport()->update();
    updateCurrentPage();
    emit zoomChanged();
}

void PageView::setZoom(qreal zoom)
{
    m_fitWidth = false;
    zoomAround(zoom, viewport()->rect().center());
}

void PageView::zoomBy(qreal factor)
{
    setZoom(m_zoom * factor);
}

void PageView::fitWidth()
{
    m_fitWidth = true;
    zoomAround(m_zoom, QPoint(viewport()->width() / 2, 0));
}

void PageView::setTool(Tool tool)
{
    m_tool = tool;
    m_ink.clear();
    viewport()->unsetCursor();
    viewport()->update();
}

void PageView::setSearchModel(QPdfSearchModel* model)
{
    m_search = model;
    m_searchIndex = -1;
    if (model) {
        connect(model, &QAbstractItemModel::modelReset, viewport(), qOverload<>(&QWidget::update));
        connect(model, &QAbstractItemModel::rowsInserted, viewport(), qOverload<>(&QWidget::update));
    }
    viewport()->update();
}

void PageView::showSearchResult(int index)
{
    m_searchIndex = index;
    if (m_search && index >= 0) {
        const QPdfLink link = m_search->resultAtIndex(index);
        if (link.isValid() && link.page() < m_pages.size()) {
            const QList<QRectF> rects = link.rectangles();
            const qreal top = m_pages[link.page()].top()
                + (rects.isEmpty() ? 0 : rects.first().top() * pixelsPerPoint());
            const qreal visibleTop = verticalScrollBar()->value();
            if (top < visibleTop + 24 || top > visibleTop + viewport()->height() - 48)
                verticalScrollBar()->setValue(int(top - viewport()->height() / 3.0));
            updateCurrentPage();
        }
    }
    viewport()->update();
}

void PageView::setMarks(const QList<PageMark>& marks)
{
    m_marks = marks + m_extraMarks;
    if (!m_hoverMark.isEmpty()
        && std::none_of(m_marks.cbegin(), m_marks.cend(), [this](const PageMark& m) { return m.id == m_hoverMark; }))
        m_hoverMark.clear();
    viewport()->update();
}

void PageView::setExtraMarks(const QList<PageMark>& marks)
{
    QSet<QString> old;
    for (const PageMark& mark : std::as_const(m_extraMarks))
        old.insert(mark.id);
    m_marks.removeIf([&old](const PageMark& mark) { return old.contains(mark.id); });
    m_extraMarks = marks;
    setMarks(m_marks);

    const bool busy = std::any_of(marks.cbegin(), marks.cend(), [](const PageMark& m) { return m.busy; });
    if (busy && !m_spinner) {
        m_spinner = new QTimer(this);
        m_spinner->setInterval(60);
        connect(m_spinner, &QTimer::timeout, viewport(), qOverload<>(&QWidget::update));
    }
    if (m_spinner)
        busy ? m_spinner->start() : m_spinner->stop();
}

void PageView::setFocusedMark(const QString& id)
{
    m_focusedMark = id;
    viewport()->update();
}

QRect PageView::shapesRect(int page, const QList<QPolygonF>& shapes) const
{
    const QRectF rect = pageRect(page);
    if (rect.isEmpty())
        return {};
    QRectF bounds;
    for (const QPolygonF& shape : shapes) {
        for (const QPointF& f : shape)
            bounds |= QRectF(fromFraction(rect, f), QSizeF(1, 1));
    }
    return bounds.toAlignedRect();
}

QRect PageView::markRect(const QString& id) const
{
    for (const PageMark& mark : std::as_const(m_marks)) {
        if (mark.id != id)
            continue;
        const QRectF rect = pageRect(mark.page);
        if (rect.isEmpty())
            return {};
        return (markBounds(mark, rect) | threadMarkers(mark.page, rect).value(mark.id)).toAlignedRect();
    }
    return {};
}

void PageView::revealMark(const QString& id)
{
    for (const PageMark& mark : std::as_const(m_marks)) {
        if (mark.id != id || mark.page < 0 || mark.page >= m_pages.size())
            continue;
        const QRectF bounds = markBounds(mark, m_pages[mark.page]);
        const qreal visibleTop = verticalScrollBar()->value();
        if (bounds.top() < visibleTop || bounds.bottom() > visibleTop + viewport()->height())
            verticalScrollBar()->setValue(int(bounds.top() - viewport()->height() / 3.0));
        updateCurrentPage();
        return;
    }
}

QList<QPolygonF> PageView::selectionShapes() const
{
    QList<QPolygonF> shapes;
    if (!m_doc || m_selectionPage < 0)
        return shapes;
    const QSizeF size = m_doc->pagePointSize(m_selectionPage);
    for (const QPolygonF& polygon : m_selectionBounds) {
        QPolygonF normalized;
        for (const QPointF& point : polygon)
            normalized << QPointF(point.x() / size.width(), point.y() / size.height());
        shapes << normalized;
    }
    return shapes;
}

QImage PageView::renderArea(int page, const QRectF& fractions, int width) const
{
    if (!m_doc || page < 0 || page >= m_doc->pageCount() || fractions.width() <= 0 || fractions.height() <= 0)
        return {};
    const QSizeF points = m_doc->pagePointSize(page);
    // The whole page at the size that makes the box @p width wide, clipped to the box.
    const qreal scale = qMin(width / (fractions.width() * points.width()), 4000.0 / qMax(points.width(), points.height()));
    const QSize full = (points * scale).toSize();
    const QRect clip = QRectF(fractions.left() * full.width(), fractions.top() * full.height(),
                              fractions.width() * full.width(), fractions.height() * full.height())
                           .toAlignedRect()
                           .intersected(QRect(QPoint(0, 0), full));
    if (clip.isEmpty())
        return {};
    return render(m_doc, {page, full, clip});
}

QRect PageView::selectionRect() const
{
    if (m_selectionPage < 0 || m_selectionBounds.isEmpty())
        return {};
    const QRectF page = pageRect(m_selectionPage);
    const qreal scale = pixelsPerPoint();
    QRectF bounds;
    for (const QPolygonF& polygon : m_selectionBounds) {
        const QRectF r = polygon.boundingRect();
        bounds |= QRectF(page.left() + r.left() * scale, page.top() + r.top() * scale, r.width() * scale,
                         r.height() * scale);
    }
    return bounds.toAlignedRect();
}

void PageView::clearSelection()
{
    if (m_selectionText.isEmpty() && m_selectionBounds.isEmpty())
        return;
    m_selectionText.clear();
    m_selectionBounds.clear();
    m_selectionPage = -1;
    m_selectionArea = false;
    viewport()->update();
    emit selectionCleared();
}

QImage PageView::render(QPdfDocument* doc, const RenderJob& job)
{
    QPdfDocumentRenderOptions options;
    QSize size = job.full;
    if (!job.clip.isEmpty()) {
        options.setScaledSize(job.full);
        options.setScaledClipRect(job.clip);
        size = job.clip.size();
    }
    const QImage raw = doc->render(job.page, size, options);
    // Opaque RGB32 blits without per-paint conversion; PDFium hands back unpremultiplied ARGB32.
    QImage page(raw.size(), QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter(&page).drawImage(0, 0, raw);
    return page;
}

void PageView::startZooming()
{
    m_zooming = true;
    m_settle->start();
}

void PageView::pumpRenders()
{
    if (m_busy || m_wanted.isEmpty() || !m_doc)
        return;
    const RenderJob job = m_wanted.takeFirst();
    m_busy = true;
    QPdfDocument* doc = m_doc;
    m_rendering = QtConcurrent::run(m_pool, [doc, job] { return render(doc, job); });
    m_rendering.then(this, [this, job](const QImage& image) {
        m_busy = false;
        if (job.clip.isEmpty())
            m_cache.insert(job.page, image);
        else
            m_tiles.insert(tileKey(job.page, job.full.width(), job.clip.x() / kTile, job.clip.y() / kTile), image);
        viewport()->update();
    });
}

void PageView::paintPage(QPainter& painter, int page, const QRectF& r)
{
    const qreal dpr = devicePixelRatioF();
    const QSize full = (r.size() * dpr).toSize();
    const QImage preview = m_cache.value(page);
    if (preview.isNull())
        painter.fillRect(r, Qt::white);
    else
        painter.drawImage(r, preview);
    if (m_zooming)
        return;

    const qint64 area = qint64(full.width()) * full.height();
    if (area <= kWholePageBudget) {
        if (preview.size() != full)
            m_wanted << RenderJob{page, full, {}};
        return;
    }
    if (preview.isNull())
        m_wanted << RenderJob{page, full.scaled(full * std::sqrt(double(kWholePageBudget) / area), Qt::KeepAspectRatio), {}};

    const QRectF shown = r.intersected(QRectF(viewport()->rect()));
    if (shown.isEmpty())
        return;
    const QRect device = QRectF((shown.topLeft() - r.topLeft()) * dpr, shown.size() * dpr).toAlignedRect();
    const QRect bounds(QPoint(0, 0), full);
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    for (int row = device.top() / kTile; row <= device.bottom() / kTile; ++row) {
        for (int column = device.left() / kTile; column <= device.right() / kTile; ++column) {
            const QRect clip = QRect(column * kTile, row * kTile, kTile, kTile).intersected(bounds);
            if (clip.isEmpty())
                continue;
            const QImage tile = m_tiles.value(tileKey(page, full.width(), column, row));
            if (tile.isNull())
                m_wanted << RenderJob{page, full, clip};
            else
                painter.drawImage(QRectF(r.topLeft() + QPointF(clip.topLeft()) / dpr, QSizeF(clip.size()) / dpr), tile);
        }
    }
    painter.restore();
}

void PageView::paintEvent(QPaintEvent* event)
{
    QPainter painter(viewport());
    painter.fillRect(event->rect(), m_ground);
    if (m_pages.isEmpty())
        return;

    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, !m_zooming);
    m_wanted.clear();
    const QRectF visible = viewport()->rect();
    int first = -1;
    int last = -1;
    for (int i = 0; i < m_pages.size(); ++i) {
        const QRectF r = pageRect(i);
        if (r.bottom() < visible.top() - 40)
            continue;
        if (r.top() > visible.bottom() + 40)
            break;
        if (first < 0)
            first = i;
        last = i;

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 34));
        painter.drawRoundedRect(r.adjusted(-1, 0, 1, 2), 2, 2);
        painter.setBrush(QColor(0, 0, 0, 16));
        painter.drawRoundedRect(r.adjusted(-3, 1, 3, 6), 4, 4);
        paintPage(painter, i, r);

        paintSearchHits(painter, i, r);
        paintMarks(painter, i, r);

        if (i == m_selectionPage && m_selectionArea) {
            const qreal scale = pixelsPerPoint();
            for (const QPolygonF& polygon : std::as_const(m_selectionBounds)) {
                const QRectF b = polygon.boundingRect();
                const QRectF box(r.left() + b.left() * scale, r.top() + b.top() * scale, b.width() * scale,
                                 b.height() * scale);
                painter.setBrush(QColor(0x4d, 0x8e, 0xff, 30));
                painter.setPen(QPen(QColor(0x4d, 0x8e, 0xff), 1.5, Qt::DashLine));
                painter.drawRect(box);
            }
        } else if (i == m_selectionPage) {
            const qreal scale = pixelsPerPoint();
            painter.setPen(Qt::NoPen);
            painter.setBrush(kSelection);
            for (const QPolygonF& polygon : std::as_const(m_selectionBounds)) {
                QPolygonF mapped;
                for (const QPointF& p : polygon)
                    mapped << QPointF(r.left() + p.x() * scale, r.top() + p.y() * scale);
                painter.drawPolygon(mapped);
            }
        }

        if (i == m_pressPage && m_tool == Tool::Pen && m_ink.size() > 1) {
            QPolygonF mapped;
            for (const QPointF& f : std::as_const(m_ink))
                mapped << fromFraction(r, f);
            painter.setPen(QPen(m_ownColor.darker(125), qMax(1.5, 1.4 * pixelsPerPoint()), Qt::SolidLine,
                                Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPolyline(mapped);
        }
    }

    const qreal dpr = devicePixelRatioF();
    for (auto it = m_cache.begin(); it != m_cache.end();) {
        if (it.key() < first - 2 || it.key() > last + 2)
            it = m_cache.erase(it);
        else
            ++it;
    }
    for (auto it = m_tiles.begin(); it != m_tiles.end();) {
        const int page = int(it.key() >> 48);
        const int width = int((it.key() >> 32) & 0xffff);
        const bool current = page >= first && page <= last && page < m_pages.size()
            && width == (int(qRound(m_pages[page].width() * dpr)) & 0xffff);
        if (current || m_zooming)
            ++it;
        else
            it = m_tiles.erase(it);
    }
    pumpRenders();
}

void PageView::paintSearchHits(QPainter& painter, int page, const QRectF& rect)
{
    if (!m_search || m_search->searchString().isEmpty())
        return;
    const qreal scale = pixelsPerPoint();
    const QPdfLink current = m_searchIndex >= 0 ? m_search->resultAtIndex(m_searchIndex) : QPdfLink();
    const bool currentHere = current.isValid() && current.page() == page;
    painter.setPen(Qt::NoPen);
    const QList<QPdfLink> hits = m_search->resultsOnPage(page);
    for (const QPdfLink& hit : hits) {
        const bool isCurrent = currentHere && hit.rectangles() == current.rectangles();
        painter.setBrush(isCurrent ? kSearchCurrent : kSearchHit);
        for (const QRectF& r : hit.rectangles()) {
            painter.drawRect(QRectF(rect.left() + r.left() * scale, rect.top() + r.top() * scale,
                                    r.width() * scale, r.height() * scale));
        }
    }
}

QRectF PageView::markBounds(const PageMark& mark, const QRectF& rect) const
{
    QRectF bounds;
    for (const QPolygonF& shape : mark.shapes) {
        for (const QPointF& f : shape)
            bounds |= QRectF(fromFraction(rect, f), QSizeF(0.01, 0.01));
    }
    if (mark.kind == QLatin1String("note"))
        bounds = QRectF(bounds.topLeft() - QPointF(12, 12), QSizeF(26, 24));
    return bounds;
}

QHash<QString, QRectF> PageView::threadMarkers(int page, const QRectF& rect) const
{
    // Whole pixels, then comments before AI threads: marks on one line keep their order when a
    // saved comment's shape comes back a rounding error away from the AI thread it was left from.
    QList<std::tuple<int, bool, QString>> tops;
    for (const PageMark& mark : m_marks) {
        if (mark.page == page && mark.hasThread && mark.kind != QLatin1String("note"))
            tops.append({qRound(markBounds(mark, rect).top()), mark.kind == QLatin1String("ai"), mark.id});
    }
    std::sort(tops.begin(), tops.end());
    QHash<QString, QRectF> markers;
    qreal next = -1e9;
    for (const auto& [top, ai, id] : std::as_const(tops)) {
        const qreal y = qMax(qreal(top - 2), next);
        markers.insert(id, QRectF(rect.right() + 7, y, 24, 22));
        next = y + 26;
    }
    return markers;
}

void PageView::paintBubble(QPainter& painter, const QRectF& box, const PageMark& mark, bool loud) const
{
    QPainterPath bubble;
    const QRectF body = box.adjusted(0, 0, 0, -5);
    bubble.addRoundedRect(body, 6, 6);
    QPainterPath tail;
    tail.addPolygon(QPolygonF{{body.left() + 5, body.bottom() - 2}, {body.left() + 5, box.bottom()},
                              {body.left() + 12, body.bottom() - 2}});
    bubble = bubble.united(tail);

    QColor fill = mark.color;
    fill.setAlpha(loud ? 255 : 170);
    painter.save();
    if (mark.kind == QLatin1String("ai")) {
        paintAiMarker(painter, box, mark, loud);
        painter.restore();
        return;
    }
    if (loud) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 60));
        painter.drawPath(bubble.translated(0, 1.5));
    }
    painter.setPen(QPen(mark.color.darker(loud ? 150 : 125), 1));
    painter.setBrush(fill);
    painter.drawPath(bubble);
    const QColor ink(0x1e, 0x20, 0x24, loud ? 235 : 190);
    if (mark.comments > 1) {
        QFont font = painter.font();
        font.setPixelSize(11);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(ink);
        painter.drawText(body, Qt::AlignCenter, mark.comments > 99 ? QStringLiteral("99") : QString::number(mark.comments));
    } else {
        painter.setPen(QPen(ink, 1.6, Qt::SolidLine, Qt::RoundCap));
        const QPointF c = body.center();
        painter.drawLine(QPointF(c.x() - 5.5, c.y() - 2.5), QPointF(c.x() + 5.5, c.y() - 2.5));
        painter.drawLine(QPointF(c.x() - 5.5, c.y() + 2.5), QPointF(c.x() + 2, c.y() + 2.5));
    }
    painter.restore();
}

void PageView::paintAiMarker(QPainter& painter, const QRectF& box, const PageMark& mark, bool loud) const
{
    const QRectF disc = QRectF(box.center() - QPointF(11, 11), QSizeF(22, 22));
    painter.setRenderHint(QPainter::Antialiasing);
    QColor fill = mark.color;
    fill.setAlpha(loud ? 255 : 200);
    painter.setPen(Qt::NoPen);
    if (loud) {
        painter.setBrush(QColor(0, 0, 0, 60));
        painter.drawEllipse(disc.translated(0, 1.5));
    }
    painter.setBrush(fill);
    painter.drawEllipse(disc);

    // A four-pointed star, the same sign as the Ask AI button.
    const QPointF c = disc.center();
    const qreal r = 6.5;
    const qreal w = 1.8;
    QPainterPath star;
    star.moveTo(c.x(), c.y() - r);
    star.quadTo(c.x() + w * 0.4, c.y() - w * 0.4, c.x() + r, c.y());
    star.quadTo(c.x() + w * 0.4, c.y() + w * 0.4, c.x(), c.y() + r);
    star.quadTo(c.x() - w * 0.4, c.y() + w * 0.4, c.x() - r, c.y());
    star.quadTo(c.x() - w * 0.4, c.y() - w * 0.4, c.x(), c.y() - r);
    painter.setBrush(QColor(0x1e, 0x20, 0x24, loud ? 235 : 200));
    painter.drawPath(star);

    if (mark.busy) {
        const int angle = int(QTime::currentTime().msecsSinceStartOfDay() / 3 % 360);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(mark.color.lighter(130), 2.2, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(disc.adjusted(-3.5, -3.5, 3.5, 3.5), -angle * 16, 110 * 16);
    }
}

void PageView::paintMarks(QPainter& painter, int page, const QRectF& rect)
{
    const qreal scale = pixelsPerPoint();
    for (const PageMark& mark : std::as_const(m_marks)) {
        if (mark.page != page)
            continue;
        const bool focused = mark.id == m_focusedMark;
        const bool loud = mark.mine || focused || mark.id == m_hoverMark;
        QColor color = mark.color;

        if (mark.kind == QLatin1String("highlight")) {
            for (const QPolygonF& shape : mark.shapes) {
                QPolygonF mapped;
                for (const QPointF& f : shape)
                    mapped << fromFraction(rect, f);
                if (loud) {
                    painter.save();
                    painter.setCompositionMode(QPainter::CompositionMode_Multiply);
                    color.setAlpha(focused ? 200 : 150);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color);
                    painter.drawPolygon(mapped);
                    painter.restore();
                } else {
                    const QRectF b = mapped.boundingRect();
                    color.setAlpha(190);
                    painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::FlatCap));
                    painter.drawLine(QPointF(b.left(), b.bottom() - 0.5), QPointF(b.right(), b.bottom() - 0.5));
                }
            }
        } else if (mark.kind == QLatin1String("underline")) {
            color = color.darker(115);
            color.setAlpha(loud ? 235 : 160);
            painter.setPen(QPen(color, loud ? 2.0 : 1.5, Qt::SolidLine, Qt::FlatCap));
            for (const QPolygonF& shape : mark.shapes) {
                QPolygonF mapped;
                for (const QPointF& f : shape)
                    mapped << fromFraction(rect, f);
                const QRectF b = mapped.boundingRect();
                painter.drawLine(QPointF(b.left(), b.bottom()), QPointF(b.right(), b.bottom()));
            }
        } else if (mark.kind == QLatin1String("ink")) {
            color = color.darker(125);
            color.setAlpha(loud ? 235 : 120);
            painter.setPen(QPen(color, qMax(1.5, 1.4 * scale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            for (const QPolygonF& shape : mark.shapes) {
                QPolygonF mapped;
                for (const QPointF& f : shape)
                    mapped << fromFraction(rect, f);
                painter.drawPolyline(mapped);
            }
        } else if (mark.kind == QLatin1String("note")) {
            paintBubble(painter, markBounds(mark, rect), mark, true);
        } else if (mark.kind == QLatin1String("area")) {
            painter.save();
            color.setAlpha(loud ? 230 : 150);
            painter.setPen(QPen(color.darker(115), loud ? 2.0 : 1.5));
            QColor fill = mark.color;
            fill.setAlpha(focused ? 50 : loud ? 26 : 0);
            painter.setBrush(fill);
            for (const QPolygonF& shape : mark.shapes) {
                QPolygonF mapped;
                for (const QPointF& f : shape)
                    mapped << fromFraction(rect, f);
                painter.drawRect(mapped.boundingRect());
            }
            painter.restore();
        } else if (mark.kind == QLatin1String("ai")) {
            color.setAlpha(focused ? 170 : 130);
            painter.save();
            if (loud) {
                painter.setCompositionMode(QPainter::CompositionMode_Multiply);
                color.setAlpha(focused ? 110 : 70);
                painter.setPen(Qt::NoPen);
                painter.setBrush(color);
            } else {
                painter.setPen(QPen(color, 1.5, Qt::DotLine, Qt::FlatCap));
            }
            for (const QPolygonF& shape : mark.shapes) {
                QPolygonF mapped;
                for (const QPointF& f : shape)
                    mapped << fromFraction(rect, f);
                const QRectF b = mapped.boundingRect();
                if (loud)
                    painter.drawPolygon(mapped);
                else
                    painter.drawLine(QPointF(b.left(), b.bottom() + 0.5), QPointF(b.right(), b.bottom() + 0.5));
            }
            painter.restore();
        }
    }

    const QHash<QString, QRectF> markers = threadMarkers(page, rect);
    for (const PageMark& mark : std::as_const(m_marks)) {
        if (const auto it = markers.constFind(mark.id); it != markers.cend())
            paintBubble(painter, *it, mark, mark.mine || mark.id == m_focusedMark || mark.id == m_hoverMark);
    }
}

QString PageView::markAt(QPoint pos) const
{
    for (int i = int(m_marks.size()) - 1; i >= 0; --i) {
        const PageMark& mark = m_marks[i];
        const QRectF rect = pageRect(mark.page);
        if (rect.isEmpty())
            continue;
        if (mark.hasThread && threadMarkers(mark.page, rect).value(mark.id).adjusted(-3, -3, 3, 3).contains(pos))
            return mark.id;
        if (mark.kind == QLatin1String("note")) {
            if (markBounds(mark, rect).adjusted(-3, -3, 3, 3).contains(pos))
                return mark.id;
            continue;
        }
        for (const QPolygonF& shape : mark.shapes) {
            QPolygonF mapped;
            for (const QPointF& f : shape)
                mapped << fromFraction(rect, f);
            if (mapped.boundingRect().adjusted(-3, -3, 3, 3).contains(pos))
                return mark.id;
        }
    }
    return {};
}

void PageView::eraseAt(QPoint pos)
{
    for (int i = int(m_marks.size()) - 1; i >= 0; --i) {
        const PageMark& mark = m_marks[i];
        if (!mark.mine || mark.hasThread || mark.kind == QLatin1String("note"))
            continue;
        const QRectF rect = pageRect(mark.page);
        if (rect.isEmpty())
            continue;
        bool hit = false;
        for (const QPolygonF& shape : mark.shapes) {
            QPolygonF mapped;
            for (const QPointF& f : shape)
                mapped << fromFraction(rect, f);
            if (mark.kind == QLatin1String("ink")) {
                const qreal reach = qMax(6.0, 1.4 * pixelsPerPoint());
                for (int j = 1; j < mapped.size() && !hit; ++j)
                    hit = distanceToSegment(pos, mapped[j - 1], mapped[j]) <= reach;
            } else {
                hit = mapped.boundingRect().adjusted(-2, -2, 2, 2).contains(pos);
            }
            if (hit)
                break;
        }
        if (hit) {
            const QString id = mark.id;
            m_marks.removeAt(i);
            viewport()->update();
            emit markErased(id);
        }
    }
}

QPdfLink PageView::linkAt(QPoint pos) const
{
    const int page = pageAt(pos);
    if (page < 0)
        return {};
    if (m_links->page() != page)
        m_links->setPage(page);
    return m_links->linkAt(toPoints(page, pos));
}

void PageView::resizeEvent(QResizeEvent* event)
{
    QAbstractScrollArea::resizeEvent(event);
    zoomAround(m_zoom, QPoint(viewport()->width() / 2, 0));
}

void PageView::scrollContentsBy(int, int)
{
    viewport()->update();
    updateCurrentPage();
}

void PageView::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            m_fitWidth = false;
            zoomAround(m_zoom * std::pow(1.0015, delta), event->position().toPoint());
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

bool PageView::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::Leave && !m_hoverMark.isEmpty()) {
        m_hoverMark.clear();
        viewport()->update();
    } else if (event->type() == QEvent::NativeGesture) {
        auto* gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            m_fitWidth = false;
            zoomAround(m_zoom * (1 + gesture->value()), gesture->position().toPoint());
            return true;
        }
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void PageView::mousePressEvent(QMouseEvent* event)
{
    const QPoint pos = event->position().toPoint();
    if (event->button() == Qt::RightButton) {
        const QString mark = markAt(pos);
        if (!mark.isEmpty()) {
            setFocusedMark(mark);
            emit markMenuRequested(mark, event->globalPosition().toPoint());
            return;
        }
    }
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    m_pressed = true;
    m_dragged = false;
    m_pressPos = pos;
    m_pressPage = pageAt(pos);
    if (m_tool == Tool::Eraser) {
        eraseAt(pos);
    } else if (m_tool == Tool::Pen) {
        m_ink.clear();
        if (m_pressPage >= 0)
            m_ink << toFraction(m_pressPage, pos);
    } else if (m_pressPage >= 0) {
        m_selectionStart = toPoints(m_pressPage, pos);
    }
}

void PageView::mouseMoveEvent(QMouseEvent* event)
{
    const QPoint pos = event->position().toPoint();
    emit pointerMoved();

    if (!m_pressed) {
        const QString hover = markAt(pos);
        if (hover != m_hoverMark) {
            m_hoverMark = hover;
            viewport()->update();
        }
        if (m_tool == Tool::Eraser)
            viewport()->setCursor(pageAt(pos) >= 0 ? eraserCursor() : QCursor(Qt::ArrowCursor));
        else if (m_tool == Tool::Pen || m_tool == Tool::Note || m_tool == Tool::Area)
            viewport()->setCursor(pageAt(pos) >= 0 ? Qt::CrossCursor : Qt::ArrowCursor);
        else if (!hover.isEmpty() || linkAt(pos).isValid())
            viewport()->setCursor(Qt::PointingHandCursor);
        else
            viewport()->setCursor(pageAt(pos) >= 0 ? Qt::IBeamCursor : Qt::ArrowCursor);
        return;
    }

    if (m_tool == Tool::Eraser) {
        eraseAt(pos);
        return;
    }
    if (!m_dragged && (pos - m_pressPos).manhattanLength() < QApplication::startDragDistance())
        return;
    m_dragged = true;
    if (m_pressPage < 0 || !m_doc)
        return;

    if (m_tool == Tool::Pen) {
        m_ink << toFraction(m_pressPage, pos);
        viewport()->update();
        return;
    }
    if (m_tool == Tool::Note)
        return;
    if (m_tool == Tool::Area) {
        const QSizeF size = m_doc->pagePointSize(m_pressPage);
        QPointF end = toPoints(m_pressPage, pos);
        end = QPointF(qBound(0.0, end.x(), size.width()), qBound(0.0, end.y(), size.height()));
        m_selectionPage = m_pressPage;
        m_selectionArea = true;
        m_selectionText.clear();
        m_selectionBounds = {QPolygonF(QRectF(m_selectionStart, end).normalized())};
        viewport()->update();
        return;
    }

    // shortcut: a selection stays on the page it started on; cross-page selection needs stitching two QPdfSelections.
    const QPdfSelection selection = m_doc->getSelection(m_pressPage, m_selectionStart, toPoints(m_pressPage, pos));
    m_selectionPage = m_pressPage;
    m_selectionText = selection.text();
    m_selectionBounds = selection.bounds();
    viewport()->update();
}

void PageView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !m_pressed) {
        QAbstractScrollArea::mouseReleaseEvent(event);
        return;
    }
    m_pressed = false;
    const QPoint pos = event->position().toPoint();
    if (m_tool == Tool::Eraser)
        return;

    if (!m_dragged) {
        if (m_tool == Tool::Note && m_pressPage >= 0) {
            emit notePlaced(m_pressPage, toFraction(m_pressPage, pos));
            return;
        }
        if (m_tool == Tool::Pen) {
            m_ink.clear();
            return;
        }
        const QString mark = markAt(pos);
        if (!mark.isEmpty()) {
            clearSelection();
            emit markActivated(mark);
            return;
        }
        const QPdfLink link = linkAt(pos);
        if (link.isValid()) {
            if (link.url().isValid())
                QDesktopServices::openUrl(link.url());
            else
                goToPage(link.page(), link.location());
        }
        clearSelection();
        return;
    }

    if (m_tool == Tool::Pen) {
        if (m_ink.size() > 1 && m_pressPage >= 0)
            emit markRequested(Tool::Pen, m_pressPage, {m_ink}, {});
        m_ink.clear();
        viewport()->update();
        return;
    }

    if (m_tool == Tool::Area) {
        const QRectF box = m_selectionBounds.isEmpty() ? QRectF() : m_selectionBounds.first().boundingRect();
        if (box.width() < 6 || box.height() < 6) {
            clearSelection();
            return;
        }
        // The words inside, for search, for Copy, and for Gemini when it cannot see the picture.
        // getSelection needs both ends on a character, so each line of text is cut to the box.
        QStringList lines;
        for (const QPolygonF& run : m_doc->getAllText(m_selectionPage).bounds()) {
            const QRectF line = run.boundingRect();
            const qreal y = line.center().y();
            if (y < box.top() || y > box.bottom() || line.right() < box.left() || line.left() > box.right())
                continue;
            const QString part = m_doc->getSelection(m_selectionPage, QPointF(qMax(line.left(), box.left()) + 0.5, y),
                                                     QPointF(qMin(line.right(), box.right()) - 0.5, y))
                                     .text()
                                     .trimmed();
            if (!part.isEmpty())
                lines << part;
        }
        m_selectionText = lines.join(QLatin1Char('\n'));
        emit selectionFinished();
        return;
    }
    if (m_selectionText.trimmed().isEmpty()) {
        clearSelection();
        return;
    }
    if (m_tool == Tool::Select) {
        emit selectionFinished();
    } else if (m_tool == Tool::Highlight || m_tool == Tool::Underline) {
        emit markRequested(m_tool, m_selectionPage, selectionShapes(), m_selectionText);
        clearSelection();
    }
}

void PageView::keyPressEvent(QKeyEvent* event)
{
    switch (event->key()) {
    case Qt::Key_Space:
        verticalScrollBar()->triggerAction(event->modifiers() & Qt::ShiftModifier
                                               ? QAbstractSlider::SliderPageStepSub
                                               : QAbstractSlider::SliderPageStepAdd);
        return;
    case Qt::Key_Home:
        verticalScrollBar()->setValue(0);
        return;
    case Qt::Key_End:
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        return;
    default:
        break;
    }
    if (event->matches(QKeySequence::Copy) && !m_selectionText.isEmpty()) {
        QApplication::clipboard()->setText(m_selectionText);
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}
