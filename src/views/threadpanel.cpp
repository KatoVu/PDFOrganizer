#include "threadpanel.h"

#include "controllers/annotationstore.h"
#include "utils/imagestore.h"
#include "utils/mentions.h"
#include "views/readerstyle.h"
#include "views/wraptext.h"

#include <QSet>
#include <QAbstractItemView>
#include <QComboBox>
#include <QCompleter>
#include <QFileDialog>
#include <QPixmap>
#include <QImage>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QStringListModel>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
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

// A comment's pictures sit under its editor as thumbnails, out of the text; they join the
// Markdown as ![](image:…) lines when it is posted, the way Zotero lets a note hold an image.
QStringList pictures(const QPlainTextEdit* edit)
{
    return edit->property("pictures").toStringList();
}

QString bodyOf(const QPlainTextEdit* edit)
{
    QString body = edit->toPlainText().trimmed();
    for (const QString& name : pictures(edit))
        body += (body.isEmpty() ? QString() : QStringLiteral("\n\n")) + QStringLiteral("![](image:%1)").arg(name);
    return body;
}

void refreshStrip(QPlainTextEdit* edit);

void setPictures(QPlainTextEdit* edit, const QStringList& names)
{
    edit->setProperty("pictures", names);
    refreshStrip(edit);
    emit edit->textChanged();
}

void setBodyOf(QPlainTextEdit* edit, const QString& body)
{
    static const QRegularExpression picture(
        QStringLiteral("\\n*!\\[[^\\]\\n]*\\]\\(image:([0-9a-f]{64}\\.(?:png|jpg|gif))\\)"));
    QStringList names;
    for (auto it = picture.globalMatch(body); it.hasNext();)
        names << it.next().captured(1);
    edit->setProperty("pictures", names);
    edit->setPlainText(QString(body).remove(picture).trimmed());
    refreshStrip(edit);
}

/// The thumbnails under @p edit; put it in the layout right after the editor.
QWidget* pictureStrip(QPlainTextEdit* edit)
{
    auto* strip = edit->property("pictureStrip").value<QWidget*>();
    if (!strip) {
        strip = new QWidget(edit->parentWidget());
        strip->setObjectName(QStringLiteral("threadPictureStrip"));
        auto* row = new QHBoxLayout(strip);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        edit->setProperty("pictureStrip", QVariant::fromValue(strip));
        QObject::connect(ImageStore::instance(), &ImageStore::ready, strip, [edit](const QString& name) {
            if (pictures(edit).contains(name))
                refreshStrip(edit);
        });
        refreshStrip(edit);
    }
    return strip;
}

