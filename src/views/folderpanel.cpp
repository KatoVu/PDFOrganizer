#include "folderpanel.h"
#include "models/foldermodel.h"
#include "models/tagmodel.h"
#include "utils/pdfopener.h"
#include "delegates/listdelegate.h"
#include "views/readerstyle.h"
#include <QButtonGroup>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTreeView>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QFrame>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QDir>
#include <QMenu>
#include <QContextMenuEvent>
#include <QCheckBox>
#include <QLayout>

FolderPanel::FolderPanel(FolderTreeModel* folderTreeModel,
                         TagModel*        tagModel,
                         QWidget*         parent)
    : QWidget(parent)
    , m_folderTreeModel(folderTreeModel)
    , m_tagModel(tagModel)
{
    setAcceptDrops(true);
    setMinimumWidth(200);
    setMaximumWidth(280);
    buildUi();

    // Re-build tag chips whenever the tag model changes
    connect(m_tagModel, &QAbstractItemModel::modelReset,   this, &FolderPanel::buildTagChips);
    connect(m_tagModel, &QAbstractItemModel::rowsInserted, this, &FolderPanel::buildTagChips);
    connect(m_tagModel, &QAbstractItemModel::rowsRemoved,  this, &FolderPanel::buildTagChips);
}

namespace {
// Drawn when painted, so the icon takes the theme's colour even though the sidebar is built first.
class Glyph : public QWidget
{
public:
    explicit Glyph(const QIcon& icon) : m_icon(icon) { setFixedSize(16, 16); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        m_icon.paint(&painter, rect());
    }

private:
    QIcon m_icon;
};
}

QWidget* FolderPanel::addLibraryRow(SearchFilterProxy::Collection collection, int icon, const QString& name)
{
    auto* row = new QPushButton;
    row->setObjectName(QStringLiteral("libraryRow"));
    row->setCheckable(true);
    row->setCursor(Qt::PointingHandCursor);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(10, 0, 10, 0);
    layout->setSpacing(8);
    auto* glyph = new Glyph(ReaderStyle::icon(static_cast<ReaderStyle::Icon>(icon)));
    auto* label = new QLabel(name);
    auto* count = new QLabel;
    count->setObjectName(QStringLiteral("libraryCount"));
    for (QWidget* part : std::initializer_list<QWidget*>{glyph, label, count})
        part->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(glyph);
    layout->addWidget(label, 1);
    layout->addWidget(count);
    m_counts[static_cast<int>(collection)] = count;
    m_library->addButton(row, static_cast<int>(collection));
    return row;
}

