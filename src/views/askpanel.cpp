#include "askpanel.h"

#include "controllers/annotationstore.h"
#include "controllers/textindexer.h"
#include "database/databasemanager.h"
#include "views/readerpane.h"
#include "views/wraptext.h"

#include <QApplication>
#include <QClipboard>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPdfDocument>
#include <QDir>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QStandardPaths>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {

constexpr int kTurnsSent = 20;
const QColor kAiColor(0xb9, 0xa4, 0xff);

QString clip(const QString& text, int length)
{
    const QString flat = text.simplified();
    return flat.size() > length ? flat.left(length).trimmed() + QStringLiteral("…") : flat;
}

QString joinPages(const QStringList& pages, int limit)
{
    QString text;
    for (int i = 0; i < pages.size() && text.size() < limit; ++i) {
        if (!pages[i].trimmed().isEmpty())
            text += QStringLiteral("[Page %1]\n%2\n\n").arg(i + 1).arg(pages[i]);
    }
    return text.left(limit);
}

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QPushButton* button(const QString& text, const QString& name, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(name);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QLabel* label(const QString& text, const QString& name, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(name);
    label->setWordWrap(true);
    label->setMinimumWidth(1);
    return label;
}

}

AskPanel::AskPanel(ReaderPane* pane, AnnotationStore* store, DatabaseManager* db, const QString& fileUuid)
    : m_pane(pane)
    , m_store(store)
    , m_db(db)
    , m_uuid(fileUuid)
{
    setObjectName(QStringLiteral("askPanel"));
    Thread whole;
    whole.id = newId();
    m_threads << whole;
    m_open = whole.id;
    // Conversations used to be kept on disk; now they last only while the paper is open.
    m_db->clearAiLines(m_uuid, QStringLiteral("chat"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_setup = new QFrame(this);
    m_setup->setObjectName(QStringLiteral("askSetup"));
    auto* setupLayout = new QVBoxLayout(m_setup);
    setupLayout->setContentsMargins(16, 20, 16, 16);
    setupLayout->setSpacing(10);
    m_setupTitle = label({}, QStringLiteral("askTitle"), m_setup);
    setupLayout->addWidget(m_setupTitle);
    m_setupBody = label({}, QStringLiteral("askBody"), m_setup);
    setupLayout->addWidget(m_setupBody);
    m_signInButton = button(tr("Sign in to Gemini…"), QStringLiteral("askCta"), m_setup);
    setupLayout->addWidget(m_signInButton);
    m_setupText = label({}, QStringLiteral("threadMeta"), m_setup);
    m_setupText->hide();
    setupLayout->addWidget(m_setupText);
    m_setupButton = button({}, QStringLiteral("threadAction"), m_setup);
    auto* setupButton = m_setupButton;
    setupLayout->addWidget(setupButton, 0, Qt::AlignLeft);
    setupLayout->addStretch();
    root->addWidget(m_setup, 1);
    connect(m_signInButton, &QPushButton::clicked, this, &AskPanel::signIn);
    connect(setupButton, &QPushButton::clicked, this, &AskPanel::setupRequested);

    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("askHeader"));
    auto* head = new QHBoxLayout(m_header);
    head->setContentsMargins(6, 6, 8, 6);
    head->setSpacing(4);
    m_back = button({}, QStringLiteral("threadAction"), m_header);
    m_back->setToolTip(tr("Every conversation about this paper"));
    head->addWidget(m_back);
    m_title = label({}, QStringLiteral("askHeaderTitle"), m_header);
    m_title->setWordWrap(false);
    head->addWidget(m_title, 1);
    m_removeButton = button({}, QStringLiteral("threadAction"), m_header);
    head->addWidget(m_removeButton);
    root->addWidget(m_header);

    // Signed out, Gemini answers but will not look at pictures.
    m_signedOut = new QFrame(this);
    m_signedOut->setObjectName(QStringLiteral("askSignedOut"));
    auto* signedOut = new QHBoxLayout(m_signedOut);
    signedOut->setContentsMargins(12, 6, 8, 6);
    signedOut->setSpacing(8);
    m_signedOutText = label(signedOutText(), QStringLiteral("threadMeta"), m_signedOut);
    signedOut->addWidget(m_signedOutText, 1);
    m_signedOutButton = button(tr("Sign in…"), QStringLiteral("threadAction"), m_signedOut);
    signedOut->addWidget(m_signedOutButton, 0, Qt::AlignTop);
    root->addWidget(m_signedOut);
    connect(m_signedOutButton, &QPushButton::clicked, this, &AskPanel::signIn);
    connect(m_back, &QPushButton::clicked, this, [this] { open({}); });
    connect(m_removeButton, &QPushButton::clicked, this, [this] { remove(m_open); });

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName(QStringLiteral("threadScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("threadList"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(10);
    m_content = new QVBoxLayout;
    m_content->setSpacing(10);
    layout->addLayout(m_content);
    layout->addStretch();
    m_scroll->setWidget(content);
    root->addWidget(m_scroll, 1);

    m_composer = new QFrame(this);
    m_composer->setObjectName(QStringLiteral("askComposer"));
    auto* composerLayout = new QVBoxLayout(m_composer);
    composerLayout->setContentsMargins(12, 10, 12, 12);
    composerLayout->setSpacing(8);
    m_noteButton = button({}, QStringLiteral("askCta"), m_composer);
    composerLayout->addWidget(m_noteButton);
    m_input = new QPlainTextEdit(m_composer);
    m_input->setObjectName(QStringLiteral("threadEditor"));
    m_input->setTabChangesFocus(true);
    m_input->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_input->setFixedHeight(60);
    m_input->installEventFilter(this);
    auto* row = new QHBoxLayout;
    row->addWidget(label(tr("Enter to ask, Shift+Enter for a new line"), QStringLiteral("threadMeta"), m_composer), 1);
    m_askButton = button(tr("Ask"), QStringLiteral("threadPost"), m_composer);
    row->addWidget(m_askButton);
    composerLayout->addWidget(m_input);
    composerLayout->addLayout(row);
    root->addWidget(m_composer);

    connect(m_noteButton, &QPushButton::clicked, this, &AskPanel::writeNote);
    connect(m_askButton, &QPushButton::clicked, this, [this] { ask(m_input->toPlainText().trimmed()); });
    // An answer whose comment was deleted or undone can be left again.
    connect(m_store, &AnnotationStore::changed, this, [this](const QString& uuid) {
        if (uuid != m_uuid)
            return;
        for (Thread& t : m_threads) {
            bool reopened = false;
            for (Entry& e : t.entries) {
                if (!e.left || e.comment.isEmpty())
                    continue;
                const Annotation note = m_store->get(e.comment);
                if (note.isValid() && note.sync != Annotation::Sync::Delete)
                    continue;
                e.left = false;
                e.comment.clear();
                reopened = true;
            }
            if (reopened)
                changed(t.id);
        }
    });
    connect(AiClient::instance(), &AiClient::settingsChanged, this, &AskPanel::refreshState);
    connect(AiClient::instance(), &AiClient::signedInChanged, this, &AskPanel::refreshState);
    connect(AiClient::instance(), &AiClient::started, this, [this](const QString& chat) {
        if (thread(chat))
            changed(chat);
    });
    connect(m_pane->view(), &PageView::markActivated, this, [this](const QString& id) {
        if (!id.startsWith(QLatin1String("ai:")) || !thread(id.mid(3)))
            return;
        m_pane->showSurface(this);
        open(id.mid(3));
    });

    pane->addSurface(this, ReaderPane::SurfaceKind::Side, ReaderStyle::Icon::Sparkle, tr("Ask AI"),
                     QStringLiteral("reader.ask"));
    pane->addPopoverAction(ReaderPane::ExplainSlot, tr("Explain"), [this] {
        PageView* view = m_pane->view();
        explain(view->selectedText(), view->selectionPage(), view->selectionShapes(), areaImage());
        view->clearSelection();
    });
    pane->addPopoverAction(ReaderPane::AskSlot, tr("Ask AI"), [this] {
        PageView* view = m_pane->view();
        askAbout(view->selectedText(), view->selectionPage(), view->selectionShapes(), areaImage());
        view->clearSelection();
    });
    connect(AiClient::instance(), &AiClient::imagesBlocked, this, [this](const QString& chat) {
        if (Thread* t = thread(chat)) {
            t->notice = tr("Gemini would not take the picture while signed out, so it answered from the text inside "
                           "the box. Sign in to Gemini under Settings, AI, to send pictures.");
            changed(chat);
        }
    });
    pane->addCloseWarning([this] {
        const int open = openConversations();
        if (open == 0)
            return QString();
        return (open == 1 ? tr("An AI conversation about “%1”") : tr("%1 AI conversations about “%2”").arg(open))
            .arg(m_pane->title());
    });
    rebuild();
    refreshState();
}

AskPanel::~AskPanel()
{
    for (const Thread& thread : std::as_const(m_threads))
        AiClient::instance()->forget(thread.id);
}

int AskPanel::openConversations() const
{
    return int(std::count_if(m_threads.cbegin(), m_threads.cend(), [](const Thread& t) { return t.talked(); }));
}

AskPanel::Thread* AskPanel::thread(const QString& id)
{
    for (Thread& thread : m_threads) {
        if (thread.id == id)
            return &thread;
    }
    return nullptr;
}

QString AskPanel::newThread(int page, const QList<QPolygonF>& shapes, const QString& quote, const QImage& image)
{
    Thread thread;
    thread.id = newId();
    thread.page = page;
    thread.shapes = shapes;
    thread.quote = quote.left(5000);
    thread.image = image;
    m_threads << thread;
    return thread.id;
}

QStringList AskPanel::images(const Thread& thread) const
{
    // Sent with the conversation's first question; the tab keeps it after that.
    if (thread.image.isNull() || !thread.entries.isEmpty())
        return {};
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/webchat/uploads");
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/area-page%1-%2.png").arg(thread.page + 1).arg(thread.id.left(8));
    return thread.image.save(path, "PNG") ? QStringList{path} : QStringList{};
}

QString AskPanel::passage(const Thread& thread) const
{
    if (thread.image.isNull())
        return thread.quote;
    const QString about = tr("The attached picture is an area of page %1 the reader boxed.").arg(thread.page + 1);
    return thread.quote.isEmpty() ? about + tr(" It has no text layer.")
                                  : about + tr(" The text inside it reads:\n\n") + thread.quote;
}

void AskPanel::signIn()
{
    if (AiClient::needsKey()) {
        emit setupRequested();
        return;
    }
    const QString opened = tr("A browser window opened. Sign in to Google there; it closes by itself once Gemini "
                              "is ready. The first time can take a few minutes while Playwright is set up.");
    m_signInButton->setEnabled(false);
    m_signedOutButton->setEnabled(false);
    m_setupText->setText(opened);
    m_setupText->show();
    m_signedOutText->setText(opened);
    QPointer<AskPanel> self(this);
    const auto finish = [self](const QString& message) {
        if (!self)
            return;
        self->m_signInButton->setEnabled(true);
        self->m_signedOutButton->setEnabled(true);
        self->m_setupText->setText(message);
        self->m_setupText->setVisible(!message.isEmpty());
        self->m_signedOutText->setText(message.isEmpty() ? self->signedOutText() : message);
        self->refreshState();
    };
    AiClient::instance()->signIn([finish](const QString&) { finish({}); }, finish);
}

QString AskPanel::signedOutText() const
{
    return tr("Signed out of Gemini: it answers, but it will not look at pictures, so asking about a boxed area "
              "sends only its text.");
}

void AskPanel::open(const QString& id)
{
    if (Thread* current = thread(m_open))
        current->draft = m_input->toPlainText();
    // A passage asked about but never asked anything goes when the reader moves on.
    m_threads.removeIf([&id](const Thread& t) {
        return t.page >= 0 && t.id != id && !t.talked() && t.draft.trimmed().isEmpty();
    });
    m_open = thread(id) ? id : QString();
    if (m_open.isEmpty() && m_threads.size() == 1)
        m_open = paper().id;
    const Thread* shown = thread(m_open);
    m_input->setPlainText(shown ? shown->draft : QString());
    m_input->moveCursor(QTextCursor::End);
    if (shown && shown->page >= 0) {
        m_pane->view()->setFocusedMark(QStringLiteral("ai:") + shown->id);
        m_pane->view()->revealMark(QStringLiteral("ai:") + shown->id);
    }
    rebuild();
    refreshState();
    updateMarks();
}

void AskPanel::remove(const QString& id)
{
    Thread* doomed = thread(id);
    if (!doomed)
        return;
    AiClient::instance()->forget(id);
    if (doomed->page < 0) {
        Thread fresh;
        fresh.id = newId();
        *doomed = fresh;
        if (m_open == id)
            m_open = fresh.id;
        m_input->clear();
        rebuild();
        refreshState();
        return;
    }
    m_threads.removeIf([&id](const Thread& t) { return t.id == id; });
    if (m_open == id) {
        m_open.clear();
        open({});
    } else {
        changed({});
    }
}

void AskPanel::changed(const QString& id)
{
    if (m_open.isEmpty() || m_open == id)
        rebuild();
    refreshState();
    updateMarks();
}

void AskPanel::refreshState()
{
    const bool needsKey = AiClient::needsKey();
    const bool ready = !AiClient::needsSignIn() && !needsKey;
    const Thread* shown = thread(m_open);
    m_setupTitle->setText(needsKey ? tr("Add your %1 API key").arg(AiClient::name()) : tr("Sign in to keep asking"));
    m_setupBody->setText(needsKey ? tr("Ask AI is set to answer with %1 through its API, and needs your key. Add it in "
                                       "Settings, under AI, or switch back to the Gemini website, which needs none.")
                                        .arg(AiClient::name())
                                  : tr("Gemini, which answers Ask AI from a browser on this computer, wants a Google "
                                       "sign-in before it answers again. Your conversations stay here until you "
                                       "choose to leave a note for the group."));
    m_signInButton->setText(needsKey ? tr("Open AI settings…") : tr("Sign in to Gemini…"));
    m_setupButton->setText(needsKey ? QString() : tr("Browser settings"));
    m_setupButton->setVisible(!needsKey);
    m_signedOut->setVisible(ready && AiClient::usesBrowser() && !AiClient::signedIn());
    m_setup->setVisible(!ready);
    m_header->setVisible(ready);
    m_scroll->setVisible(ready);
    m_composer->setVisible(ready && shown);
    if (!ready)
        return;

    m_back->setText(tr("‹ All (%1)").arg(m_threads.size()));
    m_back->setVisible(shown && m_threads.size() > 1);
    if (!shown) {
        m_title->setText(tr("Conversations"));
        m_removeButton->hide();
        return;
    }
    m_title->setText(shown->page < 0          ? tr("The whole paper")
                     : shown->image.isNull() ? tr("Passage on page %1").arg(shown->page + 1)
                                             : tr("Area on page %1").arg(shown->page + 1));
    m_removeButton->setText(shown->page < 0 ? tr("Clear") : tr("Remove"));
    m_removeButton->setToolTip(shown->page < 0 ? tr("Forget this conversation and start over")
                                               : tr("Forget this conversation and take its mark off the page"));
    m_removeButton->setVisible(shown->page >= 0 || shown->talked());

    m_input->setPlaceholderText(shown->page < 0 ? tr("Ask about this paper…") : tr("Ask about this passage…"));
    const bool answered = std::any_of(shown->entries.cbegin(), shown->entries.cend(),
                                      [](const Entry& e) { return e.role == QLatin1String("model"); });
    m_noteButton->setText(shown->writingNote ? tr("Writing the note…")
                          : shown->page < 0  ? tr("Sum up as the paper's summary")
                                             : tr("Sum up as a comment on this passage"));
    m_noteButton->setToolTip(shown->page < 0
                                 ? tr("Draft what this conversation found out for the paper's summary, which the "
                                      "group sees in the library. You can edit it first.")
                                 : tr("Draft what this conversation found out as a comment on the passage, for the "
                                      "others reading the paper. You can edit it first."));
    m_noteButton->setVisible(answered && !shown->hasNote);
    m_noteButton->setEnabled(!shown->busy());
    m_askButton->setEnabled(!shown->busy());
}

void AskPanel::updateMarks()
{
    QList<PageMark> marks;
    for (const Thread& t : std::as_const(m_threads)) {
        if (t.page < 0 || t.shapes.isEmpty())
            continue;
        PageMark mark;
        mark.id = QStringLiteral("ai:") + t.id;
        mark.page = t.page;
        mark.kind = QStringLiteral("ai");
        mark.shapes = t.shapes;
        mark.color = kAiColor;
        mark.hasThread = true;
        mark.comments = int(std::count_if(t.entries.cbegin(), t.entries.cend(),
                                          [](const Entry& e) { return e.role == QLatin1String("user"); }));
        mark.busy = t.busy();
        marks << mark;
    }
    m_pane->view()->setExtraMarks(marks);
}

QString AskPanel::stateText(const Thread& thread) const
{
    if (thread.writingNote)
        return tr("Writing a note…");
    if (!thread.asking.isEmpty())
        return AiClient::instance()->isQueued(thread.id) ? tr("Waiting for a free tab…") : tr("Answering…");
    if (!thread.error.isEmpty())
        return tr("Did not answer");
    const auto asked = std::count_if(thread.entries.cbegin(), thread.entries.cend(),
                                     [](const Entry& e) { return e.role == QLatin1String("user"); });
    return asked == 0 ? tr("Nothing asked yet") : asked == 1 ? tr("1 question") : tr("%1 questions").arg(asked);
}

void AskPanel::clearLayout()
{
    while (QLayoutItem* item = m_content->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item->layout();
        delete item;
    }
}

void AskPanel::rebuild()
{
    clearLayout();
    if (const Thread* shown = thread(m_open))
        buildThread(*shown);
    else
        buildList();
}

void AskPanel::buildList()
{
    QWidget* parent = m_scroll->widget();
    m_content->addWidget(label(tr("Only you see these. They are removed when you close the paper, unless you "
                                  "leave one as a comment."),
                               QStringLiteral("threadMeta"), parent));
    for (const Thread& t : std::as_const(m_threads))
        m_content->addWidget(threadCard(t));
    m_content->addWidget(label(tr("Select a passage and choose Ask AI or Explain to start another. %1 answers "
                                  "up to %2 at once while you read.")
                                   .arg(AiClient::name())
                                   .arg(AiClient::kParallel),
                               QStringLiteral("threadMeta"), parent));
}

QWidget* AskPanel::threadCard(const Thread& t)
{
    auto* card = new QFrame(m_scroll->widget());
    card->setObjectName(QStringLiteral("askThreadCard"));
    card->setCursor(Qt::PointingHandCursor);
    card->setProperty("busy", t.busy());
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(10, 8, 6, 9);
    layout->setSpacing(4);
    auto* top = new QHBoxLayout;
    top->setSpacing(6);
    auto* name = label(t.page < 0 ? tr("The whole paper") : tr("Page %1").arg(t.page + 1),
                       QStringLiteral("threadAuthor"), card);
    auto* state = label(stateText(t), t.busy() ? QStringLiteral("askBusy")
                                      : t.error.isEmpty() ? QStringLiteral("threadMeta")
                                                          : QStringLiteral("askError"),
                        card);
    name->setWordWrap(false);
    state->setWordWrap(false);
    top->addWidget(name);
    top->addStretch();
    top->addWidget(state);
    if (t.page >= 0) {
        auto* close = button(QStringLiteral("×"), QStringLiteral("threadAction"), card);
        close->setToolTip(tr("Remove this conversation"));
        connect(close, &QPushButton::clicked, this, [this, id = t.id] { remove(id); });
        top->addWidget(close);
    }
    layout->addLayout(top);
    if (!t.image.isNull()) {
        auto* picture = new QLabel(card);
        const qreal dpr = devicePixelRatioF();
        QPixmap thumb = QPixmap::fromImage(t.image.scaled(QSize(240, 80) * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        thumb.setDevicePixelRatio(dpr);
        picture->setPixmap(thumb);
        layout->addWidget(picture);
    } else if (!t.quote.isEmpty()) {
        layout->addWidget(label(QStringLiteral("“%1”").arg(clip(t.quote, 140)), QStringLiteral("askCardQuote"), card));
    }
    QString last = t.asking;
    for (auto it = t.entries.crbegin(); last.isEmpty() && it != t.entries.crend(); ++it) {
        if (it->role == QLatin1String("user"))
            last = it->shown;
    }
    if (!last.isEmpty())
        layout->addWidget(label(clip(last, 120), QStringLiteral("threadMeta"), card));
    else if (t.page < 0)
        layout->addWidget(label(tr("Ask about the paper as a whole"), QStringLiteral("threadMeta"), card));
    card->installEventFilter(this);
    card->setProperty("thread", t.id);
    return card;
}

void AskPanel::buildThread(const Thread& t)
{
    QWidget* parent = m_scroll->widget();
    if (!t.image.isNull()) {
        auto* picture = new QLabel(parent);
        const qreal dpr = devicePixelRatioF();
        QPixmap shown = QPixmap::fromImage(t.image.scaled(QSize(280, 320) * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        shown.setDevicePixelRatio(dpr);
        picture->setPixmap(shown);
        picture->setObjectName(QStringLiteral("threadArea"));
        m_content->addWidget(picture);
    } else if (!t.quote.isEmpty()) {
        auto* quote = label(QStringLiteral("“%1”").arg(clip(t.quote, 400)), QStringLiteral("threadQuote"), parent);
        quote->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_content->addWidget(quote);
    } else if (!t.talked()) {
        auto* empty = new QWidget(parent);
        auto* layout = new QVBoxLayout(empty);
        layout->setContentsMargins(0, 6, 0, 0);
        layout->setSpacing(6);
        layout->addWidget(label(tr("Ask about this paper"), QStringLiteral("askTitle"), empty));
        layout->addWidget(label(tr("Or select a passage and choose Explain or Ask AI: it gets a conversation of its "
                                   "own, marked beside the passage, and only it and its page are sent."),
                                QStringLiteral("threadMeta"), empty));
        layout->addSpacing(4);
        for (const QString& starter : {tr("What problem does this paper solve?"), tr("How does the method work?"),
                                       tr("What are the key results?"), tr("What are the limitations?")}) {
            auto* chip = button(starter, QStringLiteral("askStarter"), empty);
            connect(chip, &QPushButton::clicked, this, [this, starter] { ask(starter); });
            layout->addWidget(chip);
        }
        m_content->addWidget(empty);
    }
    if (t.page < 0 && t.talked())
        m_content->addWidget(label(AiClient::usesBrowser()
                                       ? tr("Asked through Gemini in a browser on this computer. Only you see this.")
                                       : tr("Asked through the %1 API with your key. Only you see this.")
                                             .arg(AiClient::name()),
                                   QStringLiteral("threadMeta"), parent));

    for (int i = 0; i < t.entries.size(); ++i) {
        const Entry& entry = t.entries[i];
        if (entry.role == QLatin1String("user")) {
            auto* bubble = label(entry.shown, QStringLiteral("askQuestion"), parent);
            bubble->setTextInteractionFlags(Qt::TextSelectableByMouse);
            m_content->addWidget(bubble);
        } else {
            addAnswer(t, i);
        }
    }
    if (!t.asking.isEmpty()) {
        auto* bubble = label(t.asking, QStringLiteral("askQuestion"), parent);
        bubble->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_content->addWidget(bubble);
        m_content->addWidget(label(stateText(t), QStringLiteral("askBusy"), parent));
    }
    if (!t.notice.isEmpty())
        m_content->addWidget(label(t.notice, QStringLiteral("threadPending"), parent));
    if (!t.error.isEmpty())
        m_content->addWidget(label(t.error, QStringLiteral("askError"), parent));
    if (t.writingNote)
        m_content->addWidget(label(stateText(t), QStringLiteral("askBusy"), parent));
    if (t.hasNote)
        addNoteDraft(t);
    scrollToEnd();
}

void AskPanel::addAnswer(const Thread& t, int index)
{
    const Entry& entry = t.entries[index];
    auto* bubble = new QFrame(m_scroll->widget());
    bubble->setObjectName(QStringLiteral("askAnswer"));
    auto* layout = new QVBoxLayout(bubble);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    auto* body = new WrapText(bubble);
    body->setObjectName(QStringLiteral("askBody"));
    body->setRichText(entry.text, {}, false);
    layout->addWidget(body);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    auto* copy = button(tr("Copy"), QStringLiteral("threadAction"), bubble);
    auto* leave = button(entry.left ? (t.page < 0 ? tr("Added to the summary") : tr("Left as a comment"))
                         : t.page < 0 ? tr("Add to the paper's summary")
                                      : tr("Leave as comment"),
                         QStringLiteral("threadAction"), bubble);
    leave->setEnabled(!entry.left);
    leave->setToolTip(t.page < 0 ? tr("Add this answer to the paper's summary, which the group sees in the library, "
                                      "marked as written by AI")
                                 : tr("Leave this answer as a comment on the passage, marked as written by AI"));
    actions->addWidget(copy);
    actions->addWidget(leave);
    actions->addStretch();
    layout->addLayout(actions);
    m_content->addWidget(bubble);

    const QString asked = index > 0 ? t.entries[index - 1].shown : QString();
    connect(copy, &QPushButton::clicked, this, [this, text = entry.text] {
        QApplication::clipboard()->setText(text);
        m_pane->showToast(tr("Answer copied"));
    });
    connect(leave, &QPushButton::clicked, this, [this, id = t.id, index, asked] {
        Thread* t = thread(id);
        if (!t || index >= t->entries.size())
            return;
        const QString comment = leaveComment(*t, t->entries[index].text, asked);
        if (comment.isEmpty())
            return;
        t->entries[index].left = true;
        t->entries[index].comment = comment;
        changed(id);
    });
}

void AskPanel::addNoteDraft(const Thread& t)
{
    auto* note = new QFrame(m_scroll->widget());
    note->setObjectName(QStringLiteral("askNote"));
    auto* layout = new QVBoxLayout(note);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(8);
    layout->addWidget(label(t.page < 0 ? tr("For the paper's summary") : tr("Comment on the passage"),
                            QStringLiteral("askTitle"), note));
    layout->addWidget(label(tr("Marked as written by AI. Edit it as you like first."), QStringLiteral("threadMeta"), note));
    auto* edit = new QPlainTextEdit(t.note, note);
    edit->setObjectName(QStringLiteral("threadEditor"));
    edit->setMinimumHeight(170);
    layout->addWidget(edit);
    auto* row = new QHBoxLayout;
    auto* discard = button(tr("Discard"), QStringLiteral("threadAction"), note);
    auto* leave = button(t.page < 0 ? tr("Add to the summary") : tr("Leave comment"), QStringLiteral("askCta"), note);
    row->addWidget(discard);
    row->addStretch();
    row->addWidget(leave);
    layout->addLayout(row);
    m_content->addWidget(note);

    const QString id = t.id;
    connect(edit, &QPlainTextEdit::textChanged, this, [this, id, edit] {
        if (Thread* t = thread(id))
            t->note = edit->toPlainText();
    });
    connect(discard, &QPushButton::clicked, this, [this, id] {
        if (Thread* t = thread(id)) {
            t->hasNote = false;
            t->note.clear();
            changed(id);
        }
    });
    connect(leave, &QPushButton::clicked, this, [this, id, edit] {
        Thread* t = thread(id);
        const QString body = edit->toPlainText().trimmed();
        if (!t || body.isEmpty() || leaveComment(*t, body, {}).isEmpty())
            return;
        t->hasNote = false;
        t->note.clear();
        changed(id);
    });
    QTimer::singleShot(0, edit, [edit] { edit->setFocus(); });
}

QImage AskPanel::areaImage() const
{
    PageView* view = m_pane->view();
    if (!view->selectionIsArea() || view->selectionShapes().isEmpty())
        return {};
    return view->renderArea(view->selectionPage(), view->selectionShapes().first().boundingRect(), 1400);
}

void AskPanel::explain(const QString& selection, int page, const QList<QPolygonF>& shapes, const QImage& image)
{
    m_pane->showSurface(this);
    if ((selection.trimmed().isEmpty() && image.isNull()) || AiClient::needsSignIn() || AiClient::needsKey())
        return;
    QString context;
    if (QPdfDocument* doc = m_pane->document(); doc && page >= 0 && page < doc->pageCount())
        context = doc->getAllText(page).text().left(20'000);
    const QString id = newThread(page, shapes, selection, image);
    open(id);
    const Thread& t = *thread(id);
    const QString text = passage(t).left(6000);
    const QStringList files = images(t);
    send(id, image.isNull() ? tr("Explain this passage") : tr("Explain this area"),
         QStringLiteral("Explain this passage: “%1”").arg(text), {},
         [id, text, context, files](auto done, auto failed) {
             AiClient::instance()->explain(id, text, context, done, failed, files);
         });
}

void AskPanel::askAbout(const QString& selection, int page, const QList<QPolygonF>& shapes, const QImage& image)
{
    m_pane->showSurface(this);
    if (selection.trimmed().isEmpty() && image.isNull())
        return;
    open(newThread(page, shapes, selection, image));
    m_input->setFocus();
}

void AskPanel::ask(const QString& question)
{
    Thread* t = thread(m_open);
    if (!t || question.isEmpty() || AiClient::needsSignIn() || AiClient::needsKey() || t->busy())
        return;
    m_input->clear();
    t->draft.clear();
    const QString id = t->id;
    QList<AiClient::Turn> sent = turns(*t);
    sent.append({QStringLiteral("user"), question});

    if (t->page >= 0) {
        QString around;
        if (QPdfDocument* doc = m_pane->document(); doc && t->page < doc->pageCount())
            around = doc->getAllText(t->page).text().left(20'000);
        send(id, question, question, question,
             [id, sent, around, quote = passage(*t), files = images(*t)](auto done, auto failed) {
                 AiClient::instance()->chat(id, sent, around, quote, done, failed, files);
             });
        return;
    }
    QPointer<AskPanel> self(this);
    send(id, question, question, question, [self, id, sent](auto done, auto failed) {
        self->withPaperText([id, sent, done, failed](const QString& text) {
            if (text.trimmed().isEmpty()) {
                failed(tr("This PDF has no text to read. Select a passage on a page that has text instead."));
                return;
            }
            AiClient::instance()->chat(id, sent, text, {}, done, failed);
        });
    });
}

void AskPanel::send(const QString& id, const QString& shown, const QString& question, const QString& retry,
                    std::function<void(AiClient::Done, AiClient::Failed)> request)
{
    Thread* t = thread(id);
    if (!t)
        return;
    t->asking = shown;
    t->error.clear();
    changed(id);
    QPointer<AskPanel> self(this);
    request(
        [self, id, shown, question](const QString& answer) {
            Thread* t = self ? self->thread(id) : nullptr;
            if (!t)
                return;
            t->asking.clear();
            t->entries.append({QStringLiteral("user"), question, shown});
            t->entries.append({QStringLiteral("model"), answer, {}});
            if (self->m_open != id || !self->m_pane->surfaceVisible(self))
                self->m_pane->showToast(t->page < 0 ? tr("%1 answered about the paper").arg(AiClient::name())
                                                    : tr("%1 answered about page %2").arg(AiClient::name()).arg(t->page + 1));
            self->changed(id);
        },
        [self, id, retry](const QString& message) {
            Thread* t = self ? self->thread(id) : nullptr;
            if (!t)
                return;
            t->asking.clear();
            t->error = message;
            if (t->draft.isEmpty() && !retry.isEmpty()) {
                t->draft = retry;
                if (self->m_open == id && self->m_input->toPlainText().isEmpty())
                    self->m_input->setPlainText(retry);
            }
            self->changed(id);
        });
}

QList<AiClient::Turn> AskPanel::turns(const Thread& thread) const
{
    qsizetype start = qMax<qsizetype>(0, thread.entries.size() - kTurnsSent);
    if (start < thread.entries.size() && thread.entries[start].role != QLatin1String("user"))
        ++start;
    QList<AiClient::Turn> turns;
    for (qsizetype i = start; i < thread.entries.size(); ++i)
        turns.append({thread.entries[i].role, thread.entries[i].text.left(20'000)});
    return turns;
}

void AskPanel::withPaperText(std::function<void(const QString&)> then)
{
    if (!m_paperText.isEmpty()) {
        then(m_paperText);
        return;
    }
    const int limit = AiClient::paperLimit();
    const QString hash = m_db->textHash(m_pane->filePath()).first;
    const QStringList indexed = hash.isEmpty() ? QStringList() : m_db->pageText(hash);
    if (!indexed.isEmpty()) {
        m_paperText = joinPages(indexed, limit);
        then(m_paperText);
        return;
    }
    QtConcurrent::run(&TextIndexer::readPages, m_pane->filePath())
        .then(this, [this, then, limit](const QStringList& pages) {
            m_paperText = joinPages(pages, limit);
            then(m_paperText);
        });
}

void AskPanel::writeNote()
{
    Thread* t = thread(m_open);
    if (!t || t->busy() || t->entries.isEmpty())
        return;
    t->writingNote = true;
    t->error.clear();
    const QString id = t->id;
    changed(id);
    QPointer<AskPanel> self(this);
    AiClient::instance()->note(
        id, turns(*t), t->quote,
        [self, id](const QString& text) {
            Thread* t = self ? self->thread(id) : nullptr;
            if (!t)
                return;
            t->writingNote = false;
            t->note = text;
            t->hasNote = true;
            self->changed(id);
        },
        [self, id](const QString& message) {
            Thread* t = self ? self->thread(id) : nullptr;
            if (!t)
                return;
            t->writingNote = false;
            t->error = message;
            self->changed(id);
        });
}

QString AskPanel::leaveComment(const Thread& thread, const QString& text, const QString& asked)
{
    Annotation note;
    note.fileUuid = m_uuid;
    note.ai = true;
    note.body = (asked.isEmpty() ? text : tr("**Asked:** %1").arg(asked) + QStringLiteral("\n\n") + text).left(19'000);
    if (thread.page >= 0 && !thread.shapes.isEmpty()) {
        note.kind = thread.image.isNull() ? QStringLiteral("highlight") : QStringLiteral("area");
        note.page = thread.page;
        note.geometry = thread.shapes;
        note.quote = thread.quote;
        note.color = m_pane->markColor().name();
    }
    const QString id = m_store->create(note);
    if (id.isEmpty())
        return {};
    const QString undo = QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText);
    if (note.isAnchored()) {
        // Open it beside the passage, where the group will find it.
        QTimer::singleShot(0, m_pane->view(), [view = m_pane->view(), id] { emit view->markActivated(id); });
        m_pane->showToast(tr("Left as a comment on the passage. %1 takes it back.").arg(undo));
    } else {
        m_pane->showToast(tr("Added to the paper's summary. %1 takes it back.").arg(undo));
    }
    return id;
}

void AskPanel::scrollToEnd()
{
    QTimer::singleShot(0, this, [this] { m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum()); });
}

bool AskPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
            && !key->modifiers().testFlag(Qt::ShiftModifier)) {
            ask(m_input->toPlainText().trimmed());
            return true;
        }
    }
    if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease)
        && watched->property("thread").isValid() && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
        if (event->type() == QEvent::MouseButtonRelease)
            open(watched->property("thread").toString());
        return true;
    }
    return QWidget::eventFilter(watched, event);
}
