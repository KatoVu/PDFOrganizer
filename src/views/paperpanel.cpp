#include "paperpanel.h"

#include "api/apiclient.h"
#include "controllers/annotationstore.h"
#include "database/databasemanager.h"
#include "utils/paperids.h"
#include "views/readerpane.h"
#include "views/wraptext.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

namespace {

QLabel* textLabel(const QString& objectName, QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setObjectName(objectName);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    return label;
}

QPushButton* actionButton(const QString& text, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(QStringLiteral("threadAction"));
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QString bareDoi(QString doi)
{
    static const QRegularExpression prefix(QStringLiteral("^(https?://(dx\\.)?doi\\.org/|doi:\\s*)"),
                                           QRegularExpression::CaseInsensitiveOption);
    return doi.remove(prefix).trimmed();
}

}

PaperPanel::PaperPanel(ReaderPane* pane, AnnotationStore* store, ApiClient* api, DatabaseManager* db,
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
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("threadScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("threadList"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 12, 14, 14);
    layout->setSpacing(6);

    m_notice = textLabel(QStringLiteral("threadMeta"), content);
    m_notice->hide();
    m_title = textLabel(QStringLiteral("paperTitle"), content);
    m_authors = textLabel(QStringLiteral("askBody"), content);
    m_where = textLabel(QStringLiteral("threadMeta"), content);
    m_links = textLabel(QStringLiteral("paperLinks"), content);
    m_links->setTextFormat(Qt::RichText);
    m_links->setOpenExternalLinks(true);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    m_copyReference = actionButton(tr("Copy reference"), content);
    m_copyBibTeX = actionButton(tr("Copy BibTeX"), content);
    m_edit = actionButton(tr("Edit details"), content);
    m_lookUp = actionButton(tr("Look up again"), content);
    m_lookUp->setToolTip(tr("Search OpenAlex and Semantic Scholar for this paper"));
    actions->addWidget(m_copyReference);
    actions->addWidget(m_copyBibTeX);
    actions->addStretch();
    actions->addWidget(m_edit);
    actions->addWidget(m_lookUp);

    m_abstractHeading = new QLabel(tr("Abstract"), content);
    m_abstractHeading->setObjectName(QStringLiteral("askHeading"));
    m_abstract = textLabel(QStringLiteral("askBody"), content);
    m_source = textLabel(QStringLiteral("threadMeta"), content);

    layout->addWidget(m_title);
    layout->addWidget(m_authors);
    layout->addWidget(m_where);
    layout->addWidget(m_links);
    layout->addSpacing(4);
    layout->addLayout(actions);
    layout->addWidget(m_notice);
    layout->addSpacing(8);

    auto* summaryHeading = new QLabel(tr("Summary"), content);
    summaryHeading->setObjectName(QStringLiteral("askHeading"));
    layout->addWidget(summaryHeading);
    m_summaryEmpty = textLabel(QStringLiteral("threadMeta"), content);
    m_summaryEmpty->setText(tr("For anyone who has not read the paper: what it found, its caveats, how it differs "
                               "from papers like it. The group sees it in the library too."));
    layout->addWidget(m_summaryEmpty);
    m_summary = new QVBoxLayout;
    m_summary->setSpacing(8);
    layout->addLayout(m_summary);
    m_summaryEdit = new QPlainTextEdit(content);
    m_summaryEdit->setObjectName(QStringLiteral("threadEditor"));
    m_summaryEdit->setPlaceholderText(tr("Add to the summary… Markdown and $math$ work"));
    m_summaryEdit->setFixedHeight(64);
    layout->addWidget(m_summaryEdit);
    m_summaryAdd = new QPushButton(tr("Add"), content);
    m_summaryAdd->setObjectName(QStringLiteral("threadPost"));
    m_summaryAdd->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_summaryAdd, 0, Qt::AlignRight);
    layout->addSpacing(8);
    layout->addWidget(m_abstractHeading);
    layout->addWidget(m_abstract);
    layout->addSpacing(8);
    layout->addWidget(m_source);
    layout->addStretch();
    scroll->setWidget(content);
    root->addWidget(scroll);

    connect(m_copyReference, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(reference());
        flash(m_copyReference, tr("Copied"));
    });
    connect(m_copyBibTeX, &QPushButton::clicked, this, [this] { copyBibTeX(m_copyBibTeX); });
    connect(m_edit, &QPushButton::clicked, this, &PaperPanel::editDetails);
    connect(m_lookUp, &QPushButton::clicked, this, &PaperPanel::lookUp);
    connect(m_summaryAdd, &QPushButton::clicked, this, &PaperPanel::addToSummary);
    connect(m_store, &AnnotationStore::changed, this, [this](const QString& uuid) {
        if (uuid == m_uuid)
            refreshSummary();
    });
    refreshSummary();
    connect(api, &ApiClient::authenticatedChanged, this, [this] {
        if (m_loaded)
            load();
        refreshState();
    });

