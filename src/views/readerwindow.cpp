#include "readerwindow.h"

#include "utils/shortcuts.h"
#include "views/readerpane.h"
#include "views/readerstyle.h"

#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
const QString kRecentKey = QStringLiteral("reader/recent");
constexpr int kRecentKept = 12;

QStringList droppedPdfs(const QMimeData* mime)
{
    QStringList paths;
    for (const QUrl& url : mime->urls()) {
        if (url.isLocalFile() && ReaderWindow::isPdf(url.toLocalFile()))
            paths << url.toLocalFile();
    }
    return paths;
}
}

bool ReaderWindow::isPdf(const QString& path)
{
    const QFileInfo info(path);
    return info.isFile() && info.suffix().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0;
}

ReaderWindow::ReaderWindow(DatabaseManager* db, QWidget* parent)
    : QMainWindow(parent, Qt::Window)
    , m_db(db)
    , m_stack(new QStackedWidget(this))
    , m_tabs(new QTabWidget(m_stack))
{
    setAcceptDrops(true);
    m_tabs->setObjectName(QStringLiteral("readerTabs"));
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setTabBarAutoHide(true);
    m_tabs->tabBar()->setElideMode(Qt::ElideRight);
    m_tabs->tabBar()->setExpanding(false);
    m_stack->addWidget(buildStart());
    m_stack->addWidget(m_tabs);
    m_stack->setCurrentWidget(m_tabs);
    setCentralWidget(m_stack);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &ReaderWindow::closeTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        updateTitle();
        ReaderPane* pane = paneAt(m_tabs->currentIndex());
        applyFocusMode(pane && pane->focusMode() && pane == m_tabs->currentWidget());
        emit currentPaneChanged(pane);
    });

    Shortcuts::bind(this, QStringLiteral("reader.fullScreen"),
                    [this] { setWindowState(windowState() ^ Qt::WindowFullScreen); }, Qt::WindowShortcut);
    Shortcuts::bind(this, QStringLiteral("reader.open"), [this] { chooseFiles(); }, Qt::WindowShortcut);
    Shortcuts::bind(this, QStringLiteral("reader.closeTab"), [this] { closeTab(m_tabs->currentIndex()); },
                    Qt::WindowShortcut);
    auto* nextShortcut = new QShortcut(QKeySequence::NextChild, this);
    connect(nextShortcut, &QShortcut::activated, this, [this] {
        if (m_tabs->count() > 1)
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
    });
    auto* previousShortcut = new QShortcut(QKeySequence::PreviousChild, this);
    connect(previousShortcut, &QShortcut::activated, this, [this] {
        if (m_tabs->count() > 1)
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + m_tabs->count() - 1) % m_tabs->count());
    });

    resize(1100, 860);
    restoreGeometry(QSettings().value(QStringLiteral("reader/geometry")).toByteArray());
}

ReaderPane* ReaderWindow::open(const QString& filePath)
{
    for (ReaderPane* pane : panes()) {
        if (pane->filePath() == filePath) {
            m_tabs->setCurrentWidget(pane);
            return pane;
        }
    }
    m_stack->setCurrentWidget(m_tabs);
    remember(filePath);
    auto* pane = new ReaderPane(filePath, m_db, m_tabs);
    const int index = m_tabs->addTab(pane, pane->title());
    m_tabs->setTabToolTip(index, filePath);
    connect(pane, &ReaderPane::focusModeChanged, this, [this, pane](bool on) {
        if (m_tabs->currentWidget() == pane)
            applyFocusMode(on);
    });
    connect(pane, &ReaderPane::openFileRequested, this, &ReaderWindow::chooseFiles);
    connect(pane, &ReaderPane::libraryRequested, this, &ReaderWindow::libraryRequested);
    connect(pane, &ReaderPane::paperRequested, this, [this, pane](const QString& path) {
        if (isPdf(path))
            open(path);
        else
            pane->showToast(tr("That paper is not on this computer yet. Sync its folder to read it."));
    });
    connect(pane, &ReaderPane::tabRequested, this,
            [this, pane](QWidget* page, const QString& name) { showToolTab(pane, page, name); });
    m_tabs->setCurrentIndex(index);
    emit paneOpened(pane);
    updateTitle();
    pane->view()->setFocus();
    return pane;
}

QList<ReaderPane*> ReaderWindow::panes() const
{
    QList<ReaderPane*> result;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto* pane = qobject_cast<ReaderPane*>(m_tabs->widget(i)))
            result << pane;
    }
    return result;
}