void FolderPanel::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 8, 6, 6);
    root->setSpacing(1);

    // ── Library: the whole collection, and two reading states ────────────────
    m_library = new QButtonGroup(this);
    m_library->setExclusive(true);
    root->addWidget(addLibraryRow(SearchFilterProxy::Collection::All,
                                  static_cast<int>(ReaderStyle::Icon::Papers), QStringLiteral("All papers")));
    root->addWidget(addLibraryRow(SearchFilterProxy::Collection::Recent,
                                  static_cast<int>(ReaderStyle::Icon::Clock), QStringLiteral("Recently opened")));
    root->addWidget(addLibraryRow(SearchFilterProxy::Collection::Unread,
                                  static_cast<int>(ReaderStyle::Icon::Unread), QStringLiteral("Unread")));
    m_library->button(0)->setChecked(true);
    m_library->button(1)->setToolTip(QStringLiteral("Opened in the last 30 days"));
    m_library->button(2)->setToolTip(QStringLiteral("Never opened on this computer"));
    connect(m_library, &QButtonGroup::idClicked, this, [this](int id) {
        m_folderTree->clearSelection();
        m_folderTree->setCurrentIndex({});
        emit collectionSelected(static_cast<SearchFilterProxy::Collection>(id));
    });

    // ── Folders section ───────────────────────────────────────────────────────
    auto* folderHeader = new QWidget;
    folderHeader->setObjectName(QStringLiteral("sectionHeader"));
    auto* fhLayout = new QHBoxLayout(folderHeader);
    fhLayout->setContentsMargins(10, 14, 2, 4);

    auto* folderLabel = new QLabel(QStringLiteral("FOLDERS"));
    folderLabel->setObjectName(QStringLiteral("sectionLabel"));

    auto* addBtn = new QToolButton;
    addBtn->setObjectName(QStringLiteral("sidebarAdd"));
    addBtn->setIcon(ReaderStyle::icon(ReaderStyle::Icon::Add));
    addBtn->setIconSize(QSize(14, 14));
    addBtn->setPopupMode(QToolButton::InstantPopup);
    addBtn->setToolTip(QStringLiteral("Add papers"));
    addBtn->setAccessibleName(QStringLiteral("Add papers"));
    auto* addMenu = new QMenu(addBtn);
    connect(addMenu->addAction(QStringLiteral("Add Folder…")), &QAction::triggered,
            this, &FolderPanel::addFolderRequested);
    connect(addMenu->addAction(QStringLiteral("Join with a Share Code…")), &QAction::triggered,
            this, &FolderPanel::joinRequested);
    addMenu->addSeparator();
    connect(addMenu->addAction(QStringLiteral("Open a PDF…")), &QAction::triggered,
            this, &FolderPanel::openPdfRequested);
    addBtn->setMenu(addMenu);

    fhLayout->addWidget(folderLabel);
    fhLayout->addStretch();
    fhLayout->addWidget(addBtn);

    m_folderTree = new QTreeView;
    m_folderTree->setObjectName(QStringLiteral("folderTree"));
    m_folderTree->setModel(m_folderTreeModel);
    m_folderTree->setFrameShape(QFrame::NoFrame);
    m_folderTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_folderTree->setHeaderHidden(true);
    m_folderTree->setExpandsOnDoubleClick(true);
    m_folderTree->setAnimated(true);
    m_folderTree->setContextMenuPolicy(Qt::CustomContextMenu);

    connect(m_folderTree, &QTreeView::clicked, this, &FolderPanel::onFolderClicked);
    connect(m_folderTree, &QTreeView::customContextMenuRequested, this,
            [this](const QPoint& pos) {
                const QModelIndex idx = m_folderTree->indexAt(pos);
                if (!idx.isValid()) return;
                const QString path = idx.data(Qt::UserRole).toString();

                QMenu menu(this);
                QAction* openAct = menu.addAction(QStringLiteral("Open in File Manager"));
                menu.addSeparator();
                QAction* removeAct = menu.addAction(QStringLiteral("Remove Folder"));
                const QAction* chosen = menu.exec(m_folderTree->viewport()->mapToGlobal(pos));
                if (chosen == openAct)
                    PdfOpener::reveal(path);
                else if (chosen == removeAct)
                    emit removeFolderRequested(path);
            });

    // ── Tags section ──────────────────────────────────────────────────────────
    m_tagHeader = new QWidget;
    m_tagHeader->setObjectName(QStringLiteral("sectionHeader"));
    auto* thLayout = new QHBoxLayout(m_tagHeader);
    thLayout->setContentsMargins(10, 14, 2, 4);
    auto* tagLabel = new QLabel(QStringLiteral("TAGS"));
    tagLabel->setObjectName(QStringLiteral("sectionLabel"));
    auto* clear = new QPushButton(QStringLiteral("Clear"));
    clear->setObjectName(QStringLiteral("linkButton"));
    clear->setCursor(Qt::PointingHandCursor);
    clear->setToolTip(QStringLiteral("Show papers with any tag"));
    connect(clear, &QPushButton::clicked, this, &FolderPanel::clearTagFilter);
    m_clearTags = clear;
    thLayout->addWidget(tagLabel);
    thLayout->addStretch();
    thLayout->addWidget(clear);

    m_tagContainer = new QWidget;
    m_tagContainer->setObjectName(QStringLiteral("tagList"));
    auto* tagScroll = new QScrollArea;
    tagScroll->setWidget(m_tagContainer);
    tagScroll->setWidgetResizable(true);
    tagScroll->setFrameShape(QFrame::NoFrame);
    tagScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tagScroll = tagScroll;

    // ── Assemble ──────────────────────────────────────────────────────────────
    root->addWidget(folderHeader);
    root->addWidget(m_folderTree, 3);
    root->addWidget(m_tagHeader);
    root->addWidget(tagScroll, 2);

    buildTagChips();
}