    const ApiPaper cached = ApiPaper::fromJson(m_db->paperCache(m_uuid));
    if (cached.isValid())
        display(cached);
    else
        notFound();
    m_status.clear();

    pane->addSurface(this, ReaderPane::SurfaceKind::Popover, ReaderStyle::Icon::Info, tr("Paper details"),
                     QStringLiteral("reader.paper"));
    pane->addPopoverAction(ReaderPane::CiteSlot, tr("Cite"), [this] { cite(); });
    buildCiteCard();
    refreshState();
}

void PaperPanel::refreshSummary()
{
    while (QLayoutItem* item = m_summary->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    int shown = 0;
    for (const Annotation& a : m_store->forFile(m_uuid)) {
        if (a.isReply() || a.isAnchored() || a.body.isEmpty())
            continue;
        auto* entry = new QWidget(m_summaryEdit->parentWidget());
        auto* layout = new QVBoxLayout(entry);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);
        auto* body = new WrapText(entry);
        body->setObjectName(QStringLiteral("askBody"));
        body->setRichText(a.body, {}, !a.ai);
        layout->addWidget(body);
        QString by = a.authorName.isEmpty() ? tr("You") : a.authorName;
        if (a.ai)
            by += tr(" · written by AI");
        QLabel* meta = textLabel(QStringLiteral("threadMeta"), entry);
        meta->setText(by);
        layout->addWidget(meta);
        m_summary->addWidget(entry);
        ++shown;
    }
    m_summaryEmpty->setVisible(shown == 0);
}

void PaperPanel::addToSummary()
{
    const QString body = m_summaryEdit->toPlainText().trimmed();
    if (body.isEmpty())
        return;
    Annotation note;
    note.fileUuid = m_uuid;
    note.body = body.left(19'000);
    if (m_store->create(note).isEmpty())
        return;
    m_summaryEdit->clear();
}

void PaperPanel::buildCiteCard()
{
    m_cite = new QFrame(m_pane->overlayHost());
    m_cite->setObjectName(QStringLiteral("threadPopup"));
    m_cite->hide();
    auto* layout = new QVBoxLayout(m_cite);
    layout->setContentsMargins(14, 8, 8, 12);
    layout->setSpacing(8);
    auto* head = new QHBoxLayout;
    auto* title = new QLabel(tr("Citation copied"), m_cite);
    title->setObjectName(QStringLiteral("threadPopupTitle"));
    head->addWidget(title, 1);
    auto* close = new QPushButton(QStringLiteral("×"), m_cite);
    close->setObjectName(QStringLiteral("threadAction"));
    close->setCursor(Qt::PointingHandCursor);
    close->setToolTip(tr("Close"));
    head->addWidget(close);
    layout->addLayout(head);
    m_citeText = textLabel(QStringLiteral("threadQuote"), m_cite);
    m_citeText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_citeText);

    auto* hintLayout = new QHBoxLayout;
    m_citeHint = textLabel(QStringLiteral("threadPending"), m_cite);
    m_citeHint->setText(tr("This paper's authors and year are not known yet, so it is cited by its title."));
    m_citeDetails = actionButton(tr("Add details"), m_cite);
    hintLayout->addWidget(m_citeHint, 1);
    hintLayout->addWidget(m_citeDetails, 0, Qt::AlignVCenter);
    layout->addLayout(hintLayout);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(2);
    auto* reference = actionButton(tr("Copy reference"), m_cite);
    reference->setToolTip(tr("Authors (year). Title. Venue. DOI, for a reference list"));
    m_citeBibTeX = actionButton(tr("Copy BibTeX"), m_cite);
    actions->addWidget(reference);
    actions->addWidget(m_citeBibTeX);
    actions->addStretch();
    layout->addLayout(actions);

    connect(close, &QPushButton::clicked, this, &PaperPanel::closeCite);
    connect(m_citeDetails, &QPushButton::clicked, this, [this] {
        closeCite();
        m_pane->showSurface(this);
    });
    connect(reference, &QPushButton::clicked, this, [this, reference] {
        QApplication::clipboard()->setText(PaperPanel::reference());
        flash(reference, tr("Copied"));
    });
    connect(m_citeBibTeX, &QPushButton::clicked, this, [this] { copyBibTeX(m_citeBibTeX); });
    m_pane->addEscapeHandler([this] {
        if (m_cite->isHidden())
            return false;
        closeCite();
        return true;
    });
    m_pane->view()->viewport()->installEventFilter(this);
    connect(m_pane->view()->verticalScrollBar(), &QScrollBar::valueChanged, this, &PaperPanel::closeCite);
}

