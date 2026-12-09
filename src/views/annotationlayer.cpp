#include "annotationlayer.h"

#include "api/apiclient.h"
#include "controllers/annotationstore.h"
#include "views/readerpane.h"
#include "views/readerstyle.h"
#include "utils/shortcuts.h"
#include "views/threadpanel.h"

#include <QApplication>
#include <QClipboard>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

AnnotationLayer::AnnotationLayer(ReaderPane* pane, AnnotationStore* store, ApiClient* api, const QString& fileUuid)
    : QObject(pane)
    , m_pane(pane)
    , m_store(store)
    , m_api(api)
    , m_uuid(fileUuid)
    , m_panel(new ThreadPanel(store))
    , m_avatars(new QWidget)
{
    PageView* view = pane->view();
    pane->addSurface(m_panel, ReaderPane::SurfaceKind::Side, ReaderStyle::Icon::Comments, tr("Comments"),
                    QStringLiteral("reader.comments"));

    auto* avatarLayout = new QHBoxLayout(m_avatars);
    avatarLayout->setContentsMargins(0, 0, 6, 0);
    avatarLayout->setSpacing(3);
    m_avatars->hide();
    pane->stripExtras()->addWidget(m_avatars);

    auto* swatches = new QWidget;
    auto* swatchLayout = new QHBoxLayout(swatches);
    swatchLayout->setContentsMargins(2, 0, 4, 0);
    swatchLayout->setSpacing(0);
    for (int i = 0; i < ReaderStyle::markColors().size(); ++i) {
        const ReaderStyle::Swatch swatch = ReaderStyle::markColors()[i];
        auto* button = new QToolButton(swatches);
        button->setObjectName(QStringLiteral("readerSwatch"));
        button->setIcon(ReaderStyle::swatchIcon(swatch.color));
        button->setIconSize(QSize(18, 18));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        Shortcuts::tip(button, tr("Highlight in %1").arg(swatch.name.toLower()), QStringLiteral("color.%1").arg(i + 1));
        connect(button, &QToolButton::clicked, this, [this, view, color = swatch.color] {
            m_pane->setMarkColor(color);
            Annotation mark;
            mark.kind = view->selectionIsArea() ? QStringLiteral("area") : QStringLiteral("highlight");
            mark.page = view->selectionPage();
            mark.geometry = view->selectionShapes();
            mark.quote = view->selectedText();
            view->clearSelection();
            add(mark);
        });
        swatchLayout->addWidget(button);
    }
    auto* divider = new QFrame(swatches);
    divider->setObjectName(QStringLiteral("readerPopoverDivider"));
    divider->setFixedSize(1, 18);
    swatchLayout->addSpacing(4);
    swatchLayout->addWidget(divider);
    pane->addPopoverWidget(ReaderPane::HighlightSlot, swatches);
    pane->addPopoverAction(ReaderPane::CommentSlot, tr("Comment"), [this] { commentOnSelection(); });
    buildCard();

    connect(view, &PageView::markRequested, this,
            [this](PageView::Tool tool, int page, const QList<QPolygonF>& shapes, const QString& quote) {
                Annotation mark;
                mark.kind = tool == PageView::Tool::Underline ? QStringLiteral("underline")
                            : tool == PageView::Tool::Pen     ? QStringLiteral("ink")
                                                              : QStringLiteral("highlight");
                mark.page = page;
                mark.geometry = shapes;
                mark.quote = quote;
                add(mark);
            });
    connect(view, &PageView::notePlaced, this, [this](int page, QPointF position) {
        const ThreadPanel::Anchor anchor{page, QStringLiteral("note"), {QPolygonF{position}}, {}};
        if (m_pane->surfaceVisible(m_panel))
            m_panel->openComposer(anchor);
        else
            openCard({}, anchor);
    });
    connect(view, &PageView::markActivated, this, [this](const QString& id) { activate(id, false, false); });
    connect(view, &PageView::markErased, this, [this](const QString& id) {
        m_touched = true;
        m_store->remove(id);
    });
    connect(view, &PageView::markMenuRequested, this, &AnnotationLayer::showMarkMenu);
    connect(m_panel, &ThreadPanel::threadActivated, this, [view](const QString& id) {
        view->setFocusedMark(id);
        view->revealMark(id);
    });
    for (ThreadPanel* panel : {m_panel, m_cardPanel}) {
        connect(panel, &ThreadPanel::composed, this, [this](const ThreadPanel::Anchor& anchor, const QString& body) {
            Annotation note;
            note.kind = anchor.kind;
            note.page = anchor.page;
            note.geometry = anchor.shapes;
            note.quote = anchor.quote;
            note.body = body;
            m_pane->view()->clearSelection();
            add(note);
        });
        connect(panel, &ThreadPanel::replied, this, [this](const QString& rootId, const QString& body) {
            Annotation reply;
            reply.parentClientId = rootId;
            reply.parentServerId = m_store->get(rootId).serverId;
            reply.body = body;
            add(reply);
        });
        connect(panel, &ThreadPanel::paperRequested, m_pane, &ReaderPane::paperRequested);
    }
    connect(m_panel, &ThreadPanel::filtersChanged, this, &AnnotationLayer::refresh);
    for (ThreadPanel* panel : {m_panel, m_cardPanel})
        panel->setAreaRenderer([view](int page, const QRectF& box, int width) { return view->renderArea(page, box, width); });
    connect(store, &AnnotationStore::changed, this, [this](const QString& uuid) {
        if (uuid == m_uuid)
            refresh();
    });
    connect(api, &ApiClient::presenceChanged, this, &AnnotationLayer::showViewers);
    connect(api, &ApiClient::authenticatedChanged, this, &AnnotationLayer::refresh);

    const auto fixed = [this](const QKeySequence& keys, auto&& fn) {
        auto* shortcut = new QShortcut(keys, m_pane);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, fn);
    };
    const auto bind = [this](const QString& id, std::function<void()> fn) { Shortcuts::bind(m_pane, id, std::move(fn)); };
    bind(QStringLiteral("mark.next"), [this] { step(1); });
    bind(QStringLiteral("mark.previous"), [this] { step(-1); });
    bind(QStringLiteral("mark.comment"), [this] { commentOnSelection(); });
    bind(QStringLiteral("edit.undo"), [this] { undo(false); });
    bind(QStringLiteral("edit.redo"), [this] { undo(true); });
    fixed(QKeySequence(Qt::CTRL | Qt::Key_Y), [this] { undo(true); });
    bind(QStringLiteral("mark.delete"), [this] { removeMark(m_pane->view()->focusedMark()); });
    fixed(QKeySequence(Qt::Key_Backspace), [this] { removeMark(m_pane->view()->focusedMark()); });

    refresh();
    m_store->sync(m_uuid);
}

