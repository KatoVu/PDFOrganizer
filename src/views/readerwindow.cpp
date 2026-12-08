#include "readerwindow.h"

#include "views/readerpane.h"

#include <QCloseEvent>
#include <QSettings>
#include <QShortcut>
#include <QTabBar>
#include <QTabWidget>

ReaderWindow::ReaderWindow(DatabaseManager* db, QWidget* parent)
    : QMainWindow(parent, Qt::Window)
    , m_db(db)
    , m_tabs(new QTabWidget(this))
{
    m_tabs->setObjectName(QStringLiteral("readerTabs"));
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setTabBarAutoHide(true);
    m_tabs->tabBar()->setElideMode(Qt::ElideRight);
    m_tabs->tabBar()->setExpanding(false);
    setCentralWidget(m_tabs);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &ReaderWindow::closeTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        updateTitle();
        auto* pane = static_cast<ReaderPane*>(m_tabs->currentWidget());
        applyFocusMode(pane && pane->focusMode());
        emit currentPaneChanged(pane);
    });

    auto* fullScreen = new QShortcut(QKeySequence::FullScreen, this);
    connect(fullScreen, &QShortcut::activated, this,
            [this] { setWindowState(windowState() ^ Qt::WindowFullScreen); });

    auto* closeShortcut = new QShortcut(QKeySequence::Close, this);
    connect(closeShortcut, &QShortcut::activated, this, [this] { closeTab(m_tabs->currentIndex()); });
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
    auto* pane = new ReaderPane(filePath, m_db, m_tabs);
    const int index = m_tabs->addTab(pane, pane->title());
    m_tabs->setTabToolTip(index, filePath);
    connect(pane, &ReaderPane::focusModeChanged, this, [this, pane](bool on) {
        if (m_tabs->currentWidget() == pane)
            applyFocusMode(on);
    });
    m_tabs->setCurrentIndex(index);
    emit paneOpened(pane);
    updateTitle();
    pane->view()->setFocus();
    return pane;
}

QList<ReaderPane*> ReaderWindow::panes() const
{
    QList<ReaderPane*> result;
    for (int i = 0; i < m_tabs->count(); ++i)
        result << static_cast<ReaderPane*>(m_tabs->widget(i));
    return result;
}

void ReaderWindow::closeTab(int index)
{
    QWidget* pane = m_tabs->widget(index);
    if (!pane)
        return;
    m_tabs->removeTab(index);
    delete pane;
    if (m_tabs->count() == 0)
        close();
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
    auto* pane = static_cast<ReaderPane*>(m_tabs->currentWidget());
    setWindowTitle(pane ? tr("%1 — PDF Organizer").arg(pane->title()) : tr("PDF Organizer"));
}

void ReaderWindow::closeEvent(QCloseEvent* event)
{
    QSettings().setValue(QStringLiteral("reader/geometry"), saveGeometry());
    const QSignalBlocker block(m_tabs);
    while (m_tabs->count() > 0) {
        QWidget* pane = m_tabs->widget(0);
        m_tabs->removeTab(0);
        delete pane;
    }
    emit currentPaneChanged(nullptr);
    event->accept();
}