void PaperPanel::closeCite()
{
    m_cite->hide();
}

bool PaperPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonPress && watched == m_pane->view()->viewport())
        closeCite();
    return QWidget::eventFilter(watched, event);
}

void PaperPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (!m_loaded) {
        m_loaded = true;
        load();
    }
}

void PaperPanel::load()
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    if (!m_api->isAuthenticated() || !target.isValid())
        return;
    QPointer<PaperPanel> self(this);
    m_api->paper(
        target.groupId, target.remoteFileId,
        [self](const ApiPaper& paper) {
            if (self)
                self->display(paper);
        },
        [self](const ApiError& error) {
            if (self && error.httpStatus == 404)
                self->lookUp();
        });
}

void PaperPanel::lookUp()
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    QPdfDocument* doc = m_pane->document();
    if (m_busy || !m_api->isAuthenticated() || !target.isValid() || !doc)
        return;
    QString firstPages;
    for (int page = 0; page < qMin(2, doc->pageCount()); ++page)
        firstPages += doc->getAllText(page).text() + QLatin1Char('\n');
    PaperIds ids = findPaperIds(firstPages);
    if (ids.isEmpty())
        ids = findPaperIds(doc->metaData(QPdfDocument::MetaDataField::Subject).toString());
    QString title;
    if (ids.isEmpty()) {
        title = doc->metaData(QPdfDocument::MetaDataField::Title).toString().simplified();
        if (title.size() < 8 || title.size() > 500) {
            notFound();
            return;
        }
    }

    m_busy = true;
    m_status = tr("Looking this paper up…");
    refreshState();
    QPointer<PaperPanel> self(this);
    m_api->resolvePaper(
        target.groupId, target.remoteFileId, ids.doi, ids.arxivId, title,
        [self](const ApiPaper& paper) {
            if (!self)
                return;
            self->m_busy = false;
            self->display(paper);
        },
        [self](const ApiError& error) {
            if (!self)
                return;
            self->m_busy = false;
            if (error.httpStatus == 404) {
                self->notFound();
            } else {
                self->m_status = error.message;
                self->refreshState();
            }
        });
}

void PaperPanel::display(const ApiPaper& paper)
{
    m_paper = paper;
    m_status.clear();
    m_db->setPaperCache(m_uuid, paper.toJson());

    m_title->setText(paper.title);
    m_authors->setText(paper.authors.join(QStringLiteral(", ")));
    m_authors->setVisible(!paper.authors.isEmpty());
    QStringList where;
    if (!paper.venue.isEmpty())
        where << paper.venue;
    if (paper.year > 0)
        where << QString::number(paper.year);
    if (paper.citedByCount > 0)
        where << tr("cited %Ln times", nullptr, paper.citedByCount);
    m_where->setText(where.join(QStringLiteral(" · ")));
    m_where->setVisible(!where.isEmpty());

    QStringList links;
    if (!paper.doi.isEmpty())
        links << QStringLiteral("<a style=\"color:#8fb4ff; text-decoration:none\" href=\"https://doi.org/%1\">doi:%2</a>")
                     .arg(QString::fromUtf8(QUrl::toPercentEncoding(paper.doi, "/")), paper.doi.toHtmlEscaped());
    if (!paper.arxivId.isEmpty())
        links << QStringLiteral("<a style=\"color:#8fb4ff; text-decoration:none\" href=\"https://arxiv.org/abs/%1\">arXiv:%1</a>").arg(paper.arxivId.toHtmlEscaped());
    if (links.isEmpty() && paper.url.startsWith(QLatin1String("http")))
        links << QStringLiteral("<a style=\"color:#8fb4ff; text-decoration:none\" href=\"%1\">%2</a>").arg(paper.url.toHtmlEscaped(), tr("Publisher page"));
    m_links->setText(links.join(QStringLiteral("&nbsp;&nbsp;·&nbsp;&nbsp;")));
    m_links->setVisible(!links.isEmpty());

    m_abstract->setText(paper.abstract);
    m_abstract->setVisible(!paper.abstract.isEmpty());
    m_abstractHeading->setVisible(!paper.abstract.isEmpty());

    if (paper.edited)
        m_source->setText(tr("Details entered by hand in this group."));
    else if (paper.source == QLatin1String("openalex"))
        m_source->setText(tr("Details from OpenAlex, shared with the group."));
    else if (paper.source == QLatin1String("semanticscholar"))
        m_source->setText(tr("Details from Semantic Scholar, shared with the group."));
    else
        m_source->clear();
    refreshState();
}