void AnnotationLayer::undo(bool redo)
{
    const QString done = redo ? m_store->redo(m_uuid) : m_store->undo(m_uuid);
    if (done.isEmpty()) {
        m_pane->showToast(redo ? tr("Nothing to redo") : tr("Nothing to undo"));
        return;
    }
    m_touched = true;
    m_pane->showToast(redo ? tr("Redone: %1").arg(done) : tr("Undone: %1").arg(done));
}

void AnnotationLayer::removeMark(const QString& id)
{
    const Annotation root = m_store->get(id);
    if (!root.isValid() || !m_store->canEdit(root))
        return;
    int othersReplies = 0;
    for (const Annotation& a : m_store->forFile(m_uuid)) {
        if (a.parentClientId == id && !m_store->canEdit(a))
            ++othersReplies;
    }
    if (othersReplies > 0
        && QMessageBox::question(m_pane, tr("Delete Thread"),
                                 tr("Delete this thread and its replies for everyone in the group?"),
                                 QMessageBox::Yes | QMessageBox::Cancel)
            != QMessageBox::Yes)
        return;
    m_touched = true;
    m_store->remove(id);
    m_pane->view()->setFocusedMark({});
    m_pane->showToast(tr("Deleted. %1 brings it back.")
                          .arg(QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText)));
}