void refreshStrip(QPlainTextEdit* edit)
{
    auto* strip = edit->property("pictureStrip").value<QWidget*>();
    if (!strip)
        return;
    QLayout* row = strip->layout();
    while (QLayoutItem* item = row->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const QStringList names = pictures(edit);
    const qreal dpr = strip->devicePixelRatioF();
    for (const QString& name : names) {
        auto* thumb = new QToolButton(strip);
        thumb->setObjectName(QStringLiteral("threadPicture"));
        thumb->setFixedSize(64, 64);
        thumb->setIconSize(QSize(58, 58));
        thumb->setCursor(Qt::PointingHandCursor);
        const QImage image(ImageStore::path(name));
        if (image.isNull()) {
            thumb->setText(QObject::tr("…"));
            thumb->setToolTip(QObject::tr("Downloading the picture"));
        } else {
            QPixmap pixmap = QPixmap::fromImage(
                image.scaled(QSize(58, 58) * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            pixmap.setDevicePixelRatio(dpr);
            thumb->setIcon(pixmap);
            thumb->setToolTip(QObject::tr("Open the picture"));
        }
        QObject::connect(thumb, &QToolButton::clicked, thumb, [name] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(ImageStore::path(name)));
        });
        auto* remove = new QToolButton(thumb);
        remove->setObjectName(QStringLiteral("threadPictureRemove"));
        remove->setIcon(ReaderStyle::icon(ReaderStyle::Icon::Close));
        remove->setIconSize(QSize(11, 11));
        remove->setFixedSize(18, 18);
        remove->move(64 - 20, 2);
        remove->setCursor(Qt::PointingHandCursor);
        remove->setToolTip(QObject::tr("Remove the picture"));
        QObject::connect(remove, &QToolButton::clicked, edit, [edit, name] {
            QStringList left = pictures(edit);
            left.removeAll(name);
            // Deferred: this button goes with the strip it is rebuilt from.
            QTimer::singleShot(0, edit, [edit, left] { setPictures(edit, left); });
        });
        row->addWidget(thumb);
    }
    static_cast<QHBoxLayout*>(row)->addStretch();
    strip->setVisible(!names.isEmpty());
}

QPushButton* attachButton(QPlainTextEdit* edit, QWidget* parent)
{
    auto* button = actionButton(QObject::tr("Picture…"), parent);
    button->setToolTip(QObject::tr("Attach a PNG, JPEG or GIF picture"));
    QObject::connect(button, &QPushButton::clicked, edit, [edit] {
        const QStringList files = QFileDialog::getOpenFileNames(edit, QObject::tr("Attach Pictures"), QString(),
                                                                QObject::tr("Pictures (*.png *.jpg *.jpeg *.gif)"));
        QStringList names = pictures(edit);
        for (const QString& file : files) {
            QString error;
            const QString name = ImageStore::add(file, &error);
            if (name.isEmpty())
                QMessageBox::warning(edit, QObject::tr("Attach Picture"), error);
            else if (!names.contains(name))
                names << name;
        }
        setPictures(edit, names);
        edit->setFocus();
    });
    return button;
}

QLabel* avatar(const Annotation& entry, int size, QWidget* parent)
{
    const QString name = entry.authorName.isEmpty() ? QObject::tr("You") : entry.authorName;
    auto* label = new QLabel(name.left(1).toUpper(), parent);
    label->setObjectName(QStringLiteral("threadAvatar"));
    label->setFixedSize(size, size);
    label->setAlignment(Qt::AlignCenter);
    label->setStyleSheet(QStringLiteral("background: %1; border-radius: %2px;")
                             .arg(ReaderStyle::authorColor(entry.authorId).name())
                             .arg(size / 2));
    return label;
}

/// A comment box that leaves Enter, Tab and Esc to the @mention list while it is open.
class CommentEdit : public QPlainTextEdit
{
public:
    using QPlainTextEdit::QPlainTextEdit;
    QCompleter* completer = nullptr;

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if (completer && completer->popup()->isVisible()) {
            switch (event->key()) {
            case Qt::Key_Return:
            case Qt::Key_Enter:
            case Qt::Key_Tab:
            case Qt::Key_Backtab:
            case Qt::Key_Escape:
                event->ignore();
                return;
            default:
                break;
            }
        }
        QPlainTextEdit::keyPressEvent(event);
    }
};

/// Offers the group's papers after an @ in a comment.
class MentionCompleter : public QObject
{
public:
    MentionCompleter(CommentEdit* edit, std::function<QList<PaperRef>()> papers)
        : QObject(edit)
        , m_edit(edit)
        , m_papers(std::move(papers))
        , m_completer(new QCompleter(this))
        , m_model(new QStringListModel(this))
    {
        m_completer->setModel(m_model);
        m_completer->setWidget(edit);
        m_completer->setCaseSensitivity(Qt::CaseInsensitive);
        m_completer->setFilterMode(Qt::MatchContains);
        m_completer->setCompletionMode(QCompleter::PopupCompletion);
        m_completer->setMaxVisibleItems(8);
        m_completer->popup()->setObjectName(QStringLiteral("mentionPopup"));
        edit->completer = m_completer;
        QObject::connect(edit, &QPlainTextEdit::textChanged, this, [this] { update(); });
        QObject::connect(m_completer, qOverload<const QString&>(&QCompleter::activated), this,
                         [this](const QString& slug) { insert(slug); });
    }

private:
    /// The partial name typed after an @ just before the cursor, or nothing.
    QString prefix(int* start = nullptr) const
    {
        const QTextCursor cursor = m_edit->textCursor();
        const QString before = m_edit->toPlainText().left(cursor.position());
        const int at = int(before.lastIndexOf(QLatin1Char('@')));
        if (at < 0 || (at > 0 && !before.at(at - 1).isSpace() && !before.at(at - 1).isPunct()))
            return QStringLiteral("\x01");
        const QString typed = before.mid(at + 1);
        if (typed.contains(QRegularExpression(QStringLiteral("\\s"))))
            return QStringLiteral("\x01");
        if (start)
            *start = at;
        return typed;
    }