void PaperPanel::notFound()
{
    m_paper = {};
    m_title->setText(m_pane->title());
    m_authors->hide();
    m_where->hide();
    m_links->hide();
    m_abstract->hide();
    m_abstractHeading->hide();
    m_source->clear();
    m_status = tr("OpenAlex and Semantic Scholar don't know this paper, or it doesn't print "
                  "a DOI or arXiv id. Enter its details and Cite and exports will use them.");
    refreshState();
}

void PaperPanel::refreshState()
{
    const bool online = m_api->isAuthenticated() && m_store->targetFor(m_uuid).isValid();
    QString notice = m_status;
    if (!online && !m_paper.isValid())
        notice = m_api->isAuthenticated() ? tr("Add this paper to a group to look up its details.")
                                          : tr("Sign in to look up this paper's details.");
    m_notice->setText(notice);
    m_notice->setVisible(!notice.isEmpty());
    m_copyReference->setVisible(m_paper.isValid());
    m_copyReference->setEnabled(!m_busy);
    m_copyBibTeX->setVisible(online);
    m_copyBibTeX->setEnabled(!m_busy);
    m_edit->setVisible(online);
    m_edit->setEnabled(!m_busy);
    m_lookUp->setVisible(online && !m_paper.edited);
    m_lookUp->setEnabled(!m_busy);
}

QString PaperPanel::shortCitation() const
{
    return m_paper.isValid() ? m_paper.shortCitation() : m_pane->title();
}

QString PaperPanel::reference() const
{
    if (!m_paper.isValid())
        return m_pane->title();
    QStringList authors = m_paper.authors.mid(0, 3);
    if (m_paper.authors.size() > 3)
        authors << QStringLiteral("et al.");
    QString text = authors.join(QStringLiteral(", "));
    if (m_paper.year > 0)
        text += QStringLiteral(" (%1)").arg(m_paper.year);
    text += (text.isEmpty() ? QString() : QStringLiteral(". ")) + m_paper.title;
    if (!text.endsWith(QLatin1Char('.')) && !text.endsWith(QLatin1Char('?')))
        text += QLatin1Char('.');
    if (!m_paper.venue.isEmpty())
        text += QLatin1Char(' ') + m_paper.venue + QLatin1Char('.');
    if (!m_paper.doi.isEmpty())
        text += QStringLiteral(" https://doi.org/") + m_paper.doi;
    else if (!m_paper.arxivId.isEmpty())
        text += QStringLiteral(" arXiv:") + m_paper.arxivId;
    return text;
}

void PaperPanel::cite()
{
    PageView* view = m_pane->view();
    const QString quote = view->selectedText().simplified();
    const int page = view->selectionPage();
    const QRect at = view->shapesRect(page, view->selectionShapes());
    view->clearSelection();
    if (quote.isEmpty())
        return;
    QString where = shortCitation();
    if (page >= 0)
        where += QStringLiteral(", p. %1").arg(page + 1);
    const QString citation = QStringLiteral("“%1” (%2)").arg(quote, where);
    QApplication::clipboard()->setText(citation);

    m_citeText->setText(citation.size() > 400 ? citation.left(300) + QStringLiteral("… (") + where + QLatin1Char(')')
                                              : citation);
    m_citeHint->setVisible(!m_paper.isValid());
    m_citeDetails->setVisible(!m_paper.isValid());
    m_citeBibTeX->setVisible(m_store->targetFor(m_uuid).isValid() && m_paper.isValid());
    QWidget* host = m_pane->overlayHost();
    const int width = qMin(380, host->width() - 24);
    m_cite->setFixedWidth(width);
    m_cite->adjustSize();
    const QRect anchor(view->viewport()->mapTo(host, at.topLeft()), at.size());
    const int below = anchor.bottom() + 10;
    const int y = below + m_cite->height() <= host->height() - 12 ? below : anchor.top() - 10 - m_cite->height();
    m_cite->move(qBound(12, anchor.center().x() - width / 2, host->width() - width - 12),
                 qBound(12, y, qMax(12, host->height() - m_cite->height() - 12)));
    m_cite->show();
    m_cite->raise();
}