void AnnotationLayer::showMarkMenu(const QString& id, QPoint globalPos)
{
    const Annotation mark = m_store->get(id);
    if (!mark.isValid())
        return;
    QMenu menu(m_pane);
    menu.addAction(hasThread(id) ? tr("Open thread") : tr("Comment"), this, [this, id] { activate(id, false, true); });
    if (!mark.quote.isEmpty())
        menu.addAction(tr("Copy text"), this, [quote = mark.quote] { QApplication::clipboard()->setText(quote); });
    if (m_store->canEdit(mark) && mark.isAnchored()) {
        QMenu* colors = menu.addMenu(tr("Color"));
        const QColor current = mark.color.isEmpty() ? QColor() : QColor(mark.color);
        for (const ReaderStyle::Swatch& swatch : ReaderStyle::markColors()) {
            colors->addAction(ReaderStyle::swatchIcon(swatch.color, swatch.color == current), swatch.name, this,
                              [this, id, color = swatch.color] { m_store->setColor(id, color.name()); });
        }
    }
    if (m_store->canEdit(mark)) {
        menu.addSeparator();
        QAction* remove = menu.addAction(tr("Delete"), this, [this, id] { removeMark(id); });
        remove->setShortcut(Shortcuts::key(QStringLiteral("mark.delete")));
        remove->setShortcutContext(Qt::WidgetShortcut);
    }
    menu.exec(globalPos);
}

void AnnotationLayer::updateStatus()
{
    if (!m_touched)
        return;
    int pending = 0;
    for (const Annotation& a : m_store->forFile(m_uuid))
        pending += a.isPending() ? 1 : 0;
    const bool shared = m_store->targetFor(m_uuid).isValid();
    if (pending == 0)
        m_pane->setStatus(tr("Saved"), shared ? tr("Your marks are saved and shared with the group.")
                                              : tr("Your marks are saved on this computer."));
    else if (shared && m_api->isAuthenticated())
        m_pane->setStatus(tr("Syncing…"), tr("Saved on this computer and being sent to the group."));
    else
        m_pane->setStatus(tr("Saved on this computer"),
                          shared ? tr("Your marks will reach the group when you are back online.")
                                 : tr("Your marks reach a group once this file is shared with one."));
}

void AnnotationLayer::add(Annotation annotation)
{
    m_touched = true;
    annotation.fileUuid = m_uuid;
    if (!annotation.isReply() && annotation.color.isEmpty())
        annotation.color = m_pane->markColor().name();
    const QString id = m_store->create(annotation);
    if (!id.isEmpty() && !annotation.isReply() && !annotation.body.isEmpty())
        activate(id, false, true);
}

void AnnotationLayer::setPapers(std::function<QList<PaperRef>()> papers)
{
    m_panel->setPapers(papers);
    m_cardPanel->setPapers(std::move(papers));
}

bool AnnotationLayer::hasThread(const QString& id) const
{
    const QList<Annotation> rows = m_store->forFile(m_uuid);
    return std::any_of(rows.cbegin(), rows.cend(), [&id](const Annotation& a) {
        return (a.clientId == id && !a.body.isEmpty()) || a.parentClientId == id;
    });
}

void AnnotationLayer::refresh()
{
    const QList<Annotation> rows = m_store->forFile(m_uuid);
    m_panel->setRows(rows);
    m_cardPanel->setRows(rows);

    QHash<QString, int> replies;
    for (const Annotation& a : rows) {
        if (a.isReply())
            ++replies[a.parentClientId];
    }
    QList<PageMark> marks;
    for (const Annotation& a : rows) {
        if (a.isReply() || !a.isAnchored() || !m_panel->passes(a))
            continue;
        PageMark mark;
        mark.id = a.clientId;
        mark.page = a.page;
        mark.kind = a.kind;
        mark.shapes = a.geometry;
        if (!a.anchorCurrent) {
            const Placement moved = relocate(a);
            if (!moved)
                continue;
            mark.page = moved->first;
            mark.shapes = moved->second;
        }
        mark.color = a.color.isEmpty() ? ReaderStyle::authorColor(a.authorId) : QColor(a.color);
        mark.mine = m_store->canEdit(a);
        mark.comments = (a.body.isEmpty() ? 0 : 1) + replies.value(a.clientId);
        mark.hasThread = mark.comments > 0;
        marks << mark;
    }
    m_pane->view()->setMarks(marks);
    updateStatus();
}

void AnnotationLayer::activate(const QString& id, bool reveal, bool open)
{
    m_pane->view()->setFocusedMark(id);
    if (reveal)
        m_pane->view()->revealMark(id);
    m_panel->focusThread(id);
    const Annotation mark = m_store->get(id);
    if (m_pane->surfaceVisible(m_panel) || !mark.isValid()) {
        closeCard();
        return;
    }
    // A bare highlight only gets selected; its thread opens on asking, or once it has one.
    if (open || mark.kind == QLatin1String("note") || hasThread(id))
        openCard(id);
    else
        closeCard();
}

