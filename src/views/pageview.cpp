#include "pageview.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QKeyEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfLinkModel>
#include <QPdfPageRenderer>
#include <QPdfSearchModel>
#include <QPdfSelection>
#include <QScrollBar>
#include <QWheelEvent>
#include <cmath>

namespace {
constexpr qreal kMargin = 28;
constexpr qreal kSpacing = 14;
constexpr qreal kMinZoom = 0.25;
constexpr qreal kMaxZoom = 6.0;
const QColor kSelection(77, 142, 255, 80);
const QColor kSearchHit(77, 142, 255, 46);
const QColor kSearchCurrent(77, 142, 255, 130);
}

PageView::PageView(QWidget* parent)
    : QAbstractScrollArea(parent)
    , m_renderer(new QPdfPageRenderer(this))
    , m_links(new QPdfLinkModel(this))
{
    m_renderer->setRenderMode(QPdfPageRenderer::RenderMode::MultiThreaded);
    connect(m_renderer, &QPdfPageRenderer::pageRendered, this,
            [this](int page, QSize size, const QImage& image) {
                if (m_requested.value(page) != size)
                    return;
                m_cache.insert(page, image);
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

void PageView::setDocument(QPdfDocument* document)
{
    if (m_doc)
        disconnect(m_doc, nullptr, this, nullptr);
    m_doc = document;
    m_renderer->setDocument(document);
    m_links->setDocument(document);
    m_cache.clear();
    m_requested.clear();
    clearSelection();
    if (m_doc) {
        connect(m_doc, &QPdfDocument::statusChanged, this, [this](QPdfDocument::Status status) {
            if (status == QPdfDocument::Status::Ready) {
                m_cache.clear();
                m_requested.clear();
                relayout();
                viewport()->update();
            }
        });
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
    if (!m_doc || m_doc->status() != QPdfDocument::Status::Ready || m_doc->pageCount() == 0) {
        m_docSize = {};
        updateScrollRanges();
        return;
    }

    const int count = m_doc->pageCount();
    QList<QSizeF> sizes;
    sizes.reserve(count);
    for (int i = 0; i < count; ++i)
        sizes << m_doc->pagePointSize(i);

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

    m_zoom = qBound(kMinZoom, zoom, kMaxZoom);
    relayout();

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
    m_marks = marks;
    if (!m_hoverMark.isEmpty()
        && std::none_of(m_marks.cbegin(), m_marks.cend(), [this](const PageMark& m) { return m.id == m_hoverMark; }))
        m_hoverMark.clear();
    viewport()->update();
}

void PageView::setFocusedMark(const QString& id)
{
    m_focusedMark = id;
    viewport()->update();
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
    viewport()->update();
    emit selectionCleared();
}

void PageView::requestRender(int page, const QRectF& rect)
{
    const QSize want = (rect.size() * devicePixelRatioF()).toSize();
    if (m_cache.value(page).size() == want || m_requested.value(page) == want)
        return;
    m_requested.insert(page, want);
    m_renderer->requestPage(page, want);
}

void PageView::paintEvent(QPaintEvent* event)
{
    QPainter painter(viewport());
    painter.fillRect(event->rect(), m_ground);
    if (m_pages.isEmpty())
        return;

    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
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
        painter.fillRect(r, Qt::white);

        const QImage image = m_cache.value(i);
        if (!image.isNull())
            painter.drawImage(r, image);
        requestRender(i, r);

        paintSearchHits(painter, i, r);
        paintMarks(painter, i, r);

        if (i == m_selectionPage) {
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

    for (auto it = m_cache.begin(); it != m_cache.end();) {
        if (it.key() < first - 3 || it.key() > last + 3) {
            m_requested.remove(it.key());
            it = m_cache.erase(it);
        } else {
            ++it;
        }
    }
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
        bounds = QRectF(bounds.topLeft() - QPointF(8, 8), QSizeF(16, 16));
    return bounds;
}

QPointF PageView::threadPip(const PageMark& mark, const QRectF& rect) const
{
    return QPointF(rect.right() + 12, markBounds(mark, rect).top() + 6);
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
            const QRectF box = markBounds(mark, rect).adjusted(1, 2, -1, -2);
            QColor fill = color;
            fill.setAlpha(loud ? 255 : 70);
            painter.setBrush(fill);
            painter.setPen(QPen(color.darker(loud ? 150 : 110), 1.2));
            painter.drawRoundedRect(box, 2.5, 2.5);
            QPolygonF tail;
            tail << QPointF(box.left() + 3, box.bottom()) << QPointF(box.left() + 3, box.bottom() + 3.5)
                 << QPointF(box.left() + 7, box.bottom());
            painter.drawPolyline(tail);
        }

        if (mark.hasThread && mark.kind != QLatin1String("note")) {
            QColor pip = mark.color;
            pip.setAlpha(loud ? 255 : 170);
            painter.setPen(Qt::NoPen);
            painter.setBrush(pip);
            painter.drawEllipse(threadPip(mark, rect), loud ? 4.5 : 3.5, loud ? 4.5 : 3.5);
        }
    }
}

QString PageView::markAt(QPoint pos) const
{
    for (int i = int(m_marks.size()) - 1; i >= 0; --i) {
        const PageMark& mark = m_marks[i];
        const QRectF rect = pageRect(mark.page);
        if (rect.isEmpty())
            continue;
        if (mark.hasThread && QLineF(threadPip(mark, rect), pos).length() <= 8)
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
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    const QPoint pos = event->position().toPoint();
    m_pressed = true;
    m_dragged = false;
    m_pressPos = pos;
    m_pressPage = pageAt(pos);
    if (m_tool == Tool::Pen) {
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
        if (m_tool == Tool::Pen || m_tool == Tool::Note)
            viewport()->setCursor(pageAt(pos) >= 0 ? Qt::CrossCursor : Qt::ArrowCursor);
        else if (!hover.isEmpty() || linkAt(pos).isValid())
            viewport()->setCursor(Qt::PointingHandCursor);
        else
            viewport()->setCursor(pageAt(pos) >= 0 ? Qt::IBeamCursor : Qt::ArrowCursor);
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
