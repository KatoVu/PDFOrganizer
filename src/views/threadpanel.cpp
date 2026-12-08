#include "threadpanel.h"

#include "controllers/annotationstore.h"
#include "views/readerstyle.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {

constexpr int kEveryone = -2;
constexpr int kMine = -3;

QString when(const QDateTime& time)
{
    const QDateTime local = time.toLocalTime();
    return local.date() == QDate::currentDate() ? local.toString(QStringLiteral("HH:mm"))
                                                 : local.toString(QStringLiteral("d MMM"));
}

QString clip(const QString& text, int length)
{
    const QString flat = text.simplified();
    return flat.size() > length ? flat.left(length).trimmed() + QStringLiteral("…") : flat;
}

qreal topOf(const Annotation& a)
{
    qreal top = 2;
    for (const QPolygonF& shape : a.geometry)
        top = qMin(top, shape.boundingRect().top());
    return top;
}

QColor colorOf(const Annotation& a)
{
    return a.color.isEmpty() ? ReaderStyle::authorColor(a.authorId) : QColor(a.color);
}

QPushButton* actionButton(const QString& text, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(QStringLiteral("threadAction"));
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QPlainTextEdit* editor(const QString& draftKey, const QString& placeholder, QWidget* parent)
{
    auto* edit = new QPlainTextEdit(parent);
    edit->setObjectName(QStringLiteral("threadEditor"));
    edit->setProperty("draftKey", draftKey);
    edit->setPlaceholderText(placeholder);
    edit->setTabChangesFocus(true);
    edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    edit->setFixedHeight(64);
    return edit;
}

}