void AnnotationLayer::buildCard()
{
    m_card = new QFrame(m_pane->overlayHost());
    m_card->setObjectName(QStringLiteral("threadPopup"));
    m_card->hide();
    auto* layout = new QVBoxLayout(m_card);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    m_cardHeader = new QWidget(m_card);
    m_cardHeader->setObjectName(QStringLiteral("threadPopupHeader"));
    auto* head = new QHBoxLayout(m_cardHeader);
    head->setContentsMargins(14, 8, 6, 6);
    head->setSpacing(2);
    m_cardTitle = new QLabel(m_cardHeader);
    m_cardTitle->setObjectName(QStringLiteral("threadPopupTitle"));
    head->addWidget(m_cardTitle, 1);
    const auto headButton = [this](ReaderStyle::Icon icon) {
        auto* button = new QToolButton(m_cardHeader);
        button->setObjectName(QStringLiteral("readerStripButton"));
        button->setIcon(ReaderStyle::icon(icon));
        button->setIconSize(QSize(15, 15));
        button->setAutoRaise(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };
    auto* sidebar = headButton(ReaderStyle::Icon::PanelRight);
    Shortcuts::tip(sidebar, tr("Show in the Comments sidebar"), QStringLiteral("reader.comments"));
    auto* close = headButton(ReaderStyle::Icon::Close);
    close->setToolTip(Shortcuts::tipText(tr("Close"), QKeySequence(Qt::Key_Escape)));
    head->addWidget(sidebar);
    head->addWidget(close);
    layout->addWidget(m_cardHeader);
    m_cardHeader->setCursor(Qt::OpenHandCursor);
    m_cardHeader->setToolTip(tr("Drag to move"));
    m_cardHeader->installEventFilter(this);

    m_cardPanel = new ThreadPanel(m_store, ThreadPanel::Mode::Single, m_card);
    layout->addWidget(m_cardPanel, 1);

    connect(close, &QToolButton::clicked, this, &AnnotationLayer::closeCard);
    connect(sidebar, &QToolButton::clicked, this, [this] {
        const QString id = m_cardMark;
        const ThreadPanel::Anchor anchor = m_cardAnchor;
        const bool composing = id.isEmpty();
        closeCard();
        m_pane->showSurface(m_panel);
        if (composing)
            m_panel->openComposer(anchor);
        else
            m_panel->focusThread(id);
    });
    connect(m_cardPanel, &ThreadPanel::closeRequested, this, &AnnotationLayer::closeCard);
    m_pane->addEscapeHandler([this] {
        if (!m_cardOpen)
            return false;
        closeCard();
        return true;
    });
    connect(m_cardPanel, &ThreadPanel::contentChanged, this, &AnnotationLayer::placeCard);

    PageView* view = m_pane->view();
    m_viewport = view->viewport();
    m_host = m_pane->overlayHost();
    m_viewport->installEventFilter(this);
    m_host->installEventFilter(this);
    for (QScrollBar* bar : {view->verticalScrollBar(), view->horizontalScrollBar()}) {
        connect(bar, &QScrollBar::valueChanged, this, &AnnotationLayer::placeCard);
        connect(bar, &QScrollBar::rangeChanged, this, &AnnotationLayer::placeCard);
    }
}

void AnnotationLayer::openCard(const QString& id, const ThreadPanel::Anchor& anchor)
{
    m_cardMark = id;
    m_cardAnchor = anchor;
    m_cardMoved = false;
    m_card->show();
    m_card->raise();
    if (id.isEmpty()) {
        m_cardPanel->openComposer(anchor);
        m_cardTitle->setText(anchor.kind == QLatin1String("note") ? tr("New note") : tr("New comment"));
    } else {
        const Annotation mark = m_store->get(id);
        m_cardPanel->focusThread(id, !hasThread(id));
        m_cardTitle->setText(mark.page >= 0 ? tr("Page %1").arg(mark.page + 1) : tr("Whole paper"));
    }
    m_cardOpen = true;
    placeCard();
}

void AnnotationLayer::closeCard()
{
    if (!m_cardOpen)
        return;
    m_cardOpen = false;
    m_cardMoved = false;
    const bool composing = m_cardMark.isEmpty();
    m_cardMark.clear();
    m_cardAnchor = {};
    m_card->hide();
    m_cardPanel->focusThread({});
    if (composing)
        m_pane->view()->clearSelection();
    m_pane->view()->setFocus();
}

void AnnotationLayer::placeCard()
{
    if (!m_cardOpen)
        return;
    PageView* view = m_pane->view();
    if (m_cardMoved) {
        QWidget* host = m_pane->overlayHost();
        const int content = m_cardPanel->contentHeight(m_card->width() - 2) + m_cardHeader->sizeHint().height() + 10;
        const int height = qMin(content, int(host->height() * 0.7));
        const QPoint pos(qBound(0, m_card->x(), qMax(0, host->width() - m_card->width())),
                         qBound(0, m_card->y(), qMax(0, host->height() - height)));
        m_card->setGeometry(QRect(pos, QSize(m_card->width(), height)));
        return;
    }
    const QRect anchor = m_cardMark.isEmpty() ? view->shapesRect(m_cardAnchor.page, m_cardAnchor.shapes)
                                              : view->markRect(m_cardMark);
    if (anchor.isEmpty() || !anchor.intersects(view->viewport()->rect())) {
        m_card->hide();
        return;
    }
    QWidget* host = m_pane->overlayHost();
    const QRect at(view->viewport()->mapTo(host, anchor.topLeft()), anchor.size());
    constexpr int gap = 10;
    constexpr int edge = 12;
    const int width = qMin(380, host->width() - 2 * edge);
    // A few spare pixels so a scroll bar never narrows the text and makes itself needed.
    const int content = m_cardPanel->contentHeight(width - 2) + m_cardHeader->sizeHint().height() + 10;
    const int height = qMin(content, int(host->height() * 0.7));

    QPoint pos;
    if (host->width() - at.right() - gap - edge >= width) {
        pos = {at.right() + gap, at.top() - 6};
    } else if (at.left() - gap - edge >= width) {
        pos = {at.left() - gap - width, at.top() - 6};
    } else {
        // No room beside it: under the passage, or above when it is low on the screen.
        pos.setX(at.right() - width);
        pos.setY(at.bottom() + gap + height <= host->height() - edge ? at.bottom() + gap : at.top() - gap - height);
    }
    pos.setX(qBound(edge, pos.x(), host->width() - width - edge));
    pos.setY(qBound(edge, pos.y(), qMax(edge, host->height() - height - edge)));
    m_card->setGeometry(QRect(pos, QSize(width, height)));
    m_card->show();
    m_card->raise();
}

bool AnnotationLayer::eventFilter(QObject* watched, QEvent* event)
{
    // Events also arrive while the pane is being torn down, so nothing here reaches through it.
    if (event->type() == QEvent::Resize && watched == m_host)
        QTimer::singleShot(0, this, &AnnotationLayer::placeCard);
    if (watched == m_cardHeader && m_host) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        switch (event->type()) {
        case QEvent::MouseButtonPress:
            if (mouse->button() == Qt::LeftButton) {
                m_cardGrab = mouse->globalPosition().toPoint() - m_card->pos();
                m_cardHeader->setCursor(Qt::ClosedHandCursor);
                return true;
            }
            break;
        case QEvent::MouseMove:
            if (mouse->buttons() & Qt::LeftButton) {
                const QPoint to = mouse->globalPosition().toPoint() - m_cardGrab;
                m_card->move(qBound(0, to.x(), qMax(0, m_host->width() - m_card->width())),
                             qBound(0, to.y(), qMax(0, m_host->height() - m_card->height())));
                m_cardMoved = true;
                return true;
            }
            break;
        case QEvent::MouseButtonRelease:
            m_cardHeader->setCursor(Qt::OpenHandCursor);
            break;
        default:
            break;
        }
    }
    // A click elsewhere on the page puts the card away, unless a new comment is being written in it.
    if (event->type() == QEvent::MouseButtonPress && watched == m_viewport && m_cardOpen && !m_cardPanel->composing())
        closeCard();
    return QObject::eventFilter(watched, event);
}

