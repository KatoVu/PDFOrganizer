#include "askpanel.h"

#include "api/apiclient.h"
#include "controllers/annotationstore.h"
#include "controllers/textindexer.h"
#include "database/databasemanager.h"
#include "views/readerpane.h"

#include <QApplication>
#include <QClipboard>
#include <QFrame>
#include <QJsonObject>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {

constexpr int kPaperChars = 380'000;
constexpr int kTurnsSent = 20;

QString clip(const QString& text, int length)
{
    const QString flat = text.simplified();
    return flat.size() > length ? flat.left(length).trimmed() + QStringLiteral("…") : flat;
}

QString joinPages(const QStringList& pages)
{
    QString text;
    for (int i = 0; i < pages.size() && text.size() < kPaperChars; ++i) {
        if (!pages[i].trimmed().isEmpty())
            text += QStringLiteral("[Page %1]\n%2\n\n").arg(i + 1).arg(pages[i]);
    }
    return text.left(kPaperChars);
}

QPushButton* actionButton(const QString& text, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(QStringLiteral("threadAction"));
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QLabel* heading(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("askHeading"));
    return label;
}

}

AskPanel::AskPanel(ReaderPane* pane, AnnotationStore* store, ApiClient* api, DatabaseManager* db,
                   const QString& fileUuid)
    : m_pane(pane)
    , m_store(store)
    , m_api(api)
    , m_db(db)
    , m_uuid(fileUuid)
{
    setObjectName(QStringLiteral("askPanel"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_notice = new QLabel(this);
    m_notice->setObjectName(QStringLiteral("askNotice"));
    m_notice->setWordWrap(true);
    m_notice->setContentsMargins(12, 12, 12, 4);
    m_notice->hide();
    root->addWidget(m_notice);

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName(QStringLiteral("threadScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("threadList"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(8);

    auto* summaryHead = new QHBoxLayout;
    summaryHead->addWidget(heading(tr("Summary"), content));
    m_summaryScope = new QLabel(content);
    m_summaryScope->setObjectName(QStringLiteral("threadMeta"));
    summaryHead->addWidget(m_summaryScope);
    summaryHead->addStretch();
    m_summaryButton = actionButton(tr("Summarize"), content);
    summaryHead->addWidget(m_summaryButton);
    layout->addLayout(summaryHead);
    m_summary = new QLabel(content);
    m_summary->setObjectName(QStringLiteral("askBody"));
    m_summary->setWordWrap(true);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    layout->addWidget(m_summary);
    m_summaryError = new QLabel(content);
    m_summaryError->setObjectName(QStringLiteral("askError"));
    m_summaryError->setWordWrap(true);
    m_summaryError->hide();
    layout->addWidget(m_summaryError);
    m_summaryOffer = new QVBoxLayout;
    m_summaryOffer->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(m_summaryOffer);

    auto* divider = new QFrame(content);
    divider->setObjectName(QStringLiteral("askDivider"));
    divider->setFixedHeight(1);
    layout->addSpacing(4);
    layout->addWidget(divider);
    layout->addSpacing(4);

    auto* questionsHead = new QHBoxLayout;
    questionsHead->addWidget(heading(tr("Questions"), content));
    auto* privateNote = new QLabel(tr("only you see these"), content);
    privateNote->setObjectName(QStringLiteral("threadMeta"));
    privateNote->setToolTip(tr("Questions and answers stay on this computer. To answer them, "
                               "the paper's text is sent to the server's AI."));
    questionsHead->addWidget(privateNote);
    questionsHead->addStretch();
    m_clearButton = actionButton(tr("Clear"), content);
    m_clearButton->setToolTip(tr("Forget this conversation"));
    questionsHead->addWidget(m_clearButton);
    layout->addLayout(questionsHead);
    m_emptyHint = new QLabel(tr("Select a passage and choose Explain or Ask. Only that passage and its page "
                                "are sent. Or ask anything about the whole paper below."),
                             content);
    m_emptyHint->setObjectName(QStringLiteral("threadMeta"));
    m_emptyHint->setWordWrap(true);
    layout->addWidget(m_emptyHint);
    m_conversation = new QVBoxLayout;
    m_conversation->setSpacing(8);
    layout->addLayout(m_conversation);
    layout->addStretch();
    m_scroll->setWidget(content);
    root->addWidget(m_scroll, 1);

    auto* composer = new QFrame(this);
    m_composer = composer;
    composer->setObjectName(QStringLiteral("askComposer"));
    auto* composerLayout = new QVBoxLayout(composer);
    composerLayout->setContentsMargins(10, 8, 10, 10);
    composerLayout->setSpacing(6);
    m_focusChip = new QFrame(composer);
    m_focusChip->setObjectName(QStringLiteral("askFocus"));
    auto* chipLayout = new QHBoxLayout(m_focusChip);
    chipLayout->setContentsMargins(8, 4, 2, 4);
    chipLayout->setSpacing(4);
    m_focusQuote = new QLabel(m_focusChip);
    m_focusQuote->setObjectName(QStringLiteral("askFocusQuote"));
    m_focusQuote->setWordWrap(true);
    chipLayout->addWidget(m_focusQuote, 1);
    auto* unfocus = new QPushButton(QStringLiteral("×"), m_focusChip);
    unfocus->setObjectName(QStringLiteral("threadAction"));
    unfocus->setToolTip(tr("Ask about the whole paper instead"));
    unfocus->setCursor(Qt::PointingHandCursor);
    chipLayout->addWidget(unfocus, 0, Qt::AlignTop);
    connect(unfocus, &QPushButton::clicked, this, &AskPanel::clearFocus);
    m_focusChip->hide();
    composerLayout->addWidget(m_focusChip);
    m_input = new QPlainTextEdit(composer);
    m_input->setObjectName(QStringLiteral("threadEditor"));
    m_input->setPlaceholderText(tr("Ask about this paper…"));
    m_input->setTabChangesFocus(true);
    m_input->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_input->setFixedHeight(60);
    m_input->installEventFilter(this);
    auto* row = new QHBoxLayout;
    auto* hint = new QLabel(tr("Enter to ask, Shift+Enter for a new line"), composer);
    hint->setObjectName(QStringLiteral("threadMeta"));
    m_askButton = new QPushButton(tr("Ask"), composer);
    m_askButton->setObjectName(QStringLiteral("threadPost"));
    m_askButton->setCursor(Qt::PointingHandCursor);
    row->addWidget(hint);
    row->addStretch();
    row->addWidget(m_askButton);
    composerLayout->addWidget(m_input);
    composerLayout->addLayout(row);
    root->addWidget(composer);
    root->addStretch();

    connect(m_summaryButton, &QPushButton::clicked, this, &AskPanel::summarize);
    connect(m_clearButton, &QPushButton::clicked, this, &AskPanel::clearConversation);
    connect(m_askButton, &QPushButton::clicked, this, &AskPanel::ask);
    connect(api, &ApiClient::authenticatedChanged, this, [this] {
        m_configured = -1;
        if (isVisible())
            loadSummary();
        refreshState();
    });

    for (const DatabaseManager::AiLine& line : m_db->aiLines(m_uuid)) {
        if (line.kind == QLatin1String("summary")) {
            showSummary(line.text);
        } else if (line.role == QLatin1String("user")) {
            m_turns.append({line.role, line.text});
            addQuestion(line.text);
        } else {
            m_turns.append({line.role, line.text});
            addAnswer(line.text, {}, false);
        }
    }
    if (m_summary->text().isEmpty())
        showSummary({});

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

bool AskPanel::available() const
{
    return m_api->isAuthenticated() && m_configured != 0;
}

bool AskPanel::shared() const
{
    return m_store->targetFor(m_uuid).isValid();
}

void AskPanel::refreshState()
{
    QString notice;
    if (!m_api->isAuthenticated())
        notice = tr("Sign in to ask about this paper. AI help runs on your PDF Organizer server.");
    else if (m_configured == 0)
        notice = tr("AI help is off on this server. Whoever runs it can turn it on with a Gemini API key.");
    m_notice->setText(notice);
    m_notice->setVisible(!notice.isEmpty());
    m_summaryScope->setText(shared() ? tr("shared with the group") : tr("kept on this computer"));

    const bool ready = notice.isEmpty() && !m_busy;
    m_composer->setVisible(notice.isEmpty());
    m_emptyHint->setVisible(notice.isEmpty() && m_turns.isEmpty() && m_conversation->isEmpty());
    m_clearButton->setVisible(!m_conversation->isEmpty());
    const bool placeholder = m_summary->property("placeholder").toBool();
    m_scroll->setVisible(notice.isEmpty() || !placeholder || !m_conversation->isEmpty());
    m_summary->setVisible(!placeholder || notice.isEmpty());
    m_askButton->setEnabled(ready);
    m_summaryButton->setEnabled(ready);
    m_summaryButton->setVisible(notice.isEmpty());
}

void AskPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (!m_loaded) {
        m_loaded = true;
        loadSummary();
    }
}

void AskPanel::loadSummary()
{
    if (!m_api->isAuthenticated())
        return;
    if (m_configured < 0) {
        QPointer<AskPanel> self(this);
        m_api->aiStatus(
            [self](bool configured) {
                if (!self)
                    return;
                self->m_configured = configured ? 1 : 0;
                self->refreshState();
            },
            [](const ApiError&) {});
    }
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    if (!target.isValid())
        return;
    QPointer<AskPanel> self(this);
    m_api->aiSummary(
        target.groupId, target.remoteFileId,
        [self](const ApiAiAnswer& answer) {
            if (!self)
                return;
            self->showSummary(answer.text);
            self->m_db->clearAiLines(self->m_uuid, QStringLiteral("summary"));
            self->m_db->addAiLine(self->m_uuid, {QStringLiteral("summary"), QStringLiteral("model"), answer.text, {}});
        },
        [](const ApiError&) {});
}

void AskPanel::showSummary(const QString& text)
{
    if (text.isEmpty()) {
        m_summary->setTextFormat(Qt::PlainText);
        m_summary->setText(shared() ? tr("No summary yet. One summary is written for the whole group, "
                                         "from this paper's text.")
                                    : tr("No summary yet. It is written from this paper's text."));
        m_summary->setProperty("placeholder", true);
        m_summaryButton->setText(tr("Summarize"));
    } else {
        m_summary->setTextFormat(Qt::MarkdownText);
        m_summary->setText(text);
        m_summary->setProperty("placeholder", false);
        m_summaryButton->setText(tr("Write again"));
    }
    m_summary->style()->unpolish(m_summary);
    m_summary->style()->polish(m_summary);
    refreshState();
}

void AskPanel::summarize()
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    if (!available() || m_busy)
        return;
    const bool refresh = !m_summary->property("placeholder").toBool();
    m_busy = true;
    m_summaryError->hide();
    m_summaryButton->setText(tr("Summarizing…"));
    refreshState();
    QPointer<AskPanel> self(this);
    withPaperText([self, target, refresh](const QString& text) {
        if (!self)
            return;
        if (text.trimmed().isEmpty()) {
            self->m_busy = false;
            self->showSummary({});
            self->m_summary->setText(tr("This PDF has no text to read, so it cannot be summarized."));
            self->refreshState();
            return;
        }
        self->m_api->summarize(
            target.groupId, target.remoteFileId, text, refresh,
            [self](const ApiAiAnswer& answer) {
                if (!self)
                    return;
                self->m_busy = false;
                self->showSummary(answer.text);
                self->m_db->clearAiLines(self->m_uuid, QStringLiteral("summary"));
                self->m_db->addAiLine(self->m_uuid, {QStringLiteral("summary"), QStringLiteral("model"), answer.text, {}});
                while (QLayoutItem* item = self->m_summaryOffer->takeAt(0)) {
                    delete item->widget();
                    delete item;
                }
                self->m_summaryOffer->addWidget(
                    self->offerComment(answer.text, {}, nullptr, self->m_scroll->widget()));
                self->refreshState();
            },
            [self, refresh](const ApiError& error) {
                if (!self)
                    return;
                self->m_busy = false;
                if (error.code == QLatin1String(ApiError::AiNotConfigured))
                    self->m_configured = 0;
                self->m_summaryButton->setText(refresh ? tr("Write again") : tr("Summarize"));
                self->m_summaryError->setText(error.message);
                self->m_summaryError->show();
                self->refreshState();
            });
    });
}

void AskPanel::explain(const QString& selection, int page, const QList<QPolygonF>& shapes)
{
    m_pane->showSurface(this);
    if (selection.trimmed().isEmpty() || !available() || m_busy)
        return;
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    QString context;
    if (QPdfDocument* doc = m_pane->document(); doc && page >= 0 && page < doc->pageCount())
        context = doc->getAllText(page).text().left(20'000);
    const QString passage = selection.left(5000);
    const QString shown = tr("Explain “%1”").arg(clip(passage, 160));
    const QString question = QStringLiteral("Explain this passage: “%1”").arg(passage);
    send(shown, question, {page, shapes, passage},
         [this, target, passage, context](auto onOk, auto onError) {
             m_api->explain(
                 target.groupId, target.remoteFileId, passage, context,
                 [onOk](const ApiAiAnswer& answer) { onOk(answer.text); }, onError);
         });
}

void AskPanel::askAbout(const QString& selection, int page, const QList<QPolygonF>& shapes)
{
    m_pane->showSurface(this);
    if (selection.trimmed().isEmpty())
        return;
    m_focus = {page, shapes, selection.left(5000)};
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

void AskPanel::ask()
{
    const QString question = m_input->toPlainText().trimmed();
    if (question.isEmpty() || !available() || m_busy)
        return;
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    m_input->clear();
    QPointer<AskPanel> self(this);
    const Anchor focus = m_focus;
    if (!focus.quote.isEmpty()) {
        QString around;
        if (QPdfDocument* doc = m_pane->document(); doc && focus.page >= 0 && focus.page < doc->pageCount())
            around = doc->getAllText(focus.page).text().left(20'000);
        const QString shown = QStringLiteral("“%1”\n%2").arg(clip(focus.quote, 90), question);
        QJsonArray messages = recentTurns(m_focusStart);
        messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                    {QStringLiteral("text"), question}});
        Anchor anchor = focus;
        anchor.asked = question;
        send(shown, question, anchor, [self, target, messages, around, focus](auto onOk, auto onError) {
            self->m_api->askPaper(
                target.groupId, target.remoteFileId, messages, around, focus.quote,
                [onOk](const ApiAiAnswer& answer) { onOk(answer.text); }, onError);
        });
        return;
    }
    send(question, question, {-1, {}, {}, question}, [self, target, question](auto onOk, auto onError) {
        self->withPaperText([self, target, question, onOk, onError](const QString& text) {
            if (!self)
                return;
            QJsonArray messages = self->recentTurns();
            messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                        {QStringLiteral("text"), question}});
            self->m_api->askPaper(
                target.groupId, target.remoteFileId, messages, text, {},
                [onOk](const ApiAiAnswer& answer) { onOk(answer.text); }, onError);
        });
    });
}

void AskPanel::send(
    const QString& shown, const QString& question, const Anchor& anchor,
    std::function<void(std::function<void(const QString&)>, std::function<void(const ApiError&)>)> request)
{
    m_busy = true;
    refreshState();
    addQuestion(shown);
    QLabel* pending = addPending();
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
            self->addAnswer(answer, anchor, true);
            self->refreshState();
        },
        [self, waiting, question, anchor](const ApiError& error) {
            if (!self)
                return;
            self->m_busy = false;
            self->failed(waiting, error);
            if (anchor.page < 0 && self->m_input->toPlainText().isEmpty())
                self->m_input->setPlainText(question);
            self->refreshState();
        });
}