ThreadPanel::ThreadPanel(AnnotationStore* store, QWidget* parent)
    : QWidget(parent)
    , m_store(store)
{
    setObjectName(QStringLiteral("threadPanel"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("threadBar"));
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(10, 8, 10, 6);
    barLayout->setSpacing(6);
    m_filter = new QComboBox(bar);
    m_filter->setObjectName(QStringLiteral("threadFilter"));
    m_filter->addItem(tr("Everyone"), kEveryone);
    m_filter->addItem(tr("Mine"), kMine);
    m_filter->setToolTip(tr("Whose comments and marks to show"));
    m_resolvedToggle = new QToolButton(bar);
    m_resolvedToggle->setObjectName(QStringLiteral("threadToggle"));
    m_resolvedToggle->setText(tr("Resolved"));
    m_resolvedToggle->setCheckable(true);
    m_resolvedToggle->setToolTip(tr("Show resolved threads"));
    barLayout->addWidget(m_filter);
    barLayout->addStretch();
    barLayout->addWidget(m_resolvedToggle);
    root->addWidget(bar);

    m_composer = new QFrame(this);
    m_composer->setObjectName(QStringLiteral("threadComposer"));
    auto* composerLayout = new QVBoxLayout(m_composer);
    composerLayout->setContentsMargins(10, 8, 10, 10);
    composerLayout->setSpacing(8);
    m_composerQuote = new QLabel(m_composer);
    m_composerQuote->setObjectName(QStringLiteral("threadQuote"));
    m_composerQuote->setWordWrap(true);
    m_composerEdit = editor(QString(), tr("Write a comment…"), m_composer);
    m_composerEdit->setFixedHeight(84);
    m_composerEdit->installEventFilter(this);
    auto* composerButtons = new QHBoxLayout;
    auto* hint = new QLabel(tr("Ctrl+Enter to post"), m_composer);
    hint->setObjectName(QStringLiteral("threadMeta"));
    auto* cancel = actionButton(tr("Cancel"), m_composer);
    auto* post = new QPushButton(tr("Comment"), m_composer);
    post->setObjectName(QStringLiteral("threadPost"));
    post->setCursor(Qt::PointingHandCursor);
    composerButtons->addWidget(hint);
    composerButtons->addStretch();
    composerButtons->addWidget(cancel);
    composerButtons->addWidget(post);
    composerLayout->addWidget(m_composerQuote);
    composerLayout->addWidget(m_composerEdit);
    composerLayout->addLayout(composerButtons);
    m_composer->hide();
    root->addWidget(m_composer);
    connect(cancel, &QPushButton::clicked, this, &ThreadPanel::closeComposer);
    connect(post, &QPushButton::clicked, this, &ThreadPanel::postComposer);

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName(QStringLiteral("threadScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list = new QWidget;
    m_list->setObjectName(QStringLiteral("threadList"));
    m_listLayout = new QVBoxLayout(m_list);
    m_listLayout->setContentsMargins(10, 4, 10, 12);
    m_listLayout->setSpacing(8);
    m_scroll->setWidget(m_list);
    root->addWidget(m_scroll, 1);

    const auto filtersMoved = [this] {
        rebuild();
        emit filtersChanged();
    };
    connect(m_filter, &QComboBox::currentIndexChanged, this, filtersMoved);
    connect(m_resolvedToggle, &QToolButton::toggled, this, filtersMoved);
    rebuild();
}

void ThreadPanel::setRows(const QList<Annotation>& rows)
{
    m_rows = rows;
    if (!m_focused.isEmpty()
        && std::none_of(m_rows.cbegin(), m_rows.cend(), [this](const Annotation& a) { return a.clientId == m_focused; }))
        m_focused.clear();
    updateAuthorFilter();
    rebuild();
}

void ThreadPanel::updateAuthorFilter()
{
    QMap<QString, int> people;
    const int me = m_store->currentUserId();
    for (const Annotation& a : std::as_const(m_rows)) {
        if (a.authorId >= 0 && a.authorId != me)
            people.insert(a.authorName, a.authorId);
    }
    QList<int> current;
    for (int i = 2; i < m_filter->count(); ++i)
        current << m_filter->itemData(i).toInt();
    if (current == people.values())
        return;

    const int selected = m_filter->currentData().toInt();
    const QSignalBlocker block(m_filter);
    while (m_filter->count() > 2)
        m_filter->removeItem(2);
    for (auto it = people.cbegin(); it != people.cend(); ++it)
        m_filter->addItem(it.key(), it.value());
    const int index = m_filter->findData(selected);
    m_filter->setCurrentIndex(index < 0 ? 0 : index);
}

bool ThreadPanel::passes(const Annotation& root) const
{
    if (root.resolved && !m_resolvedToggle->isChecked())
        return false;
    const int who = m_filter->currentData().toInt();
    if (who == kEveryone)
        return true;
    const auto matches = [this, who](const Annotation& a) {
        return who == kMine ? m_store->canEdit(a) : a.authorId == who;
    };
    if (matches(root))
        return true;
    return std::any_of(m_rows.cbegin(), m_rows.cend(), [&](const Annotation& a) {
        return a.parentClientId == root.clientId && matches(a);
    });
}

void ThreadPanel::focusThread(const QString& id)
{
    m_focused = id;
    rebuild();
    QTimer::singleShot(0, this, [this, id] {
        if (QWidget* card = m_cards.value(id))
            m_scroll->ensureWidgetVisible(card, 0, 12);
    });
}

void ThreadPanel::openComposer(const Anchor& anchor)
{
    m_composerAnchor = anchor;
    if (!anchor.quote.trimmed().isEmpty())
        m_composerQuote->setText(QStringLiteral("“%1”").arg(clip(anchor.quote, 220)));
    else if (anchor.page >= 0)
        m_composerQuote->setText(tr("Note on page %1").arg(anchor.page + 1));
    else
        m_composerQuote->setText(tr("Note on the whole paper"));
    m_composer->show();
    m_composerEdit->setFocus();
}

void ThreadPanel::closeComposer()
{
    m_composerEdit->clear();
    m_composer->hide();
    m_composerAnchor = {};
}

void ThreadPanel::postComposer()
{
    const QString body = m_composerEdit->toPlainText().trimmed();
    if (body.isEmpty())
        return;
    const Anchor anchor = m_composerAnchor;
    closeComposer();
    emit composed(anchor, body);
}

void ThreadPanel::rebuild()
{
    QString focusKey;
    int cursor = -1;
    for (auto* edit : m_list->findChildren<QPlainTextEdit*>()) {
        if (edit->hasFocus()) {
            focusKey = edit->property("draftKey").toString();
            cursor = edit->textCursor().position();
        }
    }
    const int scroll = m_scroll->verticalScrollBar()->value();

    m_cards.clear();
    while (QLayoutItem* item = m_listLayout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    QHash<QString, QList<Annotation>> replies;
    QList<Annotation> roots;
    for (const Annotation& a : std::as_const(m_rows)) {
        if (a.isReply())
            replies[a.parentClientId].append(a);
        else
            roots.append(a);
    }
    std::stable_sort(roots.begin(), roots.end(), [](const Annotation& a, const Annotation& b) {
        return a.page != b.page ? a.page < b.page : topOf(a) < topOf(b);
    });

    m_order.clear();
    bool anyThread = false;
    for (const Annotation& root : std::as_const(roots)) {
        const QList<Annotation> thread = replies.value(root.clientId);
        const bool discussed = !root.body.isEmpty() || !thread.isEmpty();
        anyThread |= discussed;
        if (root.clientId != m_focused && (!discussed || !passes(root)))
            continue;
        m_order << root.clientId;
        QWidget* card = buildCard(root, thread);
        m_cards.insert(root.clientId, card);
        m_listLayout->addWidget(card);
    }

    if (m_order.isEmpty()) {
        auto* empty = new QLabel(anyThread ? tr("No threads match these filters.")
                                           : tr("No comments yet.\nSelect text and press C to comment, "
                                                "or pin a note anywhere with N."),
                                 m_list);
        empty->setObjectName(QStringLiteral("readerEmpty"));
        empty->setWordWrap(true);
        empty->setAlignment(Qt::AlignCenter);
        m_listLayout->addWidget(empty);
    }
    m_listLayout->addStretch();

    if (!focusKey.isEmpty()) {
        for (auto* edit : m_list->findChildren<QPlainTextEdit*>()) {
            if (edit->isVisibleTo(m_list) && edit->property("draftKey").toString() == focusKey) {
                edit->setFocus();
                QTextCursor c = edit->textCursor();
                c.setPosition(qMin(cursor, int(edit->toPlainText().size())));
                edit->setTextCursor(c);
            }
        }
    }
    QTimer::singleShot(0, this, [this, scroll] { m_scroll->verticalScrollBar()->setValue(scroll); });
}

QWidget* ThreadPanel::buildCard(const Annotation& root, const QList<Annotation>& replies)
{
    const bool focused = root.clientId == m_focused;
    auto* card = new QFrame(m_list);
    card->setObjectName(QStringLiteral("threadCard"));
    card->setProperty("threadId", root.clientId);
    card->setProperty("focused", focused);
    card->installEventFilter(this);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(6);

    layout->addWidget(buildEntry(root, true, card));
    for (const Annotation& reply : replies)
        layout->addWidget(buildEntry(reply, false, card));

    if (!focused)
        return card;

    const QString draftKey = QStringLiteral("reply:") + root.clientId;
    const bool first = root.body.isEmpty() && replies.isEmpty();
    auto* reply = editor(draftKey, first ? tr("Comment on this…") : tr("Reply…"), card);
    reply->setPlainText(m_drafts.value(draftKey));
    reply->installEventFilter(this);
    connect(reply, &QPlainTextEdit::textChanged, this,
            [this, reply, draftKey] { m_drafts[draftKey] = reply->toPlainText(); });
    layout->addWidget(reply);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    const QString id = root.clientId;
    if (root.serverId >= 0 && (!root.body.isEmpty() || !replies.isEmpty())) {
        auto* resolve = actionButton(root.resolved ? tr("Reopen") : tr("Resolve"), card);
        resolve->setToolTip(root.resolved ? tr("Show this thread again") : tr("Mark this thread as settled"));
        const bool resolved = root.resolved;
        connect(resolve, &QPushButton::clicked, this, [this, id, resolved] { m_store->setResolved(id, !resolved); });
        actions->addWidget(resolve);
    }
    if (m_store->canEdit(root)) {
        if (!root.body.isEmpty()) {
            auto* edit = actionButton(tr("Edit"), card);
            connect(edit, &QPushButton::clicked, this, [this, id] {
                m_editing = id;
                rebuild();
            });
            actions->addWidget(edit);
        }
        auto* remove = actionButton(tr("Delete"), card);
        // Undo brings back this user's own words, so only other people's replies need asking.
        const bool othersReplied = std::any_of(replies.cbegin(), replies.cend(),
                                               [this](const Annotation& r) { return !m_store->canEdit(r); });
        connect(remove, &QPushButton::clicked, this, [this, id, othersReplied] {
            if (othersReplied
                && QMessageBox::question(this, tr("Delete Thread"),
                                         tr("Delete this thread and its replies for everyone in the group?"),
                                         QMessageBox::Yes | QMessageBox::Cancel)
                    != QMessageBox::Yes)
                return;
            m_store->remove(id);
        });
        actions->addWidget(remove);
    }
    actions->addStretch();
    auto* post = new QPushButton(first ? tr("Comment") : tr("Reply"), card);
    post->setObjectName(QStringLiteral("threadPost"));
    post->setCursor(Qt::PointingHandCursor);
    connect(post, &QPushButton::clicked, this, [this, reply, id, draftKey] {
        const QString body = reply->toPlainText().trimmed();
        if (body.isEmpty()) {
            reply->setFocus();
            return;
        }
        m_drafts.remove(draftKey);
        emit replied(id, body);
    });
    actions->addWidget(post);
    layout->addLayout(actions);
    return card;
}

QWidget* ThreadPanel::buildEntry(const Annotation& entry, bool isRoot, QWidget* parent)
{
    auto* box = new QWidget(parent);
    box->setObjectName(QStringLiteral("threadEntry"));
    auto* layout = new QVBoxLayout(box);
    layout->setContentsMargins(isRoot ? 0 : 14, isRoot ? 0 : 4, 0, 0);
    layout->setSpacing(4);

    auto* head = new QHBoxLayout;
    head->setSpacing(6);
    auto* dot = new QLabel(box);
    dot->setFixedSize(8, 8);
    dot->setStyleSheet(QStringLiteral("background: %1; border-radius: 4px;").arg(colorOf(entry).name()));
    auto* name = new QLabel(entry.authorName.isEmpty() ? tr("You") : entry.authorName, box);
    name->setObjectName(QStringLiteral("threadAuthor"));
    auto* time = new QLabel(when(entry.createdAt), box);
    time->setObjectName(QStringLiteral("threadMeta"));
    time->setToolTip(QLocale().toString(entry.createdAt.toLocalTime(), QLocale::LongFormat));
    head->addWidget(dot);
    head->addWidget(name);
    if (entry.ai) {
        auto* badge = new QLabel(tr("AI"), box);
        badge->setObjectName(QStringLiteral("threadAiBadge"));
        badge->setToolTip(tr("Written by the AI. %1 chose to leave it here.")
                              .arg(entry.authorName.isEmpty() ? tr("You") : entry.authorName));
        head->addWidget(badge);
    }
    head->addWidget(time);
    if (entry.isPending()) {
        auto* pending = new QLabel(tr("not sent yet"), box);
        pending->setObjectName(QStringLiteral("threadPending"));
        pending->setToolTip(tr("Saved on this machine. It goes to the group once this file is in one and you are online."));
        head->addWidget(pending);
    } else if (entry.sync == Annotation::Sync::Rejected) {
        auto* rejected = new QLabel(tr("not shared"), box);
        rejected->setObjectName(QStringLiteral("threadPending"));
        rejected->setToolTip(tr("The server would not take this one. Edit it to try again."));
        head->addWidget(rejected);
    } else if (entry.version > 1) {
        auto* edited = new QLabel(tr("edited"), box);
        edited->setObjectName(QStringLiteral("threadMeta"));
        head->addWidget(edited);
    }
    head->addStretch();
    if (isRoot && entry.resolved) {
        auto* resolved = new QLabel(tr("Resolved"), box);
        resolved->setObjectName(QStringLiteral("threadMeta"));
        head->addWidget(resolved);
    }
    if (isRoot && entry.isAnchored()) {
        auto* page = new QLabel(tr("p. %1").arg(entry.page + 1), box);
        page->setObjectName(QStringLiteral("threadMeta"));
        head->addWidget(page);
    }
    if (!isRoot && entry.parentClientId == m_focused && m_store->canEdit(entry)) {
        const QString id = entry.clientId;
        auto* edit = actionButton(tr("Edit"), box);
        auto* remove = actionButton(tr("Delete"), box);
        connect(edit, &QPushButton::clicked, this, [this, id] {
            m_editing = id;
            rebuild();
        });
        connect(remove, &QPushButton::clicked, this, [this, id] { m_store->remove(id); });
        head->addWidget(edit);
        head->addWidget(remove);
    }
    layout->addLayout(head);

    if (isRoot && !entry.quote.trimmed().isEmpty()) {
        auto* quote = new QLabel(QStringLiteral("“%1”").arg(clip(entry.quote, 220)), box);
        quote->setObjectName(QStringLiteral("threadQuote"));
        quote->setWordWrap(true);
        quote->setStyleSheet(QStringLiteral("border-left-color: %1;").arg(colorOf(entry).name()));
        quote->installEventFilter(this);
        layout->addWidget(quote);
    } else if (isRoot && entry.kind == QLatin1String("ink") && entry.body.isEmpty()) {
        auto* drawing = new QLabel(tr("A drawing on page %1").arg(entry.page + 1), box);
        drawing->setObjectName(QStringLiteral("threadMeta"));
        layout->addWidget(drawing);
    }
    if (isRoot && !entry.anchorCurrent) {
        auto* stale = new QLabel(tr("Made on an earlier version of this file"), box);
        stale->setObjectName(QStringLiteral("threadStale"));
        stale->setToolTip(tr("The file changed after this was written, so the mark may sit in a different place or be missing."));
        layout->addWidget(stale);
    }

    if (entry.clientId == m_editing) {
        const QString key = QStringLiteral("edit:") + entry.clientId;
        auto* edit = editor(key, QString(), box);
        edit->setPlainText(m_drafts.contains(key) ? m_drafts.value(key) : entry.body);
        edit->installEventFilter(this);
        connect(edit, &QPlainTextEdit::textChanged, this, [this, edit, key] { m_drafts[key] = edit->toPlainText(); });
        auto* buttons = new QHBoxLayout;
        auto* cancel = actionButton(tr("Cancel"), box);
        auto* save = new QPushButton(tr("Save"), box);
        save->setObjectName(QStringLiteral("threadPost"));
        buttons->addStretch();
        buttons->addWidget(cancel);
        buttons->addWidget(save);
        layout->addWidget(edit);
        layout->addLayout(buttons);
        const QString id = entry.clientId;
        connect(cancel, &QPushButton::clicked, this, [this, key] {
            m_drafts.remove(key);
            m_editing.clear();
            rebuild();
        });
        connect(save, &QPushButton::clicked, this, [this, edit, key, id] {
            const QString body = edit->toPlainText().trimmed();
            if (body.isEmpty())
                return;
            m_drafts.remove(key);
            m_editing.clear();
            m_store->edit(id, body);
            rebuild();
        });
        QTimer::singleShot(0, edit, [edit] { edit->setFocus(); });
    } else if (!entry.body.isEmpty()) {
        auto* body = new QLabel(box);
        body->setTextFormat(entry.ai ? Qt::MarkdownText : Qt::PlainText);
        body->setText(entry.body);
        body->setObjectName(QStringLiteral("threadBody"));
        body->setWordWrap(true);
        body->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->installEventFilter(this);
        layout->addWidget(body);
    }
    return box;
}

bool ThreadPanel::eventFilter(QObject* watched, QEvent* event)
{
    auto* edit = qobject_cast<QPlainTextEdit*>(watched);
    if (edit && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool submit = (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
                            && key->modifiers().testFlag(Qt::ControlModifier);
        const bool cancel = key->key() == Qt::Key_Escape;
        if (submit || cancel) {
            event->accept();
            if (event->type() == QEvent::ShortcutOverride)
                return true;
            const QString draftKey = edit->property("draftKey").toString();
            if (edit == m_composerEdit) {
                submit ? postComposer() : closeComposer();
            } else if (draftKey.startsWith(QLatin1String("reply:"))) {
                if (submit) {
                    const QString body = edit->toPlainText().trimmed();
                    if (!body.isEmpty()) {
                        m_drafts.remove(draftKey);
                        emit replied(draftKey.mid(6), body);
                    }
                } else {
                    edit->clearFocus();
                }
            } else if (draftKey.startsWith(QLatin1String("edit:"))) {
                const QString id = draftKey.mid(5);
                const QString body = edit->toPlainText().trimmed();
                m_drafts.remove(draftKey);
                m_editing.clear();
                if (submit && !body.isEmpty())
                    m_store->edit(id, body);
                rebuild();
            }
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonPress) {
        for (QObject* o = watched; o && o != this; o = o->parent()) {
            const QString id = o->property("threadId").toString();
            if (id.isEmpty())
                continue;
            if (id != m_focused) {
                focusThread(id);
                emit threadActivated(id);
            }
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}