void AnnotationLayer::step(int delta)
{
    const QStringList order = m_panel->threadOrder();
    if (order.isEmpty())
        return;
    int index = order.indexOf(m_panel->focusedThread());
    if (index < 0)
        index = delta > 0 ? 0 : int(order.size()) - 1;
    else
        index = (index + delta + int(order.size())) % int(order.size());
    activate(order[index], true, true);
}

void AnnotationLayer::commentOnSelection()
{
    PageView* view = m_pane->view();
    if (view->selectedText().trimmed().isEmpty() && !view->selectionIsArea()) {
        if (!view->focusedMark().isEmpty())
            activate(view->focusedMark(), false, true);
        return;
    }
    const ThreadPanel::Anchor anchor{view->selectionPage(),
                                     view->selectionIsArea() ? QStringLiteral("area") : QStringLiteral("highlight"),
                                     view->selectionShapes(), view->selectedText()};
    if (m_pane->surfaceVisible(m_panel)) {
        m_panel->openComposer(anchor);
        view->clearSelection();
        return;
    }
    // The selection stays lit while the comment is written beside it.
    m_pane->hidePopover();
    openCard({}, anchor);
}

void AnnotationLayer::showViewers(int groupId, int fileId, const QList<ApiViewer>& viewers)
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    if (!target.isValid() || groupId != target.groupId || fileId != target.remoteFileId)
        return;

    qDeleteAll(m_avatars->findChildren<QLabel*>(Qt::FindDirectChildrenOnly));
    const int me = m_store->currentUserId();
    QStringList names;
    for (const ApiViewer& viewer : viewers) {
        if (viewer.userId == me || viewer.userId < 0)
            continue;
        names << viewer.name;
        if (names.size() > 4)
            continue;
        auto* avatar = new QLabel(viewer.name.left(1).toUpper(), m_avatars);
        avatar->setObjectName(QStringLiteral("readerAvatar"));
        avatar->setFixedSize(20, 20);
        avatar->setAlignment(Qt::AlignCenter);
        avatar->setStyleSheet(
            QStringLiteral("background: %1;").arg(ReaderStyle::authorColor(viewer.userId).name()));
        avatar->setToolTip(tr("%1 is reading this").arg(viewer.name));
        m_avatars->layout()->addWidget(avatar);
    }
    if (names.size() > 4) {
        auto* more = new QLabel(QStringLiteral("+%1").arg(names.size() - 4), m_avatars);
        more->setObjectName(QStringLiteral("readerPageLabel"));
        more->setToolTip(names.mid(4).join(QStringLiteral(", ")));
        m_avatars->layout()->addWidget(more);
    }
    m_avatars->setVisible(!names.isEmpty());
}

