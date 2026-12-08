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
#include <QPdfDocument>
#include <QPlainTextEdit>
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
    return label;
}

void restyle(QWidget* widget)
{
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}

}

AskPanel::AskPanel(ReaderPane* pane, AnnotationStore* store, DatabaseManager* db, const QString& fileUuid)
    : m_pane(pane)
    , m_store(store)
    , m_db(db)
    , m_uuid(fileUuid)
    , m_chat(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    setObjectName(QStringLiteral("askPanel"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_setup = new QFrame(this);
    m_setup->setObjectName(QStringLiteral("askSetup"));
    auto* setupLayout = new QVBoxLayout(m_setup);
    setupLayout->setContentsMargins(16, 20, 16, 16);
    setupLayout->setSpacing(10);
    setupLayout->addWidget(label(tr("Sign in to keep asking"), QStringLiteral("askTitle"), m_setup));
    setupLayout->addWidget(label(tr("Gemini, which answers Ask AI from a browser on this computer, wants a Google "
                                    "sign-in before it answers again. Your conversation stays here until you choose "
                                    "to leave a note for the group."),
                                 QStringLiteral("askBody"), m_setup));
    m_signInButton = button(tr("Sign in to Gemini…"), QStringLiteral("askCta"), m_setup);
    setupLayout->addWidget(m_signInButton);
    m_setupText = label({}, QStringLiteral("threadMeta"), m_setup);
    m_setupText->hide();
    setupLayout->addWidget(m_setupText);
    auto* setupButton = button(tr("Browser settings"), QStringLiteral("threadAction"), m_setup);
    setupLayout->addWidget(setupButton, 0, Qt::AlignLeft);
    setupLayout->addStretch();
    root->addWidget(m_setup, 1);
    connect(m_signInButton, &QPushButton::clicked, this, &AskPanel::signIn);
    connect(setupButton, &QPushButton::clicked, this, &AskPanel::setupRequested);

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

    auto* head = new QHBoxLayout;
    m_privacy = label({}, QStringLiteral("threadMeta"), content);
    head->addWidget(m_privacy, 1);
    m_clearButton = button(tr("Clear"), QStringLiteral("threadAction"), content);
    m_clearButton->setToolTip(tr("Forget this conversation"));
    head->addWidget(m_clearButton, 0, Qt::AlignTop);
    layout->addLayout(head);

    m_empty = new QWidget(content);
    auto* emptyLayout = new QVBoxLayout(m_empty);
    emptyLayout->setContentsMargins(0, 10, 0, 0);
    emptyLayout->setSpacing(6);
    emptyLayout->addWidget(label(tr("Ask about this paper"), QStringLiteral("askTitle"), m_empty));
    emptyLayout->addWidget(label(tr("Or select a passage and choose Explain or Ask AI: then only that passage "
                                    "and its page are sent."),
                                 QStringLiteral("threadMeta"), m_empty));
    emptyLayout->addSpacing(4);
    for (const QString& starter : {tr("What problem does this paper solve?"), tr("How does the method work?"),
                                   tr("What are the key results?"), tr("What are the limitations?")}) {
        auto* chip = button(starter, QStringLiteral("askStarter"), m_empty);
        connect(chip, &QPushButton::clicked, this, [this, starter] { ask(starter); });
        emptyLayout->addWidget(chip);
    }
    layout->addWidget(m_empty);

    m_conversation = new QVBoxLayout;
    m_conversation->setSpacing(10);
    layout->addLayout(m_conversation);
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
    m_focusChip = new QFrame(m_composer);
    m_focusChip->setObjectName(QStringLiteral("askFocus"));
    auto* chipLayout = new QHBoxLayout(m_focusChip);
    chipLayout->setContentsMargins(8, 4, 2, 4);
    chipLayout->setSpacing(4);
    m_focusQuote = label({}, QStringLiteral("askFocusQuote"), m_focusChip);
    chipLayout->addWidget(m_focusQuote, 1);
    auto* unfocus = button(QStringLiteral("×"), QStringLiteral("threadAction"), m_focusChip);
    unfocus->setToolTip(tr("Ask about the whole paper instead"));
    chipLayout->addWidget(unfocus, 0, Qt::AlignTop);
    connect(unfocus, &QPushButton::clicked, this, &AskPanel::clearFocus);
    m_focusChip->hide();
    composerLayout->addWidget(m_focusChip);
    m_input = new QPlainTextEdit(m_composer);
    m_input->setObjectName(QStringLiteral("threadEditor"));
    m_input->setPlaceholderText(tr("Ask about this paper…"));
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
    connect(m_clearButton, &QPushButton::clicked, this, &AskPanel::clearConversation);
    connect(m_askButton, &QPushButton::clicked, this, [this] { ask(m_input->toPlainText().trimmed()); });
    connect(AiClient::instance(), &AiClient::settingsChanged, this, &AskPanel::refreshState);
    connect(AiClient::instance(), &AiClient::signedInChanged, this, &AskPanel::refreshState);

    for (const DatabaseManager::AiLine& line : m_db->aiLines(m_uuid)) {
        if (line.kind != QLatin1String("chat"))
            continue;
        m_turns.append({line.role, line.text});
        if (line.role == QLatin1String("user"))
            addQuestion(line.text);
        else
            addAnswer(line.text, {});
    }

    pane->addSurface(this, ReaderPane::SurfaceKind::Side, ReaderStyle::Icon::Sparkle, tr("Ask AI"),
                     QStringLiteral("reader.ask"));
    pane->addPopoverAction(ReaderPane::ExplainSlot, tr("Explain"), [this] {
        PageView* view = m_pane->view();
        explain(view->selectedText(), view->selectionPage(), view->selectionShapes());
        view->clearSelection();
    });
    pane->addPopoverAction(ReaderPane::AskSlot, tr("Ask AI"), [this] {
        PageView* view = m_pane->view();
        askAbout(view->selectedText(), view->selectionPage(), view->selectionShapes());
        view->clearSelection();
    });
    refreshState();
}

AskPanel::~AskPanel()
{
    AiClient::instance()->forget(m_chat);
}

void AskPanel::signIn()
{
    m_signInButton->setEnabled(false);
    m_setupText->setText(tr("A browser window opened. Sign in to Google there; it closes by itself once Gemini "
                            "is ready. The first time can take a few minutes while Playwright is set up."));
    m_setupText->show();
    QPointer<AskPanel> self(this);
    AiClient::instance()->signIn(
        [self](const QString&) {
            if (!self)
                return;
            self->m_setupText->hide();
            self->m_signInButton->setEnabled(true);
            self->refreshState();
        },
        [self](const QString& message) {
            if (!self)
                return;
            self->m_setupText->setText(message);
            self->m_signInButton->setEnabled(true);
        });
}

bool AskPanel::shared() const
{
    return m_store->targetFor(m_uuid).isValid();
}

void AskPanel::refreshState()
{
    const bool ready = !AiClient::needsSignIn();
    m_setup->setVisible(!ready);
    m_scroll->setVisible(ready);
    m_composer->setVisible(ready);
    if (!ready)
        return;

    m_privacy->setText(tr("Asked through Gemini in a browser on this computer. Only you see this conversation."));
    m_privacy->setToolTip(tr("Your questions and the parts of the paper they need go to gemini.google.com under "
                             "your Google account. Nothing goes to the PDF Organizer server or the group unless "
                             "you leave a note."));

    const bool talking = !m_conversation->isEmpty();
    const bool answered = std::any_of(m_turns.cbegin(), m_turns.cend(),
                                      [](const AiClient::Turn& t) { return t.role == QLatin1String("model"); });
    m_empty->setVisible(!talking);
    m_clearButton->setVisible(talking);
    m_noteButton->setText(shared() ? tr("Summarize as a note for the group") : tr("Summarize as a note on this paper"));
    m_noteButton->setToolTip(tr("Sum up what this conversation found out as a note others reading the paper can "
                                "see. You can edit it before it is left."));
    m_noteButton->setVisible(answered && !m_note);
    m_noteButton->setEnabled(!m_busy);
    m_askButton->setEnabled(!m_busy);
}

void AskPanel::explain(const QString& selection, int page, const QList<QPolygonF>& shapes)
{
    m_pane->showSurface(this);
    if (selection.trimmed().isEmpty() || AiClient::needsSignIn() || m_busy)
        return;
    QString context;
    if (QPdfDocument* doc = m_pane->document(); doc && page >= 0 && page < doc->pageCount())
        context = doc->getAllText(page).text().left(20'000);
    const QString passage = selection.left(5000);
    const QString shown = tr("Explain “%1”").arg(clip(passage, 160));
    const QString question = QStringLiteral("Explain this passage: “%1”").arg(passage);
    send(shown, question, {page, shapes, passage, {}}, [chat = m_chat, passage, context](auto done, auto failed) {
        AiClient::instance()->explain(chat, passage, context, done, failed);
    });
}

void AskPanel::askAbout(const QString& selection, int page, const QList<QPolygonF>& shapes)
{
    m_pane->showSurface(this);
    if (selection.trimmed().isEmpty())
        return;
    m_focus = {page, shapes, selection.left(5000), {}};
    m_focusStart = m_turns.size();
    m_focusQuote->setText(tr("About “%1”").arg(clip(selection, 140)));
    m_focusChip->show();
    m_input->setPlaceholderText(tr("Ask about this passage…"));
    m_input->setFocus();
}

void AskPanel::clearFocus()
{
    m_focus = {};
    m_focusChip->hide();
    m_input->setPlaceholderText(tr("Ask about this paper…"));
}

void AskPanel::ask(const QString& question)
{
    if (question.isEmpty() || AiClient::needsSignIn() || m_busy)
        return;
    m_input->clear();
    QPointer<AskPanel> self(this);
    const Anchor focus = m_focus;
    if (!focus.quote.isEmpty()) {
        QString around;
        if (QPdfDocument* doc = m_pane->document(); doc && focus.page >= 0 && focus.page < doc->pageCount())
            around = doc->getAllText(focus.page).text().left(20'000);
        QList<AiClient::Turn> turns = recentTurns(m_focusStart);
        turns.append({QStringLiteral("user"), question});
        Anchor anchor = focus;
        anchor.asked = question;
        send(QStringLiteral("“%1”\n%2").arg(clip(focus.quote, 90), question), question, anchor,
             [chat = m_chat, turns, around, focus](auto done, auto failed) {
                 AiClient::instance()->chat(chat, turns, around, focus.quote, done, failed);
             });
        return;
    }
    send(question, question, {-1, {}, {}, question}, [self, question](auto done, auto failed) {
        self->withPaperText([self, question, done, failed](const QString& text) {
            if (!self)
                return;
            if (text.trimmed().isEmpty()) {
                failed(tr("This PDF has no text to read. Select a passage on a page that has text instead."));
                return;
            }
            QList<AiClient::Turn> turns = self->recentTurns();
            turns.append({QStringLiteral("user"), question});
            AiClient::instance()->chat(self->m_chat, turns, text, {}, done, failed);
        });
    });
}

void AskPanel::send(const QString& shown, const QString& question, const Anchor& anchor,
                    std::function<void(AiClient::Done, AiClient::Failed)> request)
{
    m_busy = true;
    addQuestion(shown);
    QLabel* pending = label(tr("Asking Gemini…"), QStringLiteral("threadMeta"), m_scroll->widget());
    m_conversation->addWidget(pending);
    refreshState();
    QPointer<AskPanel> self(this);
    QPointer<QLabel> waiting(pending);
    request(
        [self, waiting, shown, question, anchor](const QString& answer) {
            if (!self)
                return;
            delete waiting.data();
            self->m_busy = false;
            self->m_turns.append({QStringLiteral("user"), question});
            self->m_turns.append({QStringLiteral("model"), answer});
            self->m_db->addAiLine(self->m_uuid, {QStringLiteral("chat"), QStringLiteral("user"), shown, {}});
            self->m_db->addAiLine(self->m_uuid, {QStringLiteral("chat"), QStringLiteral("model"), answer, {}});
            self->addAnswer(answer, anchor);
            self->refreshState();
        },
        [self, waiting, question, anchor](const QString& message) {
            if (!self)
                return;
            self->m_busy = false;
            if (waiting) {
                waiting->setObjectName(QStringLiteral("askError"));
                waiting->setText(message);
                restyle(waiting);
            }
            if (anchor.page < 0 && self->m_input->toPlainText().isEmpty())
                self->m_input->setPlainText(question);
            self->refreshState();
        });
}

QList<AiClient::Turn> AskPanel::recentTurns(qsizetype from) const
{
    qsizetype start = qMax<qsizetype>(from, m_turns.size() - kTurnsSent);
    if (start < m_turns.size() && m_turns[start].role != QLatin1String("user"))
        ++start;
    QList<AiClient::Turn> turns;
    for (qsizetype i = start; i < m_turns.size(); ++i)
        turns.append({m_turns[i].role, m_turns[i].text.left(20'000)});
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

void AskPanel::addQuestion(const QString& text)
{
    auto* bubble = label(text, QStringLiteral("askQuestion"), m_scroll->widget());
    bubble->setMinimumWidth(1);
    bubble->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_conversation->addWidget(bubble);
    scrollToEnd();
}

void AskPanel::addAnswer(const QString& text, const Anchor& anchor)
{
    auto* bubble = new QFrame(m_scroll->widget());
    bubble->setObjectName(QStringLiteral("askAnswer"));
    auto* layout = new QVBoxLayout(bubble);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    auto* body = new WrapText(bubble);
    body->setObjectName(QStringLiteral("askBody"));
    body->setRichText(text, {}, false);
    layout->addWidget(body);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    auto* copy = button(tr("Copy"), QStringLiteral("threadAction"), bubble);
    auto* leave = button(tr("Leave as comment"), QStringLiteral("threadAction"), bubble);
    leave->setToolTip(shared() ? tr("Post this one answer as a comment the group can read, marked as written by AI")
                               : tr("Keep this one answer as a comment on the paper, marked as written by AI"));
    actions->addWidget(copy);
    actions->addWidget(leave);
    actions->addStretch();
    layout->addLayout(actions);
    m_conversation->addWidget(bubble);

    connect(copy, &QPushButton::clicked, this, [this, text] {
        QApplication::clipboard()->setText(text);
        m_pane->showToast(tr("Answer copied"));
    });
    connect(leave, &QPushButton::clicked, this, [this, leave, text, anchor] {
        if (leaveComment(text, anchor)) {
            leave->setText(tr("Left as a comment"));
            leave->setEnabled(false);
        }
    });
    scrollToEnd();
}

void AskPanel::writeNote()
{
    if (m_busy || m_turns.isEmpty())
        return;
    m_busy = true;
    refreshState();
    m_noteButton->setText(tr("Writing the note…"));
    QPointer<AskPanel> self(this);
    AiClient::instance()->note(
        m_chat, recentTurns(), m_focus.quote,
        [self](const QString& text) {
            if (!self)
                return;
            self->m_busy = false;
            self->showNoteDraft(text);
        },
        [self](const QString& message) {
            if (!self)
                return;
            self->m_busy = false;
            self->refreshState();
            self->m_pane->showToast(message);
        });
}

void AskPanel::showNoteDraft(const QString& text)
{
    dropNote();
    m_note = new QFrame(m_scroll->widget());
    m_note->setObjectName(QStringLiteral("askNote"));
    auto* layout = new QVBoxLayout(m_note);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(8);
    layout->addWidget(label(shared() ? tr("Note for the group") : tr("Note on this paper"), QStringLiteral("askTitle"), m_note));
    layout->addWidget(label(tr("Marked as written by AI. Edit it as you like before leaving it."),
                            QStringLiteral("threadMeta"), m_note));
    auto* edit = new QPlainTextEdit(text, m_note);
    edit->setObjectName(QStringLiteral("threadEditor"));
    edit->setMinimumHeight(170);
    layout->addWidget(edit);
    auto* row = new QHBoxLayout;
    auto* discard = button(tr("Discard"), QStringLiteral("threadAction"), m_note);
    auto* leave = button(shared() ? tr("Leave note for the group") : tr("Leave note"), QStringLiteral("askCta"), m_note);
    row->addWidget(discard);
    row->addStretch();
    row->addWidget(leave);
    layout->addLayout(row);
    m_conversation->addWidget(m_note);

    const Anchor anchor = m_focus;
    connect(discard, &QPushButton::clicked, this, [this] {
        dropNote();
        refreshState();
    });
    connect(leave, &QPushButton::clicked, this, [this, edit, anchor] {
        const QString body = edit->toPlainText().trimmed();
        if (body.isEmpty() || !leaveComment(body, {anchor.page, anchor.shapes, anchor.quote, {}}))
            return;
        dropNote();
        auto* done = label(shared() ? tr("Note left for the group. It is in Comments, marked as written by AI.")
                                    : tr("Note left on the paper. It is in Comments, marked as written by AI."),
                           QStringLiteral("askDone"), m_scroll->widget());
        m_conversation->addWidget(done);
        refreshState();
        scrollToEnd();
    });
    refreshState();
    scrollToEnd();
    edit->setFocus();
}

void AskPanel::dropNote()
{
    if (!m_note)
        return;
    m_note->hide();
    m_note->deleteLater();
    m_note = nullptr;
}

bool AskPanel::leaveComment(const QString& text, const Anchor& anchor)
{
    Annotation note;
    note.fileUuid = m_uuid;
    note.ai = true;
    note.body = (anchor.asked.isEmpty() ? text : tr("**Asked:** %1").arg(anchor.asked) + QStringLiteral("\n\n") + text)
                    .left(19'000);
    if (anchor.page >= 0 && !anchor.shapes.isEmpty()) {
        note.kind = QStringLiteral("highlight");
        note.page = anchor.page;
        note.geometry = anchor.shapes;
        note.quote = anchor.quote;
        note.color = m_pane->markColor().name();
    }
    if (m_store->create(note).isEmpty())
        return false;
    m_pane->showToast(tr("Left as a comment. %1 takes it back.")
                          .arg(QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText)));
    return true;
}

void AskPanel::scrollToEnd()
{
    QTimer::singleShot(0, this, [this] { m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum()); });
}

void AskPanel::clearConversation()
{
    m_db->clearAiLines(m_uuid, QStringLiteral("chat"));
    m_turns.clear();
    AiClient::instance()->forget(m_chat);
    m_chat = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_busy = false;
    m_note = nullptr;
    while (QLayoutItem* item = m_conversation->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    clearFocus();
    refreshState();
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
    return QWidget::eventFilter(watched, event);
}