    void update()
    {
        const QString typed = prefix();
        if (typed == QStringLiteral("\x01")) {
            m_completer->popup()->hide();
            return;
        }
        QStringList slugs;
        for (const PaperRef& paper : m_papers())
            slugs << paper.slug;
        m_model->setStringList(slugs);
        m_completer->setCompletionPrefix(typed);
        if (m_completer->completionCount() == 0) {
            m_completer->popup()->hide();
            return;
        }
        QRect at = m_edit->cursorRect();
        at.setWidth(qMax(260, m_completer->popup()->sizeHintForColumn(0) + 24));
        m_completer->complete(at);
        m_completer->popup()->setCurrentIndex(m_completer->completionModel()->index(0, 0));
    }

    void insert(const QString& slug)
    {
        int start = -1;
        prefix(&start);
        if (start < 0)
            return;
        QTextCursor cursor = m_edit->textCursor();
        cursor.setPosition(start, QTextCursor::MoveAnchor);
        cursor.setPosition(m_edit->textCursor().position(), QTextCursor::KeepAnchor);
        cursor.insertText(QStringLiteral("@") + slug + QLatin1Char(' '));
        m_edit->setTextCursor(cursor);
        m_completer->popup()->hide();
    }

    QPlainTextEdit* m_edit;
    std::function<QList<PaperRef>()> m_papers;
    QCompleter* m_completer;
    QStringListModel* m_model;
};

}

ThreadPanel::ThreadPanel(AnnotationStore* store, Mode mode, QWidget* parent)
    : QWidget(parent)
    , m_store(store)
    , m_mode(mode)
{
    setObjectName(QStringLiteral("threadPanel"));
    setProperty("single", mode == Mode::Single);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_bar = new QWidget(this);
    m_bar->setObjectName(QStringLiteral("threadBar"));
    auto* barLayout = new QVBoxLayout(m_bar);
    barLayout->setContentsMargins(12, 10, 12, 8);
    barLayout->setSpacing(8);
    m_search = new QLineEdit(m_bar);
    m_search->setObjectName(QStringLiteral("threadSearch"));
    m_search->setPlaceholderText(tr("Search comments"));
    ReaderStyle::clearButton(m_search);
    m_search->addAction(ReaderStyle::icon(ReaderStyle::Icon::Search), QLineEdit::LeadingPosition);
    barLayout->addWidget(m_search);
    auto* filters = new QHBoxLayout;
    filters->setSpacing(6);
    m_filter = new QComboBox(m_bar);
    m_filter->setObjectName(QStringLiteral("threadFilter"));
    m_filter->addItem(tr("Everyone"), kEveryone);
    m_filter->addItem(tr("Mine"), kMine);
    m_filter->setToolTip(tr("Whose comments and marks to show"));
    m_resolvedToggle = new QToolButton(m_bar);
    m_resolvedToggle->setObjectName(QStringLiteral("threadToggle"));
    m_resolvedToggle->setText(tr("Resolved"));
    m_resolvedToggle->setCheckable(true);
    m_resolvedToggle->setToolTip(tr("Show resolved threads"));
    filters->addWidget(m_filter);
    filters->addWidget(m_resolvedToggle);
    filters->addStretch();
    barLayout->addLayout(filters);
    root->addWidget(m_bar);
    m_bar->setVisible(mode == Mode::List);

    m_composer = new QFrame(this);
    m_composer->setObjectName(QStringLiteral("threadComposer"));
    auto* composerLayout = new QVBoxLayout(m_composer);
    composerLayout->setContentsMargins(12, 10, 12, 12);
    composerLayout->setSpacing(8);
    m_composerQuote = new QLabel(m_composer);
    m_composerQuote->setObjectName(QStringLiteral("threadQuote"));
    m_composerQuote->setWordWrap(true);
    m_composerEdit = editor(QString(), tr("Write a comment… Markdown and $math$ work, @ cites a paper"), m_composer);
    m_composerEdit->setFixedHeight(84);
    auto* composerButtons = new QHBoxLayout;
    auto* hint = new QLabel(tr("Ctrl+Enter to post"), m_composer);
    hint->setObjectName(QStringLiteral("threadMeta"));
    auto* cancel = actionButton(tr("Cancel"), m_composer);
    auto* post = new QPushButton(tr("Comment"), m_composer);
    post->setObjectName(QStringLiteral("threadPost"));
    post->setCursor(Qt::PointingHandCursor);
    composerButtons->addWidget(attachButton(m_composerEdit, m_composer));
    composerButtons->addWidget(hint);
    composerButtons->addStretch();
    composerButtons->addWidget(cancel);
    composerButtons->addWidget(post);
    composerLayout->addWidget(m_composerQuote);
    composerLayout->addWidget(m_composerEdit);
    composerLayout->addWidget(pictureStrip(m_composerEdit));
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
    m_listLayout->setContentsMargins(mode == Mode::List ? 12 : 0, mode == Mode::List ? 2 : 0,
                                     mode == Mode::List ? 12 : 0, mode == Mode::List ? 14 : 0);
    m_listLayout->setSpacing(10);
    m_scroll->setWidget(m_list);
    root->addWidget(m_scroll, 1);

    const auto filtersMoved = [this] {
        rebuild();
        emit filtersChanged();
    };
    connect(m_filter, &QComboBox::currentIndexChanged, this, filtersMoved);
    connect(m_resolvedToggle, &QToolButton::toggled, this, filtersMoved);
    connect(m_search, &QLineEdit::textChanged, this, [this] { rebuild(); });
    rebuild();
}