AnnotationLayer::Placement AnnotationLayer::relocate(const Annotation& stale)
{
    if (const auto it = m_relocated.constFind(stale.clientId); it != m_relocated.cend())
        return *it;

    QPdfDocument* doc = m_pane->document();
    const QStringList words = stale.quote.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts).mid(0, 60);
    if (!doc || doc->status() != QPdfDocument::Status::Ready)
        return {};

    Placement found;
    if (!words.isEmpty()) {
        QStringList escaped;
        for (const QString& word : words)
            escaped << QRegularExpression::escape(word);
        const QRegularExpression pattern(escaped.join(QStringLiteral("\\s*")));
        QList<int> pages{stale.page};
        for (int d = 1; d <= 2; ++d)
            pages << stale.page - d << stale.page + d;
        for (const int page : std::as_const(pages)) {
            if (page < 0 || page >= doc->pageCount())
                continue;
            const QRegularExpressionMatch match = pattern.match(doc->getAllText(page).text());
            if (!match.hasMatch())
                continue;
            const QSizeF size = doc->pagePointSize(page);
            QList<QPolygonF> shapes;
            for (const QPolygonF& polygon :
                 doc->getSelectionAtIndex(page, int(match.capturedStart()), int(match.capturedLength())).bounds()) {
                QPolygonF fraction;
                for (const QPointF& point : polygon)
                    fraction << QPointF(point.x() / size.width(), point.y() / size.height());
                shapes << fraction;
            }
            if (!shapes.isEmpty()) {
                found = qMakePair(page, shapes);
                break;
            }
        }
    }
    m_relocated.insert(stale.clientId, found);
    return found;
}
