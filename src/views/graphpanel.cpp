#include "graphpanel.h"

#include "api/apiclient.h"
#include "controllers/annotationstore.h"
#include "database/databasemanager.h"
#include "views/readerpane.h"
#include "views/readerwindow.h"

#include <QDesktopServices>
#include <QEvent>
#include <QFrame>
#include <QGraphicsEllipseItem>
#include <QGraphicsLineItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyleOptionGraphicsItem>
#include <QVBoxLayout>
#include <QtMath>

namespace {

const QColor kCenter(0xe0, 0xe3, 0xe8);
const QColor kReference(0x6a, 0x6d, 0x75);
const QColor kCiter(0x5a, 0x74, 0x9c);
const QColor kInGroup(0x4d, 0x8e, 0xff);
const QColor kEdge(0x2d, 0x30, 0x35);
const QColor kAxis(0x6a, 0x6d, 0x75);

constexpr int kIndexRole = 0;

/// A dot that draws its own selection ring instead of Qt's dashed box.
class Dot : public QGraphicsEllipseItem
{
public:
    using QGraphicsEllipseItem::QGraphicsEllipseItem;

    QRectF boundingRect() const override { return rect().adjusted(-4, -4, 4, 4); }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override
    {
        QStyleOptionGraphicsItem plain(*option);
        plain.state &= ~QStyle::State_Selected;
        QGraphicsEllipseItem::paint(painter, &plain, widget);
        if (isSelected()) {
            painter->setPen(QPen(kCenter, 1.5));
            painter->setBrush(Qt::NoBrush);
            painter->drawEllipse(rect().adjusted(-3, -3, 3, 3));
        }
    }
};

qreal radiusFor(int cited)
{
    return qBound(2.5, 2.0 + 1.3 * std::log10(1.0 + qMax(0, cited)), 7.5);
}

QPushButton* actionButton(const QString& text, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(QStringLiteral("threadAction"));
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

}

GraphPanel::GraphPanel(ReaderPane* pane, AnnotationStore* store, ApiClient* api, DatabaseManager* db,
                       const QString& fileUuid)
    : m_pane(pane)
    , m_store(store)
    , m_api(api)
    , m_db(db)
    , m_uuid(fileUuid)
{
    setObjectName(QStringLiteral("askPanel"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 12, 14, 12);
    root->setSpacing(6);

    m_summary = new QLabel(this);
    m_summary->setObjectName(QStringLiteral("threadMeta"));
    m_summary->setWordWrap(true);
    root->addWidget(m_summary);
    m_notice = new QLabel(this);
    m_notice->setObjectName(QStringLiteral("threadMeta"));
    m_notice->setWordWrap(true);
    m_notice->hide();
    root->addWidget(m_notice);

    m_scene = new QGraphicsScene(this);
    m_view = new QGraphicsView(m_scene, this);
    m_view->setObjectName(QStringLiteral("graphView"));
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setRenderHint(QPainter::Antialiasing);
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setMinimumHeight(220);
    m_view->setMouseTracking(true);
    m_view->viewport()->installEventFilter(this);
    root->addWidget(m_view, 3);

    m_legend = new QLabel(this);
    m_legend->setObjectName(QStringLiteral("threadMeta"));
    m_legend->setWordWrap(true);
    m_legend->setTextFormat(Qt::RichText);
    m_legend->setText(
        tr("Each dot is a paper, by year and by how often it is cited. "
           "<span style=\"color:%1\">●</span> cited here "
           "<span style=\"color:%2\">●</span> cites this "
           "<span style=\"color:%3\">●</span> in your group")
            .arg(kReference.name(), kCiter.name(), kInGroup.name()));
    root->addWidget(m_legend);

    m_card = new QFrame(this);
    m_card->setObjectName(QStringLiteral("askAnswer"));
    auto* card = new QVBoxLayout(m_card);
    card->setContentsMargins(10, 8, 10, 6);
    card->setSpacing(3);
    m_cardTitle = new QLabel(m_card);
    m_cardTitle->setObjectName(QStringLiteral("askBody"));
    m_cardTitle->setWordWrap(true);
    m_cardTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_cardMeta = new QLabel(m_card);
    m_cardMeta->setObjectName(QStringLiteral("threadMeta"));
    m_cardMeta->setWordWrap(true);
    auto* cardActions = new QHBoxLayout;
    m_cardOpen = actionButton(tr("Open"), m_card);
    m_cardOnline = actionButton(tr("Find online"), m_card);
    cardActions->addStretch();
    cardActions->addWidget(m_cardOpen);
    cardActions->addWidget(m_cardOnline);
    card->addWidget(m_cardTitle);
    card->addWidget(m_cardMeta);
    card->addLayout(cardActions);
    m_card->hide();
    root->addWidget(m_card);

    m_missing = new QWidget(this);
    m_missing->setObjectName(QStringLiteral("threadEntry"));
    auto* missing = new QVBoxLayout(m_missing);
    missing->setContentsMargins(0, 8, 0, 0);
    missing->setSpacing(4);
    auto* missingHeading = new QLabel(tr("Your group keeps citing"), m_missing);
    missingHeading->setObjectName(QStringLiteral("askHeading"));
    m_missingMeta = new QLabel(m_missing);
    m_missingMeta->setObjectName(QStringLiteral("threadMeta"));
    m_missingMeta->setWordWrap(true);
    auto* scroll = new QScrollArea(m_missing);
    scroll->setObjectName(QStringLiteral("threadScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget;
    list->setObjectName(QStringLiteral("threadList"));
    m_missingList = new QVBoxLayout(list);
    m_missingList->setContentsMargins(0, 0, 0, 0);
    m_missingList->setSpacing(4);
    m_missingList->addStretch();
    scroll->setWidget(list);
    missing->addWidget(missingHeading);
    missing->addWidget(m_missingMeta);
    missing->addWidget(scroll, 1);
    m_missing->hide();
    root->addWidget(m_missing, 2);
    m_view->hide();
    m_legend->hide();
    root->addStretch();

    connect(m_scene, &QGraphicsScene::selectionChanged, this, [this] {
        const QList<QGraphicsItem*> chosen = m_scene->selectedItems();
        select(chosen.isEmpty() ? -1 : chosen.first()->data(kIndexRole).toInt());
    });
    connect(m_cardOpen, &QPushButton::clicked, this, [this] {
        if (m_selected >= 0)
            open(m_nodes[m_selected].node);
    });
    connect(m_cardOnline, &QPushButton::clicked, this, [this] {
        if (m_selected >= 0)
            QDesktopServices::openUrl(m_nodes[m_selected].node.link());
    });
    connect(api, &ApiClient::authenticatedChanged, this, [this] {
        if (isVisible())
            load();
    });

    pane->addSurface(this, ReaderPane::SurfaceKind::Tab, ReaderStyle::Icon::Graph, tr("Citations"),
                     QStringLiteral("reader.citations"));
}

void GraphPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (!m_loaded)
        load();
}

void GraphPanel::setNotice(const QString& text)
{
    m_notice->setText(text);
    m_notice->setVisible(!text.isEmpty());
}

void GraphPanel::load()
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    if (!m_api->isAuthenticated()) {
        setNotice(tr("Sign in to see what this paper cites and what cites it."));
        return;
    }
    if (!target.isValid()) {
        setNotice(tr("Add this paper to a group to see its citations."));
        return;
    }
    if (m_loading)
        return;
    m_loading = true;
    setNotice(m_nodes.isEmpty() ? tr("Loading citations from OpenAlex…") : QString());
    QPointer<GraphPanel> self(this);
    m_api->paperGraph(
        target.groupId, target.remoteFileId,
        [self](const ApiGraph& graph) {
            if (!self)
                return;
            self->m_loading = false;
            self->m_loaded = true;
            self->setNotice({});
            self->plot(graph);
            self->loadMissing();
        },
        [self](const ApiError& error) {
            if (!self)
                return;
            self->m_loading = false;
            self->setNotice(error.message);
        });
}

void GraphPanel::loadMissing()
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    QPointer<GraphPanel> self(this);
    m_api->missingPapers(target.groupId, [self](const ApiMissing& missing) {
        if (!self)
            return;
        while (self->m_missingList->count() > 1) {
            QLayoutItem* item = self->m_missingList->takeAt(0);
            delete item->widget();
            delete item;
        }
        self->m_missing->setVisible(!missing.papers.isEmpty());
        self->m_missingMeta->setText(
            tr("Cited by two or more of the %1 papers whose citations were loaded, "
               "out of %2 in the group, and not in it yet.")
                .arg(missing.considered)
                .arg(missing.total));
        int row = 0;
        for (const ApiGraphNode& node : missing.papers) {
            auto* label = new QLabel(self->m_missingList->parentWidget());
            label->setObjectName(QStringLiteral("askBody"));
            label->setWordWrap(true);
            label->setTextFormat(Qt::RichText);
            label->setOpenExternalLinks(true);
            label->setText(QStringLiteral("<a style=\"color:#c8d6f0; text-decoration:none\" href=\"%1\">%2</a>"
                                          "<br><span style=\"color:#8a8d95; font-size:8pt\">%3 · %4</span>")
                               .arg(node.link().toString().toHtmlEscaped(), node.title.toHtmlEscaped(),
                                    node.label().toHtmlEscaped(),
                                    tr("cited by %Ln of your papers", nullptr, node.citedByGroup)));
            self->m_missingList->insertWidget(row++, label);
        }
    });
}

void GraphPanel::plot(const ApiGraph& graph)
{
    m_nodes.clear();
    m_nodes.append({graph.paper, Center});
    for (const ApiGraphNode& node : graph.references)
        m_nodes.append({node, Reference});
    for (const ApiGraphNode& node : graph.citedBy)
        m_nodes.append({node, Citer});

    const QLocale locale;
    m_summary->setText(tr("Cites %1 · cited by %2%3")
                           .arg(graph.references.size())
                           .arg(locale.toString(qMax<qsizetype>(graph.paper.citedByCount, graph.citedBy.size())))
                           .arg(graph.citedBy.size() < graph.paper.citedByCount
                                    ? tr(", the %1 most cited shown").arg(graph.citedBy.size())
                                    : QString()));
    m_selected = -1;
    m_card->hide();
    m_view->show();
    m_legend->show();
    layoutPlot();
}

void GraphPanel::layoutPlot()
{
    const QSignalBlocker quiet(m_scene);
    m_scene->clear();
    const QRectF area = QRectF(m_view->viewport()->rect()).adjusted(12, 12, -12, -22);
    m_scene->setSceneRect(m_view->viewport()->rect());
    if (m_nodes.isEmpty() || area.width() < 40 || area.height() < 40)
        return;

    int minYear = 9999, maxYear = 0;
    double maxCites = 1;
    for (const Plotted& p : std::as_const(m_nodes)) {
        if (p.node.year > 0) {
            minYear = qMin(minYear, p.node.year);
            maxYear = qMax(maxYear, p.node.year);
        }
        maxCites = qMax(maxCites, std::log10(1.0 + p.node.citedByCount));
    }
    if (maxYear == 0)
        minYear = maxYear = m_nodes.first().node.year;
    if (maxYear - minYear < 4) {
        minYear -= 2;
        maxYear += 2;
    }

    const auto position = [&](const ApiGraphNode& node) {
        const int year = node.year > 0 ? node.year : m_nodes.first().node.year;
        const double jitter = (qHash(node.id) % 1000) / 1000.0 - 0.5;
        const double x = (year - minYear + 0.5 + 0.7 * jitter) / (maxYear - minYear + 1.0);
        const double y = std::log10(1.0 + node.citedByCount) / maxCites;
        return QPointF(area.left() + x * area.width(), area.bottom() - y * area.height());
    };

    const QPointF center = position(m_nodes.first().node);
    for (int i = 1; i < m_nodes.size(); ++i) {
        const Plotted& p = m_nodes[i];
        const bool mine = p.node.fileId >= 0;
        QPen pen(mine ? kInGroup.darker(160) : kEdge, 1);
        pen.setCosmetic(true);
        m_scene->addLine(QLineF(center, position(p.node)), pen)->setZValue(-1);
    }

    for (int i = m_nodes.size() - 1; i >= 0; --i) {
        const Plotted& p = m_nodes[i];
        const bool mine = p.node.fileId >= 0 && p.side != Center;
        const qreal r = p.side == Center ? 7.0 : radiusFor(p.node.citedByCount);
        auto* dot = new Dot(QRectF(-r, -r, 2 * r, 2 * r));
        dot->setPos(position(p.node));
        const QColor fill = p.side == Center ? kCenter : mine ? kInGroup : p.side == Reference ? kReference : kCiter;
        dot->setBrush(fill);
        dot->setPen(Qt::NoPen);
        dot->setFlag(QGraphicsItem::ItemIsSelectable);
        dot->setCursor(Qt::PointingHandCursor);
        dot->setData(kIndexRole, i);
        dot->setZValue(p.side == Center ? 3 : mine ? 2 : 1);
        dot->setToolTip(QStringLiteral("%1\n%2").arg(p.node.title, p.node.label()));
        dot->setSelected(i == m_selected);
        m_scene->addItem(dot);
        if (p.side == Center || mine) {
            auto* label = new QGraphicsSimpleTextItem(p.side == Center ? tr("This paper") : p.node.label(), dot);
            label->setBrush(p.side == Center ? kCenter : kInGroup.lighter(130));
            QFont font = label->font();
            font.setPointSizeF(7.5);
            label->setFont(font);
            const QRectF box = label->boundingRect();
            const bool leftSide = dot->pos().x() + r + 4 + box.width() > area.right() + 12;
            label->setPos(leftSide ? -r - 4 - box.width() : r + 4, -box.height() / 2);
        }
    }

    QFont axisFont = font();
    axisFont.setPointSizeF(7.5);
    for (int year : {minYear, (minYear + maxYear) / 2, maxYear}) {
        auto* tick = m_scene->addSimpleText(QString::number(year), axisFont);
        tick->setBrush(kAxis);
        const double x = area.left() + (year - minYear + 0.5) / (maxYear - minYear + 1.0) * area.width();
        tick->setPos(x - tick->boundingRect().width() / 2, area.bottom() + 6);
    }
}

void GraphPanel::select(int index)
{
    m_selected = index;
    if (index < 0 || index >= m_nodes.size()) {
        m_card->hide();
        return;
    }
    const ApiGraphNode& node = m_nodes[index].node;
    m_cardTitle->setText(node.title);
    QStringList meta;
    if (!node.firstAuthor.isEmpty())
        meta << node.firstAuthor;
    if (node.year > 0)
        meta << QString::number(node.year);
    meta << tr("cited %Ln times", nullptr, node.citedByCount);
    meta << (m_nodes[index].side == Center      ? tr("this paper")
             : m_nodes[index].side == Reference ? tr("cited here")
                                                : tr("cites this paper"));
    m_cardMeta->setText(meta.join(QStringLiteral(" · ")));

    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    const bool inGroup = node.fileId >= 0 && m_nodes[index].side != Center;
    const bool here = inGroup && !m_db->pathForRemoteFile(target.groupId, node.fileId).isEmpty();
    m_cardOpen->setVisible(inGroup);
    m_cardOpen->setEnabled(here);
    m_cardOpen->setToolTip(here ? QString() : tr("Not on this computer yet. Sync the folder to get it."));
    m_card->show();
}

void GraphPanel::open(const ApiGraphNode& node)
{
    const AnnotationStore::Target target = m_store->targetFor(m_uuid);
    const QString path = m_db->pathForRemoteFile(target.groupId, node.fileId);
    if (auto* window = qobject_cast<ReaderWindow*>(m_pane->window()); window && !path.isEmpty())
        window->open(path);
}

bool GraphPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_view->viewport() && event->type() == QEvent::Resize)
        layoutPlot();
    return QWidget::eventFilter(watched, event);
}