void PaperPanel::copyBibTeX(QPushButton* copied)
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    if (!target.isValid())
        return;
    QPointer<PaperPanel> self(this);
    QPointer<QPushButton> button(copied);
    m_api->exportReferences(
        target.groupId, QStringLiteral("bibtex"), target.remoteFileId,
        [self, copied = button](const QString& text) {
            if (!self)
                return;
            QApplication::clipboard()->setText(text);
            if (copied)
                self->flash(copied, tr("Copied"));
        },
        [self](const ApiError& error) {
            if (self) {
                self->m_status = error.message;
                self->refreshState();
            }
        });
}

void PaperPanel::flash(QPushButton* button, const QString& text)
{
    const QString label = button->text();
    button->setText(text);
    QPointer<QPushButton> guard(button);
    QTimer::singleShot(1500, button, [guard, label] {
        if (guard)
            guard->setText(label);
    });
}

void PaperPanel::editDetails()
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    if (!target.isValid())
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Paper details"));
    dialog.setMinimumWidth(520);
    auto* form = new QFormLayout(&dialog);
    auto* title = new QLineEdit(m_paper.isValid() ? m_paper.title : m_pane->title(), &dialog);
    auto* authors = new QPlainTextEdit(m_paper.authors.join(QLatin1Char('\n')), &dialog);
    authors->setPlaceholderText(tr("One author per line"));
    authors->setFixedHeight(90);
    auto* year = new QSpinBox(&dialog);
    year->setRange(0, 3000);
    year->setSpecialValueText(tr("Unknown"));
    year->setValue(m_paper.year);
    auto* venue = new QLineEdit(m_paper.venue, &dialog);
    auto* doi = new QLineEdit(m_paper.doi, &dialog);
    doi->setPlaceholderText(QStringLiteral("10.1234/abcd"));
    auto* arxiv = new QLineEdit(m_paper.arxivId, &dialog);
    arxiv->setPlaceholderText(QStringLiteral("1706.03762"));
    auto* url = new QLineEdit(m_paper.url, &dialog);
    auto* abstract = new QPlainTextEdit(m_paper.abstract, &dialog);
    abstract->setFixedHeight(110);
    auto* problem = new QLabel(&dialog);
    problem->setObjectName(QStringLiteral("askError"));
    problem->setWordWrap(true);
    problem->hide();
    form->addRow(tr("Title"), title);
    form->addRow(tr("Authors"), authors);
    form->addRow(tr("Year"), year);
    form->addRow(tr("Venue"), venue);
    form->addRow(tr("DOI"), doi);
    form->addRow(tr("arXiv id"), arxiv);
    form->addRow(tr("Link"), url);
    form->addRow(tr("Abstract"), abstract);
    form->addRow(problem);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        static const QRegularExpression doiPattern(QStringLiteral("^10\\.\\d{4,9}/\\S+$"));
        static const QRegularExpression arxivPattern(
            QStringLiteral("^(\\d{4}\\.\\d{4,5}|[a-z\\-]+(\\.[A-Z]{2})?/\\d{7})$"));
        QString issue;
        if (title->text().trimmed().isEmpty())
            issue = tr("A paper needs a title.");
        else if (!bareDoi(doi->text()).isEmpty() && !doiPattern.match(bareDoi(doi->text())).hasMatch())
            issue = tr("A DOI looks like 10.1234/abcd.");
        else if (!arxiv->text().trimmed().isEmpty() && !arxivPattern.match(arxiv->text().trimmed()).hasMatch())
            issue = tr("An arXiv id looks like 1706.03762.");
        problem->setText(issue);
        problem->setVisible(!issue.isEmpty());
        if (issue.isEmpty())
            dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted)
        return;

    ApiPaper edited = m_paper;
    edited.title = title->text().trimmed();
    edited.authors.clear();
    for (const QString& line : authors->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        if (!line.trimmed().isEmpty())
            edited.authors << line.trimmed();
    edited.year = year->value();
    edited.venue = venue->text().trimmed();
    edited.doi = bareDoi(doi->text());
    edited.arxivId = arxiv->text().trimmed();
    edited.url = url->text().trimmed();
    edited.abstract = abstract->toPlainText().trimmed();

    m_busy = true;
    refreshState();
    QPointer<PaperPanel> self(this);
    m_api->editPaper(
        target.groupId, target.remoteFileId, edited,
        [self](const ApiPaper& paper) {
            if (!self)
                return;
            self->m_busy = false;
            self->display(paper);
        },
        [self](const ApiError& error) {
            if (!self)
                return;
            self->m_busy = false;
            self->m_status = error.message;
            self->refreshState();
        });
}