QPlainTextEdit* ThreadPanel::editor(const QString& draftKey, const QString& placeholder, QWidget* parent)
{
    auto* edit = new CommentEdit(parent);
    edit->setObjectName(QStringLiteral("threadEditor"));
    edit->setProperty("draftKey", draftKey);
    edit->setPlaceholderText(placeholder);
    edit->setTabChangesFocus(true);
    edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    edit->setFixedHeight(64);
    edit->installEventFilter(this);
    new MentionCompleter(edit, [this] {
        refreshPapers();
        return m_papers;
    });
    return edit;
}

void ThreadPanel::setPapers(std::function<QList<PaperRef>()> papers)
{
    m_paperSource = std::move(papers);
    refreshPapers();
    rebuild();
}

void ThreadPanel::refreshPapers()
{
    m_papers = m_paperSource ? m_paperSource() : QList<PaperRef>();
    m_pathsBySlug.clear();
    for (const PaperRef& paper : std::as_const(m_papers))
        m_pathsBySlug.insert(paper.slug.toLower(), paper.path);
}

void ThreadPanel::setRows(const QList<Annotation>& rows)
{
    // Notes on the paper as a whole are its summary, shown under Paper details and in the library.
    QSet<QString> summary;
    for (const Annotation& a : rows) {
        if (!a.isReply() && !a.isAnchored())
            summary.insert(a.clientId);
    }
    m_rows.clear();
    for (const Annotation& a : rows) {
        if (!summary.contains(a.clientId) && !summary.contains(a.parentClientId))
            m_rows << a;
    }
    if (!m_focused.isEmpty()
        && std::none_of(m_rows.cbegin(), m_rows.cend(), [this](const Annotation& a) { return a.clientId == m_focused; })) {
        m_focused.clear();
        if (m_mode == Mode::Single && !composing())
            emit closeRequested();
    }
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

bool ThreadPanel::matchesSearch(const Annotation& root) const
{
    const QString needle = m_search->text().trimmed();
    if (needle.isEmpty())
        return true;
    const auto has = [&needle](const Annotation& a) {
        return a.body.contains(needle, Qt::CaseInsensitive) || a.quote.contains(needle, Qt::CaseInsensitive)
               || a.authorName.contains(needle, Qt::CaseInsensitive);
    };
    if (has(root))
        return true;
    return std::any_of(m_rows.cbegin(), m_rows.cend(),
                       [&](const Annotation& a) { return a.parentClientId == root.clientId && has(a); });
}

void ThreadPanel::focusThread(const QString& id, bool reply)
{
    m_focused = id;
    m_focusReply = reply;
    if (m_mode == Mode::Single)
        closeComposer();
    rebuild();
    QTimer::singleShot(0, this, [this, id] {
        if (QWidget* card = m_cards.value(id))
            m_scroll->ensureWidgetVisible(card, 0, 12);
    });
}

QPixmap ThreadPanel::areaPixmap(int page, const QRectF& box) const
{
    if (!m_renderArea || box.isEmpty())
        return {};
    // As wide as the card allows, never taller than a third of a screen.
    const qreal dpr = devicePixelRatioF();
    int width = 280;
    if (box.height() > 0 && box.width() > 0)
        width = int(qMin<qreal>(width, 260 * box.width() / box.height() * 1.3));
    QImage image = m_renderArea(page, box, int(qMax(40, width) * dpr));
    if (image.isNull())
        return {};
    image.setDevicePixelRatio(dpr);
    return QPixmap::fromImage(image);
}

void ThreadPanel::openComposer(const Anchor& anchor)
{
    m_composerAnchor = anchor;
    m_composerQuote->setPixmap({});
    if (anchor.kind == QLatin1String("area") && !anchor.shapes.isEmpty()) {
        const QPixmap area = areaPixmap(anchor.page, anchor.shapes.first().boundingRect());
        if (!area.isNull())
            m_composerQuote->setPixmap(area);
        else
            m_composerQuote->setText(tr("An area on page %1").arg(anchor.page + 1));
    } else if (!anchor.quote.trimmed().isEmpty())
        m_composerQuote->setText(QStringLiteral("“%1”").arg(clip(anchor.quote, 220)));
    else if (anchor.page >= 0)
        m_composerQuote->setText(tr("Note on page %1").arg(anchor.page + 1));
    else
        m_composerQuote->setText(tr("Note on the whole paper"));
    if (m_mode == Mode::Single) {
        m_focused.clear();
        rebuild();
    }
    m_composer->show();
    m_composerEdit->setFocus();
    emit contentChanged();
}

bool ThreadPanel::composing() const
{
    return m_composer->isVisible() || !m_composer->isHidden();
}

void ThreadPanel::closeComposer()
{
    const bool was = !m_composer->isHidden();
    setBodyOf(m_composerEdit, {});
    m_composer->hide();
    m_composerAnchor = {};
    if (was && m_mode == Mode::Single && m_focused.isEmpty())
        emit closeRequested();
}

void ThreadPanel::postComposer()
{
    const QString body = bodyOf(m_composerEdit);
    if (body.isEmpty())
        return;
    const Anchor anchor = m_composerAnchor;
    setBodyOf(m_composerEdit, {});
    m_composer->hide();
    m_composerAnchor = {};
    emit composed(anchor, body);
}

int ThreadPanel::contentHeight(int width) const
{
    const auto heightOf = [width](const QWidget* widget) {
        const QLayout* layout = widget->layout();
        return layout->hasHeightForWidth() ? layout->totalHeightForWidth(width) : layout->totalSizeHint().height();
    };
    int height = m_order.isEmpty() ? 0 : heightOf(m_list);
    if (!m_composer->isHidden())
        height += heightOf(m_composer);
    return height;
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
    int lastPage = -2;
    for (const Annotation& root : std::as_const(roots)) {
        const QList<Annotation> thread = replies.value(root.clientId);
        const bool discussed = !root.body.isEmpty() || !thread.isEmpty();
        anyThread |= discussed;
        if (m_mode == Mode::Single) {
            if (root.clientId != m_focused)
                continue;
        } else if (root.clientId != m_focused && (!discussed || !passes(root) || !matchesSearch(root))) {
            continue;
        }
        m_order << root.clientId;
        if (m_mode == Mode::List && root.page != lastPage) {
            lastPage = root.page;
            auto* header = new QLabel(root.page < 0 ? tr("Whole paper") : tr("Page %1").arg(root.page + 1), m_list);
            header->setObjectName(QStringLiteral("threadPageHeader"));
            m_listLayout->addWidget(header);
        }
        QWidget* card = buildCard(root, thread);
        m_cards.insert(root.clientId, card);
        m_listLayout->addWidget(card);
    }

    if (m_order.isEmpty() && m_mode == Mode::List) {
        QString text;
        if (!m_search->text().trimmed().isEmpty())
            text = tr("No comments mention “%1”.").arg(m_search->text().trimmed());
        else if (anyThread)
            text = tr("No threads match these filters.");
        else
            text = tr("No comments yet.\n\nSelect text and press C to start a discussion on it, or pin a "
                      "note anywhere with N. What the paper as a whole is about goes in its summary, under "
                      "Paper details.");
        auto* empty = new QLabel(text, m_list);
        empty->setObjectName(QStringLiteral("readerEmpty"));
        empty->setWordWrap(true);
        empty->setAlignment(Qt::AlignCenter);
        m_listLayout->addWidget(empty);
    }
    if (m_mode == Mode::List)
        m_listLayout->addStretch();
    else
        m_scroll->setVisible(!m_order.isEmpty());

    if (m_focusReply) {
        m_focusReply = false;
        focusKey = QStringLiteral("reply:") + m_focused;
        cursor = int(m_drafts.value(focusKey).size());
    }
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
    QTimer::singleShot(0, this, [this, scroll] {
        m_scroll->verticalScrollBar()->setValue(scroll);
        emit contentChanged();
    });
}

QWidget* ThreadPanel::buildCard(const Annotation& root, const QList<Annotation>& replies)
{
    const bool focused = root.clientId == m_focused;
    auto* card = new QFrame(m_list);
    card->setObjectName(QStringLiteral("threadCard"));
    card->setProperty("threadId", root.clientId);
    card->setProperty("focused", focused && m_mode == Mode::List);
    card->setProperty("single", m_mode == Mode::Single);
    card->installEventFilter(this);
    auto* layout = new QVBoxLayout(card);
    const int pad = m_mode == Mode::Single ? 14 : 12;
    layout->setContentsMargins(pad, 12, pad, 12);
    layout->setSpacing(8);

    layout->addWidget(buildEntry(root, true, card));
    for (const Annotation& reply : replies) {
        auto* rule = new QFrame(card);
        rule->setObjectName(QStringLiteral("threadRule"));
        rule->setFixedHeight(1);
        layout->addWidget(rule);
        layout->addWidget(buildEntry(reply, false, card));
    }

    if (!focused)
        return card;

    const QString draftKey = QStringLiteral("reply:") + root.clientId;
    const bool first = root.body.isEmpty() && replies.isEmpty();
    auto* reply = editor(draftKey, first ? tr("Comment on this… Markdown, $math$ and @papers work") : tr("Reply…"), card);
    setBodyOf(reply, m_drafts.value(draftKey));
    connect(reply, &QPlainTextEdit::textChanged, this,
            [this, reply, draftKey] { m_drafts[draftKey] = bodyOf(reply); });
    layout->addSpacing(2);
    layout->addWidget(reply);
    layout->addWidget(pictureStrip(reply));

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
    actions->addWidget(attachButton(reply, card));
    actions->addStretch();
    auto* post = new QPushButton(first ? tr("Comment") : tr("Reply"), card);
    post->setObjectName(QStringLiteral("threadPost"));
    post->setCursor(Qt::PointingHandCursor);
    connect(post, &QPushButton::clicked, this, [this, reply, id, draftKey] {
        const QString body = bodyOf(reply);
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
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* head = new QHBoxLayout;
    head->setSpacing(7);
    head->addWidget(avatar(entry, isRoot ? 22 : 18, box));
    auto* name = new QLabel(entry.authorName.isEmpty() ? tr("You") : entry.authorName, box);
    name->setObjectName(QStringLiteral("threadAuthor"));
    head->addWidget(name);
    if (entry.ai) {
        auto* badge = new QLabel(tr("AI"), box);
        badge->setObjectName(QStringLiteral("threadAiBadge"));
        badge->setToolTip(tr("Written by the AI. %1 chose to leave it here.")
                              .arg(entry.authorName.isEmpty() ? tr("You") : entry.authorName));
        head->addWidget(badge);
    }
    auto* time = new QLabel(when(entry.createdAt), box);
    time->setObjectName(QStringLiteral("threadMeta"));
    time->setToolTip(QLocale().toString(entry.createdAt.toLocalTime(), QLocale::LongFormat));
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
        resolved->setObjectName(QStringLiteral("threadResolved"));
        head->addWidget(resolved);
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

    const QPixmap area = isRoot && entry.kind == QLatin1String("area") && !entry.geometry.isEmpty()
                             ? areaPixmap(entry.page, entry.geometry.first().boundingRect())
                             : QPixmap();
    if (!area.isNull()) {
        auto* picture = new QLabel(box);
        picture->setObjectName(QStringLiteral("threadArea"));
        picture->setPixmap(area);
        picture->setToolTip(entry.quote.isEmpty() ? QString() : clip(entry.quote, 400));
        picture->installEventFilter(this);
        layout->addWidget(picture);
    } else if (isRoot && !entry.quote.trimmed().isEmpty()) {
        const QColor tint = colorOf(entry);
        auto* quote = new QLabel(clip(entry.quote, 320), box);
        quote->setObjectName(QStringLiteral("threadQuote"));
        quote->setWordWrap(true);
        quote->setMinimumWidth(1);
        quote->setStyleSheet(QStringLiteral("background: rgba(%1, %2, %3, 40);")
                                 .arg(tint.red())
                                 .arg(tint.green())
                                 .arg(tint.blue()));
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
        setBodyOf(edit, m_drafts.contains(key) ? m_drafts.value(key) : entry.body);
        connect(edit, &QPlainTextEdit::textChanged, this, [this, edit, key] { m_drafts[key] = bodyOf(edit); });
        auto* buttons = new QHBoxLayout;
        auto* cancel = actionButton(tr("Cancel"), box);
        auto* save = new QPushButton(tr("Save"), box);
        save->setObjectName(QStringLiteral("threadPost"));
        buttons->addWidget(attachButton(edit, box));
        buttons->addStretch();
        buttons->addWidget(cancel);
        buttons->addWidget(save);
        layout->addWidget(edit);
        layout->addWidget(pictureStrip(edit));
        layout->addLayout(buttons);
        const QString id = entry.clientId;
        connect(cancel, &QPushButton::clicked, this, [this, key] {
            m_drafts.remove(key);
            m_editing.clear();
            rebuild();
        });
        connect(save, &QPushButton::clicked, this, [this, edit, key, id] {
            const QString body = bodyOf(edit);
            if (body.isEmpty())
                return;
            m_drafts.remove(key);
            m_editing.clear();
            m_store->edit(id, body);
            rebuild();
        });
        QTimer::singleShot(0, edit, [edit] { edit->setFocus(); });
    } else if (!entry.body.isEmpty()) {
        auto* body = new WrapText(box);
        body->setObjectName(QStringLiteral("threadBody"));
        body->setRichText(entry.body, m_pathsBySlug, !entry.ai);
        connect(body, &WrapText::linkActivated, this, [this](const QString& link) {
            if (link.startsWith(QLatin1String("paper:")))
                emit paperRequested(QUrl::fromPercentEncoding(link.mid(6).toUtf8()));
        });
        body->viewport()->installEventFilter(this);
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
                    const QString body = bodyOf(edit);
                    if (!body.isEmpty()) {
                        m_drafts.remove(draftKey);
                        emit replied(draftKey.mid(6), body);
                    }
                } else if (m_mode == Mode::Single) {
                    emit closeRequested();
                } else {
                    edit->clearFocus();
                }
            } else if (draftKey.startsWith(QLatin1String("edit:"))) {
                const QString id = draftKey.mid(5);
                const QString body = bodyOf(edit);
                m_drafts.remove(draftKey);
                m_editing.clear();
                if (submit && !body.isEmpty())
                    m_store->edit(id, body);
                rebuild();
            }
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonPress && m_mode == Mode::List) {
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