QJsonArray AskPanel::recentTurns(qsizetype from) const
{
    QJsonArray messages;
    qsizetype start = qMax<qsizetype>(from, m_turns.size() - kTurnsSent);
    if (start < m_turns.size() && m_turns[start].first != QLatin1String("user"))
        ++start;
    for (qsizetype i = start; i < m_turns.size(); ++i)
        messages.append(QJsonObject{{QStringLiteral("role"), m_turns[i].first},
                                    {QStringLiteral("text"), m_turns[i].second.left(20'000)}});
    return messages;
}

void AskPanel::withPaperText(std::function<void(const QString&)> then)
{
    if (!m_paperText.isEmpty()) {
        then(m_paperText);
        return;
    }
    const QString hash = m_db->textHash(m_pane->filePath()).first;
    const QStringList indexed = hash.isEmpty() ? QStringList() : m_db->pageText(hash);
    if (!indexed.isEmpty()) {
        m_paperText = joinPages(indexed);
        then(m_paperText);
        return;
    }
    QtConcurrent::run(&TextIndexer::readPages, m_pane->filePath())
        .then(this, [this, then](const QStringList& pages) {
            m_paperText = joinPages(pages);
            then(m_paperText);
        });
}

void AskPanel::addQuestion(const QString& text)
{
    m_emptyHint->hide();
    m_clearButton->show();
    auto* bubble = new QLabel(text, m_scroll->widget());
    bubble->setObjectName(QStringLiteral("askQuestion"));
    bubble->setWordWrap(true);
    bubble->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_conversation->addWidget(bubble);
    QTimer::singleShot(0, this, [this] { m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum()); });
}

void AskPanel::addAnswer(const QString& text, const Anchor& anchor, bool fresh)
{
    auto* bubble = new QFrame(m_scroll->widget());
    bubble->setObjectName(QStringLiteral("askAnswer"));
    auto* layout = new QVBoxLayout(bubble);
    layout->setContentsMargins(10, 8, 10, 6);
    layout->setSpacing(4);
    auto* body = new QLabel(bubble);
    body->setObjectName(QStringLiteral("askBody"));
    body->setTextFormat(Qt::MarkdownText);
    body->setText(text);
    body->setWordWrap(true);
    body->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    body->setOpenExternalLinks(true);
    layout->addWidget(body);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    auto* copy = actionButton(tr("Copy"), bubble);
    auto* leave = actionButton(tr("Leave as comment"), bubble);
    leave->setToolTip(shared() ? tr("Post this answer as a comment the group can read, marked as written by AI")
                               : tr("Keep this answer as a comment on the paper, marked as written by AI"));
    actions->addStretch();
    actions->addWidget(copy);
    actions->addWidget(leave);
    layout->addLayout(actions);
    if (fresh) {
        leave->hide();
        layout->addWidget(offerComment(text, anchor, leave, bubble));
    }
    m_conversation->addWidget(bubble);

    connect(copy, &QPushButton::clicked, this, [text] { QApplication::clipboard()->setText(text); });
    connect(leave, &QPushButton::clicked, this, [this, leave, text, anchor] {
        if (leaveComment(text, anchor)) {
            leave->setText(tr("Left as a comment"));
            leave->setEnabled(false);
        }
    });
    QTimer::singleShot(0, this, [this] { m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum()); });
}

QWidget* AskPanel::offerComment(const QString& text, const Anchor& anchor, QPushButton* leave, QWidget* parent)
{
    auto* offer = new QFrame(parent);
    offer->setObjectName(QStringLiteral("askOffer"));
    auto* layout = new QHBoxLayout(offer);
    layout->setContentsMargins(8, 6, 4, 6);
    layout->setSpacing(4);
    auto* question = new QLabel(shared() ? tr("Leave this for the group as a comment?")
                                         : tr("Keep this as a comment on the paper?"),
                                offer);
    question->setObjectName(QStringLiteral("askOfferText"));
    question->setWordWrap(true);
    layout->addWidget(question, 1);
    auto* yes = actionButton(tr("Leave comment"), offer);
    auto* no = actionButton(tr("Not now"), offer);
    layout->addWidget(yes);
    layout->addWidget(no);
    QPointer<QPushButton> later(leave);
    connect(yes, &QPushButton::clicked, this, [this, offer, question, yes, no, later, text, anchor] {
        if (!leaveComment(text, anchor))
            return;
        question->setText(shared() ? tr("Left as a comment for the group.") : tr("Kept as a comment on the paper."));
        yes->hide();
        no->hide();
        if (later) {
            later->setText(tr("Left as a comment"));
            later->setEnabled(false);
            later->show();
        }
        QTimer::singleShot(4000, offer, &QWidget::hide);
    });
    connect(no, &QPushButton::clicked, this, [offer, later] {
        offer->hide();
        if (later)
            later->show();
    });
    return offer;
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
    }
    if (m_store->create(note).isEmpty())
        return false;
    m_pane->showToast(tr("Left as a comment. %1 takes it back.")
                          .arg(QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText)));
    return true;
}

QLabel* AskPanel::addPending()
{
    auto* pending = new QLabel(tr("Reading the paper…"), m_scroll->widget());
    pending->setObjectName(QStringLiteral("threadMeta"));
    m_conversation->addWidget(pending);
    return pending;
}

void AskPanel::failed(QLabel* pending, const ApiError& error)
{
    if (error.code == QLatin1String(ApiError::AiNotConfigured))
        m_configured = 0;
    if (!pending)
        return;
    pending->setObjectName(QStringLiteral("askError"));
    pending->setWordWrap(true);
    pending->setText(error.message);
    pending->style()->unpolish(pending);
    pending->style()->polish(pending);
}

void AskPanel::clearConversation()
{
    m_db->clearAiLines(m_uuid, QStringLiteral("chat"));
    m_turns.clear();
    m_emptyHint->show();
    m_clearButton->hide();
    while (QLayoutItem* item = m_conversation->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

bool AskPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
            && !key->modifiers().testFlag(Qt::ShiftModifier)) {
            ask();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