void FolderPanel::showAll()
{
    m_library->button(0)->setChecked(true);
    m_folderTree->clearSelection();
    m_folderTree->setCurrentIndex({});
    emit collectionSelected(SearchFilterProxy::Collection::All);
}

void FolderPanel::setCounts(int all, int recent, int unread)
{
    const int values[] = {all, recent, unread};
    for (int i = 0; i < 3; ++i)
        m_counts[i]->setText(values[i] ? QString::number(values[i]) : QString());
}

void FolderPanel::buildTagChips()
{
    delete m_tagContainer->layout();
    const auto children = m_tagContainer->findChildren<QWidget*>(
                              QString(), Qt::FindDirectChildrenOnly);
    for (auto* w : children) w->deleteLater();

    auto* layout = new QVBoxLayout(m_tagContainer);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(1);

    const QStringList tags = m_tagModel->allTags();
    m_tagHeader->setVisible(!tags.isEmpty());
    m_tagScroll->setVisible(!tags.isEmpty());

    // A tag can leave the vocabulary between two builds — deleted here, renamed
    // by a teammate — and an active filter naming one that is gone would quietly
    // hide every file with no chip left on screen to untick.
    QStringList stillReal;
    for (const QString& tag : m_activeTags) {
        if (tags.contains(tag, Qt::CaseInsensitive))
            stillReal << tag;
    }
    if (stillReal.size() != m_activeTags.size()) {
        m_activeTags = stillReal;
        emit tagsSelected(m_activeTags);
    }
    m_clearTags->setVisible(!m_activeTags.isEmpty());

    for (const QString& tag : tags) {
        auto* chip = new QPushButton(tag, m_tagContainer);
        chip->setCheckable(true);
        chip->setChecked(m_activeTags.contains(tag));
        chip->setObjectName(QStringLiteral("tagRow"));
        chip->setCursor(Qt::PointingHandCursor);
        chip->setToolTip(QStringLiteral("Show papers tagged “%1”; pick more to narrow further").arg(tag));
        QPixmap dot(16 * devicePixelRatioF(), 16 * devicePixelRatioF());
        dot.setDevicePixelRatio(devicePixelRatioF());
        dot.fill(Qt::transparent);
        {
            QPainter painter(&dot);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(ListDelegate::tagColor(tag));
            painter.drawEllipse(QPointF(8, 8), 3.5, 3.5);
        }
        chip->setIcon(QIcon(dot));
        chip->setIconSize(QSize(16, 16));

        connect(chip, &QPushButton::toggled, this,
                [this, tag](bool checked) {
                    if (checked)
                        m_activeTags.append(tag);
                    else
                        m_activeTags.removeAll(tag);
                    m_clearTags->setVisible(!m_activeTags.isEmpty());
                    emit tagsSelected(m_activeTags);
                });
        layout->addWidget(chip);
    }
    layout->addStretch();
}

void FolderPanel::refresh()
{
    buildTagChips();
}

void FolderPanel::clearTagFilter()
{
    if (m_activeTags.isEmpty()) {
        // Still rebuild: the caller asked because the vocabulary moved, and the
        // chips are what the vocabulary looks like.
        buildTagChips();
        return;
    }

    m_activeTags.clear();
    // Chips are rebuilt rather than unticked one by one — the reason the filter
    // is being cleared is usually that one of them no longer exists.
    buildTagChips();
    emit tagsSelected(m_activeTags);
}

void FolderPanel::onFolderClicked(const QModelIndex& idx)
{
    if (QAbstractButton* checked = m_library->checkedButton()) {
        m_library->setExclusive(false);
        checked->setChecked(false);
        m_library->setExclusive(true);
    }
    emit folderSelected(idx.data(Qt::UserRole).toString());
}

// ── Drag and drop ─────────────────────────────────────────────────────────────

void FolderPanel::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void FolderPanel::dropEvent(QDropEvent* e)
{
    for (const QUrl& url : e->mimeData()->urls()) {
        const QString path = url.toLocalFile();
        if (QDir(path).exists())
            emit addFolderRequested();   // MainWindow will prompt/verify
    }
    e->acceptProposedAction();
}

void FolderPanel::onTagToggled(QWidget*, bool)
{
    // Handled inline in buildTagChips lambdas
}