ReaderPane* ReaderWindow::paneAt(int index) const
{
    QWidget* widget = m_tabs->widget(index);
    if (auto* pane = qobject_cast<ReaderPane*>(widget))
        return pane;
    return m_toolOwners.value(widget);
}

void ReaderWindow::showToolTab(ReaderPane* owner, QWidget* page, const QString& name)
{
    int index = m_tabs->indexOf(page);
    if (index < 0) {
        m_toolOwners.insert(page, owner);
        index = m_tabs->insertTab(m_tabs->indexOf(owner) + 1, page, tr("%1 · %2").arg(name, owner->title()));
        m_tabs->setTabToolTip(index, owner->filePath());
        page->show();
    }
    m_tabs->setCurrentIndex(index);
}

bool ReaderWindow::confirmClose(const QList<ReaderPane*>& panes)
{
    QStringList lost;
    for (ReaderPane* pane : panes)
        lost += pane->closeWarnings();
    if (lost.isEmpty())
        return true;
    QMessageBox box(QMessageBox::Warning, panes.size() == 1 ? tr("Close the paper?") : tr("Close the reader?"),
                    tr("These are kept only while the paper is open, and closing removes them:"), QMessageBox::NoButton,
                    this);
    box.setInformativeText(QStringLiteral("• ") + lost.join(QStringLiteral("\n• ")));
    QPushButton* close = box.addButton(tr("Close and remove"), QMessageBox::DestructiveRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == close;
}

void ReaderWindow::closeTab(int index)
{
    QWidget* page = m_tabs->widget(index);
    if (!page)
        return;
    if (auto* pane = qobject_cast<ReaderPane*>(page); pane && !confirmClose({pane}))
        return;
    m_tabs->removeTab(index);
    if (ReaderPane* owner = m_toolOwners.take(page)) {
        // The paper keeps its tool, ready to come back; it goes when the paper's tab does.
        page->hide();
        page->setParent(owner);
    } else {
        for (QWidget* tool : m_toolOwners.keys(qobject_cast<ReaderPane*>(page))) {
            m_toolOwners.remove(tool);
            delete tool;
        }
        delete page;
    }
    if (m_tabs->count() == 0)
        emit lastTabClosed();
}

void ReaderWindow::showStart()
{
    refreshRecent();
    m_stack->setCurrentWidget(m_start);
    setWindowTitle(tr("PDF Organizer"));
    emit currentPaneChanged(nullptr);
}

void ReaderWindow::chooseFiles()
{
    QString folder = QSettings().value(QStringLiteral("reader/openFolder")).toString();
    if (folder.isEmpty())
        folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QStringList paths =
        QFileDialog::getOpenFileNames(this, tr("Open PDF"), folder, tr("PDF documents (*.pdf *.PDF)"));
    if (paths.isEmpty())
        return;
    QSettings().setValue(QStringLiteral("reader/openFolder"), QFileInfo(paths.first()).absolutePath());
    for (const QString& path : paths)
        open(path);
}

void ReaderWindow::remember(const QString& filePath)
{
    QStringList recent = QSettings().value(kRecentKey).toStringList();
    recent.removeAll(filePath);
    recent.prepend(filePath);
    QSettings().setValue(kRecentKey, recent.mid(0, kRecentKept));
}

QWidget* ReaderWindow::buildStart()
{
    m_start = new QWidget(m_stack);
    m_start->setObjectName(QStringLiteral("readerStart"));
    auto* outer = new QHBoxLayout(m_start);
    auto* column = new QWidget(m_start);
    column->setObjectName(QStringLiteral("readerStartColumn"));
    column->setMaximumWidth(460);
    column->setMinimumWidth(320);
    auto* layout = new QVBoxLayout(column);
    layout->setSpacing(10);
    outer->addStretch();
    outer->addWidget(column, 1);
    outer->addStretch();

    layout->addStretch(2);
    auto* title = new QLabel(tr("Open a paper"), column);
    title->setObjectName(QStringLiteral("readerStartTitle"));
    layout->addWidget(title);
    auto* subtitle = new QLabel(tr("Drop a PDF anywhere in this window, or choose one. Highlights, notes "
                                   "and questions are saved as you go."),
                                column);
    subtitle->setObjectName(QStringLiteral("readerStartText"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);
    layout->addSpacing(6);

    auto* buttons = new QHBoxLayout;
    auto* openButton = new QPushButton(ReaderStyle::icon(ReaderStyle::Icon::Open), tr("Open PDF…"), column);
    openButton->setObjectName(QStringLiteral("readerStartOpen"));
    Shortcuts::tip(openButton, tr("Open a PDF"), QStringLiteral("reader.open"));
    openButton->setCursor(Qt::PointingHandCursor);
    connect(openButton, &QPushButton::clicked, this, &ReaderWindow::chooseFiles);
    auto* library = new QPushButton(tr("Library"), column);
    library->setObjectName(QStringLiteral("readerStartLibrary"));
    library->setToolTip(tr("Your folders, tags and groups"));
    library->setCursor(Qt::PointingHandCursor);
    connect(library, &QPushButton::clicked, this, &ReaderWindow::libraryRequested);
    buttons->addWidget(openButton);
    buttons->addWidget(library);
    buttons->addStretch();
    layout->addLayout(buttons);
    layout->addSpacing(18);

    auto* recentHeading = new QLabel(tr("Recent"), column);
    recentHeading->setObjectName(QStringLiteral("readerStartHeading"));
    layout->addWidget(recentHeading);
    m_recent = new QVBoxLayout;
    m_recent->setSpacing(2);
    layout->addLayout(m_recent);
    layout->addStretch(3);
    return m_start;
}

void ReaderWindow::refreshRecent()
{
    while (QLayoutItem* item = m_recent->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    int shown = 0;
    for (const QString& path : QSettings().value(kRecentKey).toStringList()) {
        if (!isPdf(path) || shown == 8)
            continue;
        ++shown;
        auto* row = new QPushButton(m_start);
        row->setObjectName(QStringLiteral("readerStartItem"));
        row->setCursor(Qt::PointingHandCursor);
        row->setToolTip(QDir::toNativeSeparators(path));
        auto* rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(10, 6, 10, 6);
        rowLayout->setSpacing(1);
        auto* name = new QLabel(QFileInfo(path).completeBaseName(), row);
        name->setObjectName(QStringLiteral("readerStartItemName"));
        auto* folder = new QLabel(QDir::toNativeSeparators(QFileInfo(path).absolutePath()), row);
        folder->setObjectName(QStringLiteral("readerStartItemFolder"));
        for (QLabel* label : {name, folder}) {
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            label->setTextFormat(Qt::PlainText);
        }
        rowLayout->addWidget(name);
        rowLayout->addWidget(folder);
        row->setMinimumHeight(rowLayout->sizeHint().height());
        connect(row, &QPushButton::clicked, this, [this, path] { open(path); });
        m_recent->addWidget(row);
    }
    if (shown == 0) {
        auto* none = new QLabel(tr("Papers you open appear here."), m_start);
        none->setObjectName(QStringLiteral("readerStartText"));
        m_recent->addWidget(none);
    }
}

void ReaderWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if (!droppedPdfs(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void ReaderWindow::dropEvent(QDropEvent* event)
{
    const QStringList paths = droppedPdfs(event->mimeData());
    for (const QString& path : paths)
        open(path);
    if (!paths.isEmpty()) {
        event->acceptProposedAction();
        activateWindow();
    }
}

void ReaderWindow::applyFocusMode(bool on)
{
    m_tabs->setTabBarAutoHide(!on);
    m_tabs->tabBar()->setVisible(!on && m_tabs->count() > 1);
    if (on && !isFullScreen()) {
        m_focusFullScreen = true;
        setWindowState(windowState() | Qt::WindowFullScreen);
    } else if (!on && m_focusFullScreen) {
        m_focusFullScreen = false;
        setWindowState(windowState() & ~Qt::WindowFullScreen);
    }
}

void ReaderWindow::updateTitle()
{
    ReaderPane* pane = paneAt(m_tabs->currentIndex());
    setWindowTitle(pane ? tr("%1 — PDF Organizer").arg(pane->title()) : tr("PDF Organizer"));
}

void ReaderWindow::closeEvent(QCloseEvent* event)
{
    if (!confirmClose(panes())) {
        event->ignore();
        return;
    }
    QSettings().setValue(QStringLiteral("reader/geometry"), saveGeometry());
    const QSignalBlocker block(m_tabs);
    m_toolOwners.clear();
    for (ReaderPane* pane : panes())
        delete pane;
    while (m_tabs->count() > 0)
        delete m_tabs->widget(0);
    emit currentPaneChanged(nullptr);
    event->accept();
}
