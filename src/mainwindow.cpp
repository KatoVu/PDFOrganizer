#include "mainwindow.h"

// ── Models
// ────────────────────────────────────────────────────────────────────
#include "models/foldermodel.h"
#include "models/pdfmodel.h"
#include "models/tagmodel.h"
#include "utils/pathutils.h"
#include "utils/searchfilterproxy.h"
#include "utils/updater.h"

// ── Infrastructure
// ────────────────────────────────────────────────────────────
#include "controllers/annotationstore.h"
#include "controllers/folderwatcher.h"
#include "controllers/pdfcontroller.h"
#include "controllers/tagcontroller.h"
#include "controllers/textindexer.h"
#include "database/databasemanager.h"

// ── Backend
// ───────────────────────────────────────────────────────────────────
#include "api/apiclient.h"

// ── Views
// ─────────────────────────────────────────────────────────────────────
#include "views/folderpanel.h"
#include "views/gridview.h"
#include "views/joingroupdialog.h"
#include "views/listview.h"
#include "views/readerstyle.h"
#include "utils/mentions.h"
#include "utils/pdfopener.h"
#include "utils/shortcuts.h"
#include "views/annotationlayer.h"
#include "views/askpanel.h"
#include "views/detailsection.h"
#include "views/wraptext.h"
#include "views/paperpanel.h"
#include "views/graphpanel.h"
#include "views/readerpane.h"
#include "views/readerwindow.h"
#include "views/logindialog.h"
#include "views/settingsdialog.h"
#include "views/tagmanagerdialog.h"

// ── Qt
// ────────────────────────────────────────────────────────────────────────
#include <algorithm>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QDebug>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QSaveFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringList>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

namespace {

// A file name or a path has no spaces in it, so a word-wrapping QLabel sees one
// unbreakable word — and a wrapped label's minimum width is the width of its
// widest word. Left alone, one long name sets a floor that pushes the whole
// right pane wider. Zero-width spaces give the layout somewhere to break
// without changing a single visible character.
QString breakableText(const QString &text) {
  constexpr QChar kZeroWidthSpace(0x200B);
  constexpr int kMaxRun = 12; // longest run left unbreakable, in characters

  QString out;
  out.reserve(text.size() * 2);

  int run = 0;
  for (const QChar ch : text) {
    out.append(ch);
    if (ch.isSpace()) {
      run = 0;
      continue;
    }
    ++run;
    const bool separator = ch == u'/' || ch == u'\\' || ch == u'_' ||
                           ch == u'-' || ch == u'.' || ch == u',';
    if (separator || run >= kMaxRun) {
      out.append(kZeroWidthSpace);
      run = 0;
    }
  }
  return out;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
//  Construction
// ─────────────────────────────────────────────────────────────────────────────

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
  setWindowTitle(QStringLiteral("PDF Organizer"));
  setWindowIcon(QIcon(QStringLiteral(":/icons/app.png")));
  setMinimumSize(900, 600);

  initModels();
  initControllers();
  initViews();
  initMenuBar();
  initToolBar();
  initStatusBar();
  connectSignals();

  // Load persisted data
  m_pdfCtrl->initialize();
  m_tagCtrl->initialize();

  // Restore folders into watcher
  // A folder saved inside another saved folder showed up twice and removing
  // either removed both; the outer one already covers it, so drop the inner.
  const QStringList savedFolders = m_db->loadFolders();
  for (const QString &f : savedFolders) {
    const bool nested = std::any_of(
        savedFolders.begin(), savedFolders.end(),
        [&f](const QString &other) { return other != f && isWithin(f, other); });
    if (nested)
      m_db->deleteFolder(f);
    else
      m_folderModel->addFolder(f);
  }

  // Restore window geometry + dark mode
  restoreLayout();

  // Connect to the backend once the window is up, so any sign-in sheet has a
  // parent to centre on.
  QTimer::singleShot(0, this, &MainWindow::restoreSessionOrPrompt);

  // Late enough not to compete with sign-in and the first scan.
  QTimer::singleShot(5000, this, [this]() { checkForUpdates(false); });
}

MainWindow::~MainWindow() {
  saveLayout();
  delete m_reader;
  m_db->close();
}

// ─────────────────────────────────────────────────────────────────────────────
//  Initialisation helpers
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::initModels() {
  m_pdfModel = new PdfModel(this);
  m_tagModel = new TagModel(this);
  m_folderModel = new FolderModel(this);
  m_folderTreeModel = new FolderTreeModel(this);

  m_proxy = new SearchFilterProxy(this);
  m_proxy->setSourceModel(m_pdfModel);
  m_proxy->setSortRole(PdfModel::SortRole);
}

void MainWindow::initControllers() {
  m_db = new DatabaseManager(this);
  if (!m_db->open(dbPath())) {
    QMessageBox::critical(
        this, QStringLiteral("Database Error"),
        QStringLiteral("Could not open the application database.\n") +
            dbPath());
  }

  m_api = new ApiClient(this);
  m_store = new AnnotationStore(m_db, m_api, this);

  // Only ever runs while signed in — started in onSignedIn(), stopped on
  // sign-out or session expiry. Each tick is a no-op unless the realtime
  // socket is down, so this costs nothing while push notifications are
  // flowing normally.
  m_notesPollTimer = new QTimer(this);
  m_notesPollTimer->setInterval(10000);
  connect(m_notesPollTimer, &QTimer::timeout, this,
          &MainWindow::pollNotesIfDisconnected);

  m_watcher = new FolderWatcher(this);
  m_pdfCtrl = new PdfController(m_pdfModel, m_db, m_watcher, this);
  m_tagCtrl = new TagController(m_tagModel, m_pdfModel, m_db, this);

  m_textIndexer = new TextIndexer(m_db, m_pdfModel, this);
  connect(m_pdfModel, &QAbstractItemModel::modelReset, m_textIndexer,
          &TextIndexer::schedule);
  connect(m_pdfModel, &QAbstractItemModel::rowsInserted, m_textIndexer,
          &TextIndexer::schedule);
  connect(m_pdfModel, &PdfModel::fileUpdated, m_textIndexer,
          &TextIndexer::schedule);
  m_textIndexer->schedule();

  m_textSearchDelay = new QTimer(this);
  m_textSearchDelay->setSingleShot(true);
  m_textSearchDelay->setInterval(250);
  connect(m_textSearchDelay, &QTimer::timeout, this, &MainWindow::runTextSearch);
  connect(m_textIndexer, &TextIndexer::indexed, this, [this]() {
    if (!m_proxy->searchText().isEmpty() && !m_textSearchDelay->isActive())
      m_textSearchDelay->start(1500);
  });
}

void MainWindow::initViews() {
  // ── Central splitter (3-way: folders | main view | recent) ─────────────────
  m_splitter = new QSplitter(Qt::Horizontal, this);
  m_folderPanel = new FolderPanel(m_folderTreeModel, m_tagModel, m_splitter);

  m_viewStack = new QStackedWidget(m_splitter);
  m_listView = new ListView(m_pdfModel, m_proxy, m_viewStack);
  m_gridView = new GridView(m_pdfModel, m_proxy, m_viewStack);

  m_viewStack->addWidget(m_listView); // index 0 = list
  m_viewStack->addWidget(m_gridView); // index 1 = grid

  // ── Nothing to show: an empty library, or filters that match nothing ──────
  m_emptyPage = new QWidget(m_viewStack);
  m_emptyPage->setObjectName(QStringLiteral("libraryEmpty"));
  auto *emptyOuter = new QVBoxLayout(m_emptyPage);
  auto *emptyColumn = new QWidget(m_emptyPage);
  emptyColumn->setObjectName(QStringLiteral("libraryEmpty"));
  emptyColumn->setFixedWidth(440);
  auto *emptyLayout = new QVBoxLayout(emptyColumn);
  emptyLayout->setSpacing(8);
  m_emptyTitle = new QLabel(emptyColumn);
  m_emptyTitle->setObjectName(QStringLiteral("emptyTitle"));
  m_emptyText = new QLabel(emptyColumn);
  m_emptyText->setObjectName(QStringLiteral("emptyText"));
  m_emptyText->setWordWrap(true);
  emptyLayout->addWidget(m_emptyTitle);
  emptyLayout->addWidget(m_emptyText);
  m_emptyActions = new QWidget(emptyColumn);
  auto *emptyButtons = new QHBoxLayout(m_emptyActions);
  emptyButtons->setContentsMargins(0, 8, 0, 0);
  auto *addFolderBtn = new QPushButton(QStringLiteral("Add a Folder…"), m_emptyActions);
  addFolderBtn->setObjectName(QStringLiteral("primaryButton"));
  auto *joinBtn = new QPushButton(QStringLiteral("Join with a Code…"), m_emptyActions);
  auto *openBtn = new QPushButton(QStringLiteral("Open a PDF…"), m_emptyActions);
  connect(addFolderBtn, &QPushButton::clicked, this, &MainWindow::onAddFolderRequested);
  connect(joinBtn, &QPushButton::clicked, this, &MainWindow::onJoinSharedFolder);
  connect(openBtn, &QPushButton::clicked, this, &MainWindow::chooseAndRead);
  emptyButtons->addWidget(addFolderBtn);
  emptyButtons->addWidget(joinBtn);
  emptyButtons->addWidget(openBtn);
  emptyButtons->addStretch();
  emptyLayout->addWidget(m_emptyActions);
  m_clearFiltersBtn = new QPushButton(QStringLiteral("Show All Papers"), emptyColumn);
  m_clearFiltersBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  connect(m_clearFiltersBtn, &QPushButton::clicked, this, [this]() {
    m_searchEdit->clear();
    m_folderPanel->clearTagFilter();
    m_folderPanel->showAll();
  });
  emptyLayout->addWidget(m_clearFiltersBtn);
  emptyOuter->addStretch(2);
  emptyOuter->addWidget(emptyColumn, 0, Qt::AlignHCenter);
  emptyOuter->addStretch(3);
  m_viewStack->addWidget(m_emptyPage); // index 2 = nothing to show

  m_detailPane = buildDetailPane();

  m_splitter->addWidget(m_folderPanel);
  m_splitter->addWidget(m_viewStack);
  m_splitter->addWidget(m_detailPane);

  m_splitter->setStretchFactor(0, 0);
  m_splitter->setStretchFactor(1, 1);
  m_splitter->setStretchFactor(2, 0);
  m_splitter->setCollapsible(1, false);
  m_splitter->setSizes({220, 700, 300});

  setCentralWidget(m_splitter);
}

void MainWindow::initToolBar() {
  QToolBar *tb = addToolBar(QStringLiteral("Main"));
  tb->setMovable(false);
  tb->setObjectName(QStringLiteral("mainToolBar"));
  tb->setIconSize(QSize(18, 18));
  tb->setToolButtonStyle(Qt::ToolButtonIconOnly);

  tb->addAction(m_sidebarAction);

  m_searchEdit = new QLineEdit(this);
  m_searchEdit->setObjectName(QStringLiteral("librarySearch"));
  m_searchEdit->setPlaceholderText(
      QStringLiteral("Search names, tags and the text of every paper"));
  ReaderStyle::clearButton(m_searchEdit);
  m_searchEdit->addAction(ReaderStyle::icon(ReaderStyle::Icon::Search),
                          QLineEdit::LeadingPosition);
  m_searchEdit->setMinimumWidth(280);
  m_searchEdit->setMaximumWidth(560);
  m_searchEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  tb->addWidget(m_searchEdit);

  auto *spacer = new QWidget(this);
  spacer->setObjectName(QStringLiteral("toolbarSpacer"));
  spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  tb->addWidget(spacer);

  tb->addAction(m_listAction);
  tb->addAction(m_gridAction);
  tb->addSeparator();
  tb->addAction(m_detailsAction);
}

void MainWindow::initMenuBar() {
  // ── File ──────────────────────────────────────────────────────────────────
  QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("&File"));

  QAction *openPdfAct = fileMenu->addAction(QStringLiteral("&Open PDF…"));
  Shortcuts::attach(openPdfAct, QStringLiteral("library.openPdf"));
  connect(openPdfAct, &QAction::triggered, this, &MainWindow::chooseAndRead);
  QAction *addFolderAct = fileMenu->addAction(QStringLiteral("Add &Folder…"));
  Shortcuts::attach(addFolderAct, QStringLiteral("library.addFolder"));
  connect(addFolderAct, &QAction::triggered, this,
          &MainWindow::onAddFolderRequested);

  m_joinFolderAction =
      fileMenu->addAction(QStringLiteral("&Join Shared Folder…"));
  Shortcuts::attach(m_joinFolderAction, QStringLiteral("library.join"));
  m_joinFolderAction->setStatusTip(
      QStringLiteral("Enter a share code to sync someone else's folder here"));
  connect(m_joinFolderAction, &QAction::triggered, this,
          &MainWindow::onJoinSharedFolder);

  m_deletedGroupsAction =
      fileMenu->addAction(QStringLiteral("&Deleted Groups…"));
  m_deletedGroupsAction->setStatusTip(
      QStringLiteral("Restore a group you deleted in the last 7 days"));
  connect(m_deletedGroupsAction, &QAction::triggered, this,
          &MainWindow::showDeletedGroups);

  m_exportReferencesAction =
      fileMenu->addAction(QStringLiteral("&Export References…"));
  m_exportReferencesAction->setStatusTip(
      QStringLiteral("Save a group's papers as BibTeX or RIS for a reference manager"));
  connect(m_exportReferencesAction, &QAction::triggered, this,
          &MainWindow::exportReferences);

  fileMenu->addSeparator();

  m_signInAction = fileMenu->addAction(QStringLiteral("&Sign In…"));
  connect(m_signInAction, &QAction::triggered, this, &MainWindow::promptSignIn);

  m_signOutAction = fileMenu->addAction(QStringLiteral("Sign &Out"));
  connect(m_signOutAction, &QAction::triggered, this, &MainWindow::onSignOut);

  fileMenu->addSeparator();

  QAction *quitAct = fileMenu->addAction(QStringLiteral("&Quit"));
  quitAct->setShortcut(QKeySequence::Quit);
  connect(quitAct, &QAction::triggered, this, &QWidget::close);

  // ── View ──────────────────────────────────────────────────────────────────
  QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("&View"));

  auto *viewGroup = new QActionGroup(this);
  viewGroup->setExclusive(true);
  m_listAction = viewMenu->addAction(ReaderStyle::icon(ReaderStyle::Icon::List),
                                     QStringLiteral("&List"));
  m_listAction->setCheckable(true);
  m_listAction->setChecked(true);
  Shortcuts::attach(m_listAction, QStringLiteral("library.list"));
  m_gridAction = viewMenu->addAction(ReaderStyle::icon(ReaderStyle::Icon::Grid),
                                     QStringLiteral("&Covers"));
  m_gridAction->setCheckable(true);
  Shortcuts::attach(m_gridAction, QStringLiteral("library.grid"));
  viewGroup->addAction(m_listAction);
  viewGroup->addAction(m_gridAction);
  connect(m_listAction, &QAction::triggered, this,
          &MainWindow::switchToListView);
  connect(m_gridAction, &QAction::triggered, this,
          &MainWindow::switchToGridView);

  viewMenu->addSeparator();
  m_sidebarAction = viewMenu->addAction(ReaderStyle::icon(ReaderStyle::Icon::PanelLeft),
                                        QStringLiteral("&Sidebar"));
  m_sidebarAction->setCheckable(true);
  Shortcuts::attach(m_sidebarAction, QStringLiteral("library.sidebar"));
  m_detailsAction = viewMenu->addAction(ReaderStyle::icon(ReaderStyle::Icon::PanelRight),
                                        QStringLiteral("&Details"));
  m_detailsAction->setCheckable(true);
  Shortcuts::attach(m_detailsAction, QStringLiteral("library.details"));
  connect(m_sidebarAction, &QAction::toggled, this, [this](bool on) {
    m_db->setSetting(QStringLiteral("showFolderPanel"), on);
    applyPanelVisibility(on, m_detailsAction->isChecked());
  });
  connect(m_detailsAction, &QAction::toggled, this, [this](bool on) {
    m_db->setSetting(QStringLiteral("showRecentPanel"), on);
    applyPanelVisibility(m_sidebarAction->isChecked(), on);
  });

  viewMenu->addSeparator();
  QAction *findAct = viewMenu->addAction(QStringLiteral("&Find…"));
  Shortcuts::attach(findAct, QStringLiteral("library.find"));
  connect(findAct, &QAction::triggered, this, [this]() {
    m_searchEdit->setFocus(Qt::ShortcutFocusReason);
    m_searchEdit->selectAll();
  });

  // ── Tags ──────────────────────────────────────────────────────────────────
  QMenu *tagMenu = menuBar()->addMenu(QStringLiteral("&Tags"));
  QAction *tagMgrAct = tagMenu->addAction(QStringLiteral("&Manage Tags…"));
  connect(tagMgrAct, &QAction::triggered, this, &MainWindow::openTagManager);

  // ── Tools ─────────────────────────────────────────────────────────────────
  QMenu *toolsMenu = menuBar()->addMenu(QStringLiteral("&Tools"));
  QAction *rescanAct =
      toolsMenu->addAction(QStringLiteral("&Rescan All Folders"));
  connect(rescanAct, &QAction::triggered, m_watcher, &FolderWatcher::rescanAll);

  toolsMenu->addSeparator();
  QAction *settingsAct = toolsMenu->addAction(QStringLiteral("&Settings…"));
  Shortcuts::attach(settingsAct, QStringLiteral("library.settings"));
  connect(settingsAct, &QAction::triggered, this, &MainWindow::openSettings);

  // ── Help ──────────────────────────────────────────────────────────────────
  QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("&Help"));
  QAction *dataLocAct =
      helpMenu->addAction(QStringLiteral("Show &Data Location"));
  connect(dataLocAct, &QAction::triggered, this, [this]() {
    QMessageBox::information(
        this, QStringLiteral("Data Location"),
        QStringLiteral("Application data is stored at:\n\n%1").arg(dataDir()));
  });

  helpMenu->addSeparator();
  QAction *updateAct =
      helpMenu->addAction(QStringLiteral("Check for &Updates…"));
  connect(updateAct, &QAction::triggered, this,
          [this]() { checkForUpdates(true); });
}

void MainWindow::checkForUpdates(bool manual) {
  // One check at a time; a fresh Updater per check keeps no stale release.
  if (m_updater)
    return;
  m_updater = new Updater(this);
  auto done = [this]() {
    m_updater->deleteLater();
    m_updater = nullptr;
  };

  connect(m_updater, &Updater::failed, this,
          [this, manual, done](const QString &message) {
            if (manual)
              QMessageBox::warning(this, QStringLiteral("Check for Updates"),
                                   message);
            done();
          });
  connect(m_updater, &Updater::upToDate, this, [this, manual, done]() {
    if (manual)
      QMessageBox::information(
          this, QStringLiteral("Check for Updates"),
          QStringLiteral("PDF Organizer %1 is the latest version.")
              .arg(QCoreApplication::applicationVersion()));
    done();
  });
  connect(m_updater, &Updater::updateAvailable, this, [this, done]() {
    const bool self = m_updater->canSelfInstall();
    QMessageBox box(this);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle(QStringLiteral("Update Available"));
    box.setText(QStringLiteral("PDF Organizer %1 is available. You have %2.")
                    .arg(m_updater->latestVersion(),
                         QCoreApplication::applicationVersion()));
    box.setInformativeText(
        self ? QStringLiteral("It installs in place and the app restarts.")
             : QStringLiteral("This copy can't update itself; download the "
                              "new version from the release page."));
    if (!m_updater->releaseNotes().isEmpty())
      box.setDetailedText(m_updater->releaseNotes());
    QPushButton *go = box.addButton(self ? QStringLiteral("Update Now")
                                         : QStringLiteral("Download"),
                                    QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("Later"), QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() != go) {
      done();
      return;
    }
    if (!self) {
      QDesktopServices::openUrl(m_updater->releasePage());
      done();
      return;
    }

    auto *progress = new QProgressDialog(
        QStringLiteral("Downloading PDF Organizer %1…")
            .arg(m_updater->latestVersion()),
        QString(), 0, 0, this);
    progress->setWindowTitle(QStringLiteral("Updating"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->show();
    connect(m_updater, &Updater::progress, progress,
            [progress](qint64 received, qint64 total) {
              if (total > 0) {
                progress->setMaximum(int(total / 1024));
                progress->setValue(int(received / 1024));
              }
            });
    // Replace the pre-check handlers: failures now always speak up.
    disconnect(m_updater, &Updater::failed, this, nullptr);
    connect(m_updater, &Updater::failed, this,
            [this, progress, done](const QString &message) {
              progress->deleteLater();
              QMessageBox::warning(
                  this, QStringLiteral("Update Failed"),
                  QStringLiteral("%1\n\nYour current version was left as it "
                                 "was.")
                      .arg(message));
              done();
            });
    connect(m_updater, &Updater::installed, this, [this, progress, done]() {
      progress->deleteLater();
      done();
      const auto answer = QMessageBox::question(
          this, QStringLiteral("Update Installed"),
          QStringLiteral("The update is installed. Restart PDF Organizer now?"),
          QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
      if (answer == QMessageBox::Yes) {
        Updater::requestRelaunch();
        close();
      }
    });
    m_updater->downloadAndInstall();
  });
  m_updater->check();
}

void MainWindow::initStatusBar() {
  m_statusLabel = new QLabel(QStringLiteral("0 files"), this);

  // What is happening right now, in the background. Kept apart from the scan
  // label so a scan finishing three seconds later cannot wipe out "Removing
  // report.pdf…" mid-removal.
  m_activityLabel = new QLabel(this);
  m_activityLabel->setObjectName(QStringLiteral("activityLabel"));

  m_scanLabel = new QLabel(this);
  m_scanLabel->setObjectName(QStringLiteral("scanLabel"));
  m_userLabel = new QPushButton(QStringLiteral("Sign in"), this);
  m_userLabel->setObjectName(QStringLiteral("accountButton"));
  m_userLabel->setFlat(true);
  m_userLabel->setCursor(Qt::PointingHandCursor);
  connect(m_userLabel, &QPushButton::clicked, this, [this]() {
    if (!m_api->isAuthenticated()) {
      m_signInAction->trigger();
      return;
    }
    QMenu menu(this);
    menu.addAction(m_signOutAction);
    menu.exec(m_userLabel->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
  });
  m_groupLabel = new QLabel(this);
  m_groupLabel->setObjectName(QStringLiteral("groupStatus"));
  m_groupLabel->setToolTip(QStringLiteral(
      "The group of the selected folder. Tags and notes you add are shared "
      "with it."));

  // Being out of sync is reported, never enforced: this is a button the user
  // may ignore indefinitely, sitting in the one place that is always visible
  // and never in the way.
  m_syncBanner = new QPushButton(this);
  m_syncBanner->setObjectName(QStringLiteral("syncBanner"));
  m_syncBanner->setFlat(true);
  m_syncBanner->setCursor(Qt::PointingHandCursor);
  m_syncBanner->hide();
  connect(m_syncBanner, &QPushButton::clicked, this, [this]() {
    const int groupId = mostOutOfSyncGroup();
    const ApiGroup group = groupById(groupId);
    if (!group.isValid())
      return;
    // Syncing from here selects the folder too, so the detail pane ends up
    // describing the group the user just acted on.
    const QString folder = m_db->folderForGroup(groupId);
    if (!folder.isEmpty())
      onFolderSelected(folder);
    onSyncGroup();
  });

  // ── The transfer row ──────────────────────────────────────────────────────
  // Files move here rather than behind a modal dialog. Everything about this
  // row is designed to be ignorable: it appears without stealing focus, it
  // never disables anything, and the only control on it is a way out.
  m_transferLabel = new QLabel(this);
  m_transferLabel->setObjectName(QStringLiteral("transferLabel"));
  m_transferLabel->hide();

  m_transferBar = new QProgressBar(this);
  m_transferBar->setObjectName(QStringLiteral("transferBar"));
  m_transferBar->setTextVisible(false);
  m_transferBar->setFixedWidth(120);
  m_transferBar->setFixedHeight(12);
  m_transferBar->hide();

  m_transferStop = new QPushButton(QStringLiteral("Stop"), this);
  m_transferStop->setObjectName(QStringLiteral("transferStop"));
  m_transferStop->setFlat(true);
  m_transferStop->setCursor(Qt::PointingHandCursor);
  m_transferStop->setToolTip(
      QStringLiteral("Stop after the file currently in flight. Whatever has "
                     "already transferred is kept."));
  m_transferStop->hide();
  connect(m_transferStop, &QPushButton::clicked, this, [this]() {
    if (!m_transfer.active)
      return;
    m_transfer.canceled = true;
    // The chain notices between files, so say the request landed rather than
    // leaving the button looking unpressed until the current file finishes.
    m_transferStop->setEnabled(false);
    m_transferLabel->setText(QStringLiteral("Stopping after this file…"));
  });

  // Offered for a few seconds after a folder is removed. Removal keeps every
  // record, so undoing it is just adding the folder back.
  m_undoRemoveBtn = new QPushButton(QStringLiteral("Undo"), this);
  m_undoRemoveBtn->setFlat(true);
  m_undoRemoveBtn->setCursor(Qt::PointingHandCursor);
  m_undoRemoveBtn->hide();
  connect(m_undoRemoveBtn, &QPushButton::clicked, this, [this]() {
    m_undoRemoveBtn->hide();
    if (m_undoRemovePath.isEmpty())
      return;
    m_db->saveFolder(m_undoRemovePath);
    m_folderModel->addFolder(m_undoRemovePath); // triggers watcher via signal
    showActivity(QStringLiteral("Restored '%1'")
                     .arg(QDir(m_undoRemovePath).dirName()),
                 4000);
    m_undoRemovePath.clear();
  });

  statusBar()->addWidget(m_statusLabel);
  statusBar()->addWidget(m_activityLabel, 1);
  statusBar()->addWidget(m_undoRemoveBtn);
  statusBar()->addPermanentWidget(m_transferLabel);
  statusBar()->addPermanentWidget(m_transferBar);
  statusBar()->addPermanentWidget(m_transferStop);
  statusBar()->addPermanentWidget(m_syncBanner);
  statusBar()->addPermanentWidget(m_scanLabel);
  statusBar()->addPermanentWidget(m_groupLabel);
  statusBar()->addPermanentWidget(m_userLabel);
}

// ─────────────────────────────────────────────────────────────────────────────
//  Transfers running in the background
// ─────────────────────────────────────────────────────────────────────────────

bool MainWindow::beginTransfer(int groupId, const QString &groupName,
                               const QString &phase, int total) {
  // The guard that makes a mashed Sync button harmless. One bar can describe
  // one transfer, and a second run over the same files would only race the
  // first, so the answer is to say what is already happening.
  if (m_transfer.active) {
    showActivity(QStringLiteral("Already %1 in '%2' — %3 of %4 done")
                     .arg(m_transfer.phase.toLower(), m_transfer.groupName)
                     .arg(m_transfer.done)
                     .arg(m_transfer.total),
                 6000);
    return false;
  }

  m_transfer = Transfer{};
  m_transfer.active = true;
  m_transfer.groupId = groupId;
  m_transfer.groupName = groupName;
  m_transfer.phase = phase;
  m_transfer.total = total;

  m_transferStop->setEnabled(true);
  m_transferLabel->show();
  m_transferBar->show();
  m_transferStop->show();
  updateTransferRow();
  return true;
}

void MainWindow::stepTransfer(const QString &phase, const QString &detail,
                              int done) {
  if (!m_transfer.active)
    return;
  m_transfer.phase = phase;
  m_transfer.detail = detail;
  m_transfer.done = m_transfer.base + done;
  updateTransferRow();
}

void MainWindow::endTransfer() {
  m_transfer = Transfer{};
  m_transferLabel->hide();
  m_transferBar->hide();
  m_transferStop->hide();
  // The title carries the transfer while it runs; hand it back to whatever the
  // sync indicators want to say about the folders now that it is over.
  updateSyncIndicators();
}

void MainWindow::updateTransferRow() {
  if (!m_transfer.active)
    return;

  const bool up = m_transfer.phase.startsWith(QLatin1String("Upload"));
  QString text = QStringLiteral("%1 %2 in '%3'")
                     .arg(up ? QStringLiteral("↑") : QStringLiteral("↓"),
                          m_transfer.phase.toLower(), m_transfer.groupName);
  if (!m_transfer.detail.isEmpty())
    text += QStringLiteral(" — %1").arg(m_transfer.detail);
  m_transferLabel->setText(text);
  m_transferLabel->setToolTip(
      QStringLiteral("%1 of %2 file(s). You can carry on working; this "
                     "finishes on its own.")
          .arg(m_transfer.done)
          .arg(m_transfer.total));

  m_transferBar->setRange(0, qMax(1, m_transfer.total));
  m_transferBar->setValue(m_transfer.done);

  // A minimised window should still be able to say how far along it is.
  setWindowTitle(QStringLiteral("PDF Organizer  —  %1 %2/%3")
                     .arg(m_transfer.phase)
                     .arg(m_transfer.done)
                     .arg(m_transfer.total));
}

void MainWindow::showActivity(const QString &message, int autoClearMs) {
  if (!m_activityLabel)
    return;
  m_activityLabel->setText(message);

  if (autoClearMs <= 0)
    return;
  // Only clear if this is still the message on screen — a later activity that
  // started in the meantime owns the label now.
  QTimer::singleShot(autoClearMs, m_activityLabel, [this, message]() {
    if (m_activityLabel->text() == message)
      m_activityLabel->clear();
  });
}

void MainWindow::clearActivity() {
  if (m_activityLabel)
    m_activityLabel->clear();
}

// ─────────────────────────────────────────────────────────────────────────────
//  Signal wiring
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::connectSignals() {
  // Search
  connect(m_searchEdit, &QLineEdit::textChanged, this,
          &MainWindow::onSearchTextChanged);

  // Folder panel → controller / model
  connect(m_folderPanel, &FolderPanel::addFolderRequested, this,
          &MainWindow::onAddFolderRequested);
  connect(m_folderPanel, &FolderPanel::removeFolderRequested, this,
          &MainWindow::onRemoveFolderRequested);
  connect(m_folderPanel, &FolderPanel::folderSelected, this,
          &MainWindow::onFolderSelected);
  connect(m_folderPanel, &FolderPanel::tagsSelected, m_proxy,
          &SearchFilterProxy::setActiveTags);
  connect(m_folderPanel, &FolderPanel::joinRequested, this,
          &MainWindow::onJoinSharedFolder);
  connect(m_folderPanel, &FolderPanel::openPdfRequested, this,
          &MainWindow::chooseAndRead);
  connect(m_folderPanel, &FolderPanel::collectionSelected, this,
          [this](SearchFilterProxy::Collection collection) {
            onFolderSelected(QString());
            m_proxy->setCollection(collection);
            updateStatusBar();
          });

  // List view
  connect(m_listView, &ListView::fileActivated, this,
          &MainWindow::onFileActivated);
  connect(m_listView, &ListView::fileSelected, this,
          &MainWindow::onFileSelected);
  connect(m_listView, &ListView::editTagsRequested, this,
          &MainWindow::onEditTagsRequested);
  connect(m_listView, &ListView::removeFileRequested, this,
          &MainWindow::onRemoveFileRequested);
  connect(m_listView, &ListView::renameFileRequested, this,
          &MainWindow::onRenameFileRequested);
  connect(m_listView, &ListView::thumbnailNeeded, m_pdfCtrl,
          &PdfController::requestThumbnail);

  // Grid view
  connect(m_gridView, &GridView::fileActivated, this,
          &MainWindow::onFileActivated);
  connect(m_gridView, &GridView::fileSelected, this,
          &MainWindow::onFileSelected);
  connect(m_gridView, &GridView::editTagsRequested, this,
          &MainWindow::onEditTagsRequested);
  connect(m_gridView, &GridView::removeFileRequested, this,
          &MainWindow::onRemoveFileRequested);
  connect(m_gridView, &GridView::renameFileRequested, this,
          &MainWindow::onRenameFileRequested);
  connect(m_gridView, &GridView::thumbnailNeeded, m_pdfCtrl,
          &PdfController::requestThumbnail);


  // PDF controller
  connect(m_pdfCtrl, &PdfController::pdfOpened, this, &MainWindow::onPdfOpened);
  connect(m_pdfCtrl, &PdfController::errorOccurred, this,
          [this](const QString &msg) {
            QMessageBox::warning(this, QStringLiteral("Error"), msg);
          });

  // Model → status bar
  connect(m_pdfModel, &QAbstractItemModel::modelReset, this,
          &MainWindow::updateStatusBar);
  connect(m_pdfModel, &QAbstractItemModel::rowsInserted, this,
          &MainWindow::updateStatusBar);
  connect(m_pdfModel, &QAbstractItemModel::rowsRemoved, this,
          &MainWindow::updateStatusBar);

  // Scan status
  connect(m_watcher, &FolderWatcher::scanFinished, this,
          &MainWindow::onScanFinished);

  // Folder model ↔ watcher
  connect(m_folderModel, &FolderModel::folderAdded, m_watcher,
          &FolderWatcher::addRootFolder);
  connect(m_folderModel, &FolderModel::folderRemoved, m_watcher,
          &FolderWatcher::removeRootFolder);

  // Folder model ↔ tree model (for sidebar hierarchy display)
  connect(m_folderModel, &FolderModel::folderAdded, m_folderTreeModel,
          &FolderTreeModel::addRootFolder);
  connect(m_folderModel, &FolderModel::folderRemoved, m_folderTreeModel,
          &FolderTreeModel::removeRootFolder);

  // Backend — any failure without a dedicated handler surfaces as a modal.
  connect(m_api, &ApiClient::errorOccurred, this, &MainWindow::onApiError);
  connect(m_api, &ApiClient::sessionExpired, this,
          &MainWindow::onSessionExpired);
  // Each refresh hands out a new refresh token; store it so a long-running
  // session doesn't come back on the original sign-in token after 30 days.
  connect(m_api, &ApiClient::authenticatedChanged, this, [this](bool signedIn) {
    if (signedIn)
      saveSession();
  });
  const auto sendPendingNotes = [this]() {
    if (!m_api->isAuthenticated())
      return;
    for (const QString &uuid : m_db->filesWithPendingAnnotations())
      m_store->sync(uuid);
  };
  connect(m_api, &ApiClient::authenticatedChanged, this, sendPendingNotes);
  connect(m_api, &ApiClient::backOnline, this, sendPendingNotes);
  connect(m_store, &AnnotationStore::changed, this, [this](const QString &uuid) {
    if (!m_selectedFilePath.isEmpty() && uuid == m_db->fileUuid(m_selectedFilePath))
      drawNotes();
    const QString path = m_db->pathForUuid(uuid);
    if (!path.isEmpty())
      refreshPendingMetaMarks(groupFolderFor(path));
  });
  connect(m_store, &AnnotationStore::problem, this, [this](const QString &message) {
    QWidget *parent = m_reader && m_reader->isActiveWindow()
                          ? static_cast<QWidget *>(m_reader)
                          : static_cast<QWidget *>(this);
    auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Notes"),
                                message, QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
  });
  // Someone else changed something shared, so this machine's ahead/behind
  // counts are stale — the indicators say so without anyone clicking anything.
  connect(m_api, &ApiClient::remoteEvent, this, &MainWindow::onRemoteEvent);
  // The realtime socket just came back after a drop — whatever this device
  // queued while it (or the network under it) was down may now be able to go
  // up. reconcileFolderGroups() is the same entry point sign-in already uses
  // for this, and is cheap to call again when there is nothing new to do.
  connect(m_api, &ApiClient::backOnline, this,
          &MainWindow::reconcileFolderGroups);

  // A tag going away is the one vocabulary change that can leave the UI lying:
  // the chip disappears but the filter behind it does not, so the file list
  // silently empties with nothing left on screen to untick. Whichever route the
  // deletion arrived by — the tag manager here, or a teammate's over the
  // WebSocket — it lands in applyRemoteVocabulary, so it is handled once.
  connect(m_tagCtrl, &TagController::vocabularyShrank, this,
          [this](const QStringList &removed) {
            m_folderPanel->clearTagFilter();
            refreshDetailPane();
            updateStatusBar();
            showActivity(
                removed.size() == 1
                    ? QStringLiteral("Tag '%1' was deleted — tag filter cleared")
                          .arg(removed.first())
                    : QStringLiteral(
                          "%1 tags were deleted — tag filter cleared")
                          .arg(removed.size()),
                6000);
          });

  // Tag model changes → refresh folder panel chips
  connect(m_tagModel, &QAbstractItemModel::modelReset, m_folderPanel,
          &FolderPanel::refresh);
  connect(m_tagModel, &QAbstractItemModel::rowsInserted, m_folderPanel,
          &FolderPanel::refresh);
  connect(m_tagModel, &QAbstractItemModel::rowsRemoved, m_folderPanel,
          &FolderPanel::refresh);
}

// ─────────────────────────────────────────────────────────────────────────────
//  Slots
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::showCurrentView() {
  if (m_proxy->rowCount() > 0) {
    m_viewStack->setCurrentIndex(m_gridAction->isChecked() ? 1 : 0);
    return;
  }
  const bool empty = m_pdfModel->totalCount() == 0;
  m_emptyTitle->setText(empty ? QStringLiteral("Your library is empty")
                              : QStringLiteral("No papers here"));
  if (empty)
    m_emptyText->setText(QStringLiteral(
        "Add a folder of PDFs and every paper in it shows up here, kept in "
        "sync as files come and go. Have a share code from your group? Join "
        "their folder instead."));
  else if (!m_proxy->searchText().isEmpty())
    m_emptyText->setText(
        QStringLiteral("Nothing matches “%1” in names, tags or text here.")
            .arg(m_proxy->searchText()));
  else if (m_proxy->collection() == SearchFilterProxy::Collection::Recent &&
           m_proxy->activeTags().isEmpty())
    m_emptyText->setText(QStringLiteral(
        "Papers you open show up here for 30 days."));
  else if (m_proxy->collection() == SearchFilterProxy::Collection::Unread &&
           m_proxy->activeTags().isEmpty())
    m_emptyText->setText(QStringLiteral("You have opened every paper here."));
  else
    m_emptyText->setText(QStringLiteral(
        "Nothing in this view matches the folder, tags or list you picked."));
  m_emptyActions->setVisible(empty);
  m_clearFiltersBtn->setVisible(!empty);
  m_viewStack->setCurrentIndex(2);
}

void MainWindow::switchToListView() {
  m_listAction->setChecked(true);
  showCurrentView();
  m_db->setSetting(QStringLiteral("defaultView"), QStringLiteral("list"));
}

void MainWindow::switchToGridView() {
  m_gridAction->setChecked(true);
  showCurrentView();
  m_gridView->triggerThumbnailLoad();
  m_db->setSetting(QStringLiteral("defaultView"), QStringLiteral("grid"));
}

void MainWindow::onAddFolderRequested() {
  const QString dir = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Select Folder to Watch"),
      QStandardPaths::writableLocation(QStandardPaths::HomeLocation));

  if (dir.isEmpty())
    return;

  const QStringList roots = m_folderModel->allFolders();
  for (const QString &root : roots) {
    if (isWithin(dir, root)) {
      QMessageBox::information(
          this, QStringLiteral("Already Added"),
          dir == root ? QStringLiteral("This folder is already being watched.")
                      : QStringLiteral("This folder is already included in "
                                       "'%1'.")
                            .arg(QDir(root).dirName()));
      return;
    }
  }

  // Watched folders inside the new one are now covered by it. Only the root
  // entry goes — their files, tags and groups are keyed by path and stay.
  // Removed before adding so the watcher re-watches them under the new root.
  for (const QString &root : roots) {
    if (isWithin(root, dir)) {
      m_db->deleteFolder(root);
      m_folderModel->removeFolder(root);
    }
  }

  m_db->saveFolder(dir);
  m_folderModel->addFolder(dir); // triggers watcher via signal

  // The group is created once the scan confirms there is at least one PDF —
  // see onScanFinished. Nothing to do here but say so.
  if (m_api->isAuthenticated()) {
    m_scanLabel->setText(
        QStringLiteral("Scanning %1…").arg(groupNameForFolder(dir)));
  }
}

void MainWindow::onRemoveFolderRequested(const QString &path) {
  // One watched root now spans many groups — its own directory plus every
  // subdirectory that held a PDF — so all of them are in scope here.
  QStringList affected;
  QList<int> groups;
  for (const QString &folder : m_db->mappedFolders()) {
    if (!isWithin(folder, path))
      continue;
    affected << folder;
    const ApiGroup group = groupById(m_db->folderGroupId(folder));
    if (group.isValid() && !group.isPersonal && !groups.contains(group.id))
      groups << group.id;
  }

  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Remove Folder"));
  dlg.setMinimumWidth(440);
  auto *layout = new QVBoxLayout(&dlg);

  auto *question = new QLabel(
      QStringLiteral("Stop watching '%1'?\n\nThe files on disk are untouched, "
                     "and tags and group links are kept: add the folder again "
                     "to pick up where you left off.")
          .arg(path),
      &dlg);
  question->setWordWrap(true);
  layout->addWidget(question);

  // Removing the folder locally says nothing about the shared groups, so
  // leaving them is opt-in and off by default. Leaving never takes a group from
  // anyone else: an owner hands it to the longest-standing member, and a group
  // only goes when its last member leaves — and even then can be restored.
  QCheckBox *alsoLeave = nullptr;
  if (!groups.isEmpty()) {
    alsoLeave = new QCheckBox(
        QStringLiteral("Also leave the %1 shared group(s) from this folder")
            .arg(groups.size()),
        &dlg);
    alsoLeave->setChecked(false);
    alsoLeave->setToolTip(QStringLiteral(
        "Other members keep the group, its tags and notes. If you own it, "
        "ownership passes to the longest-standing member. A group you are the "
        "last member of can be restored for 7 days."));
    layout->addWidget(alsoLeave);
  }

  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Cancel, Qt::Horizontal, &dlg);
  auto *confirm = buttons->addButton(QStringLiteral("Stop Watching"),
                                     QDialogButtonBox::AcceptRole);
  connect(confirm, &QPushButton::clicked, &dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  layout->addWidget(buttons);

  if (dlg.exec() != QDialog::Accepted)
    return;

  const bool leaveGroups = alsoLeave && alsoLeave->isChecked();

  // Hide this folder's PDFs. Their rows, tags and identities stay, so the same
  // files come back as they were if the folder is added again.
  const QList<PdfFile> allFiles = m_pdfModel->allFiles();
  for (const PdfFile &f : allFiles) {
    if (isWithin(f.folderPath, path)) {
      m_pdfModel->removeFile(f.filePath);
      m_db->deleteFile(f.filePath, /*keepIdentity=*/true);
    }
  }

  m_db->markFolderRemoved(path);
  m_folderModel->removeFolder(path); // triggers watcher via signal

  if (isWithin(m_selectedFilePath, path)) {
    m_selectedFilePath.clear();
    m_members.clear();
  }
  if (isWithin(m_selectedFolderPath, path))
    m_selectedFolderPath.clear();

  if (leaveGroups) {
    // A group left is no longer this folder's: forget the link so coming back
    // does not try to reattach to a group we are not in. Except where we were
    // the last member: that group is only pending deletion, and keeping the
    // link lets a restore re-attach the folder.
    for (const QString &folder : affected) {
      const ApiGroup group = groupById(m_db->folderGroupId(folder));
      if (!(group.isOwner() && group.memberCount <= 1))
        m_db->forgetFolderGroup(folder);
    }
    const int myId = m_api->currentUser().id;
    for (const int groupId : groups)
      m_api->removeMember(groupId, myId, [this]() { reloadGroups(); },
                          [this](const ApiError &error) { showError(error); });
  }

  m_undoRemovePath = path;
  m_undoRemoveBtn->show();
  const QString message =
      QStringLiteral("Stopped watching '%1'").arg(QDir(path).dirName());
  showActivity(message, 10000);
  QTimer::singleShot(10000, m_undoRemoveBtn, [this, path]() {
    if (m_undoRemovePath == path) {
      m_undoRemoveBtn->hide();
      m_undoRemovePath.clear();
    }
  });

  refreshDetailPane();
  // These folders no longer have anything to be behind on.
  refreshAllSyncCounts(true);
}

void MainWindow::chooseAndRead() {
  ensureReader();
  m_reader->chooseFiles();
  if (!m_reader->panes().isEmpty()) {
    m_reader->show();
    m_reader->raise();
    m_reader->activateWindow();
  }
}

void MainWindow::ensureReader() {
  if (m_reader)
    return;
  m_reader = new ReaderWindow(m_db);
  connect(m_reader, &ReaderWindow::paneOpened, this, [this](ReaderPane *pane) {
    m_pdfCtrl->recordOpened(pane->filePath());
    const QString uuid = m_db->ensureFileUuid(pane->filePath());
    if (uuid.isEmpty())
      return;
    auto *layer = new AnnotationLayer(pane, m_store, m_api, uuid);
    // A group is a folder, so the papers an @mention offers are this file's
    // neighbours, or the whole library when it has none.
    layer->setPapers([this, path = pane->filePath()] {
      const QString folder = QFileInfo(path).absolutePath();
      QList<PaperRef> group;
      QList<PaperRef> library;
      for (const PdfFile &file : m_db->loadAllFiles()) {
        if (file.filePath == path)
          continue;
        const PaperRef ref{file.fileName, Mentions::slugFor(file.fileName),
                           file.filePath};
        (QFileInfo(file.filePath).absolutePath() == folder ? group : library)
            << ref;
      }
      return group.isEmpty() ? library : group;
    });
    auto *ask = new AskPanel(pane, m_store, m_db, uuid);
    connect(ask, &AskPanel::setupRequested, this, [this, pane] {
      openSettingsAt(int(SettingsDialog::Page::Ai), pane->window());
    });
    new PaperPanel(pane, m_store, m_api, m_db, uuid);
    new GraphPanel(pane, m_store, m_api, m_db, uuid);
  });
  connect(m_reader, &ReaderWindow::currentPaneChanged, this,
          [this](ReaderPane *pane) {
            const AnnotationStore::Target target =
                pane ? m_store->targetFor(m_db->fileUuid(pane->filePath()))
                     : AnnotationStore::Target{};
            m_api->setViewing(target.groupId, target.remoteFileId);
          });
  connect(m_reader, &ReaderWindow::libraryRequested, this,
          &MainWindow::showLibrary);
  connect(m_reader, &ReaderWindow::lastTabClosed, this, [this] {
    // Opened from the library, the reader goes away with its last paper;
    // used on its own, it stays open on its start page.
    if (isVisible())
      m_reader->close();
    else
      m_reader->showStart();
  });
}

void MainWindow::openInReader(const QStringList &paths, bool readerOnly) {
  m_readerOnly = readerOnly && !isVisible();
  ensureReader();
  for (const QString &path : paths)
    m_reader->open(path);
  if (m_reader->panes().isEmpty())
    m_reader->showStart();
  m_reader->show();
  m_reader->raise();
  m_reader->activateWindow();
}

void MainWindow::showLibrary() {
  const bool first = m_readerOnly;
  m_readerOnly = false;
  show();
  raise();
  activateWindow();
  if (first && !m_api->isAuthenticated() &&
      m_db->getSetting(QStringLiteral("refreshToken")).toString().isEmpty())
    QTimer::singleShot(0, this, &MainWindow::promptSignIn);
}

void MainWindow::onFileActivated(const QString &filePath) {
  ensureReader();
  ReaderPane *pane = m_reader->open(filePath);
  if (m_proxy->matchedOnlyByText(filePath))
    pane->search(m_proxy->searchText());
  m_reader->show();
  m_reader->raise();
  m_reader->activateWindow();
}

void MainWindow::onFileSelected(const QString &filePath) {
  m_selectedFilePath = filePath;
  m_members.clear();
  refreshDetailPane();
}

void MainWindow::onFolderSelected(const QString &folderPath) {
  m_proxy->setCollection(SearchFilterProxy::Collection::All);
  m_proxy->setFolderFilter(folderPath);
  m_selectedFolderPath = folderPath;

  // Picking a folder means asking about *that* folder, so a file selected
  // somewhere else must stop deciding which group is shown. A file inside the
  // folder is left alone: it names the same group and carries notes with it.
  if (!m_selectedFilePath.isEmpty()) {
    const QString fileFolder = groupFolderFor(m_selectedFilePath);
    if (folderPath.isEmpty() || fileFolder != folderPath) {
      m_selectedFilePath.clear();
      m_members.clear();
    }
  }

  refreshDetailPane();
}

void MainWindow::onEditTagsRequested(const QString &filePath) {
  const PdfFile f = m_pdfModel->fileByPath(filePath);
  if (!f.isValid())
    return;

  // Tags are edited against the local mirror regardless of group/login state
  // — groupId may be -1, and pushFileTags() already knows how to queue an
  // edit rather than lose it when that's the case.
  const int groupId = activeGroupId();

  // Build a simple tag-assignment dialog
  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Edit Tags — %1").arg(f.fileName));
  dlg.setMinimumWidth(320);

  auto *layout = new QVBoxLayout(&dlg);
  const QString labelText =
      groupId >= 0
          ? QStringLiteral("Tags for this file in '%1':").arg(activeGroup().name)
          : QStringLiteral(
                "Tags for this file — not yet shared with a group; they'll "
                "go up once '%1' finishes syncing:")
                .arg(groupNameForFolder(groupFolderFor(filePath)));
  layout->addWidget(new QLabel(labelText, &dlg));

  auto *listWidget = new QListWidget(&dlg);
  const QStringList allTags = m_tagModel->allTags();
  for (const QString &tag : allTags) {
    auto *item = new QListWidgetItem(tag, listWidget);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(f.hasTag(tag) ? Qt::Checked : Qt::Unchecked);
  }
  layout->addWidget(listWidget);

  auto *newTagEdit = new QLineEdit(&dlg);
  newTagEdit->setPlaceholderText(QStringLiteral("Add a new tag…"));
  layout->addWidget(newTagEdit);

  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
  connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  layout->addWidget(buttons);

  if (dlg.exec() != QDialog::Accepted)
    return;

  QStringList selected;
  for (int i = 0; i < listWidget->count(); ++i) {
    auto *item = listWidget->item(i);
    if (item->checkState() == Qt::Checked)
      selected << item->text();
  }
  const QString extra = newTagEdit->text().trimmed();
  if (!extra.isEmpty() && !selected.contains(extra, Qt::CaseInsensitive))
    selected << extra;

  // On screen straight away. Tagging is an edit the user made, not a request
  // they submitted, so the UI agrees with them before the network is involved
  // at all — and pushFileTags reconciles it with whatever actually landed.
  m_db->setFileTags(f.id, selected);
  m_tagCtrl->applyRemoteFileTags(filePath, selected);
  refreshDetailPane();

  pushFileTags(groupId, filePath, f.id, selected);
}

// ─────────────────────────────────────────────────────────────────────────────
//  Tags and notes, which are not a sync
// ─────────────────────────────────────────────────────────────────────────────

int MainWindow::knownRemoteFileId(int groupId, const QString &filePath) {
  if (groupId < 0 || filePath.isEmpty())
    return -1;
  const QString uuid = m_db->fileUuid(filePath);
  if (uuid.isEmpty())
    return -1;
  return m_db->remoteFileId(groupId, uuid);
}

void MainWindow::pushFileTags(int groupId, const QString &filePath,
                              int localFileId, const QStringList &tags) {
  // Held here until the file itself reaches the group. Note what is *not*
  // happening: the file is not registered, nothing is uploaded, and the Sync
  // button does not light up. A tag is not a reason to move a PDF.
  const auto queue = [this, localFileId, filePath]() {
    m_db->setPendingTags(localFileId, true);
    m_pdfModel->setPendingMeta(filePath, true);
  };

  if (groupId < 0 || !m_api->isAuthenticated()) {
    queue();
    showActivity(QStringLiteral("Tags saved on this machine — they go up with "
                                "this file on the next sync"),
                 6000);
    return;
  }

  const int remoteFileId = knownRemoteFileId(groupId, filePath);
  if (remoteFileId < 0) {
    queue();
    showActivity(QStringLiteral("Tags saved on this machine — '%1' has not "
                                "been shared with the group yet")
                     .arg(QFileInfo(filePath).fileName()),
                 6000);
    return;
  }

  // Pending until the server confirms, so a reply that never comes leaves the
  // edit queued rather than lost.
  queue();
  showActivity(QStringLiteral("Saving tags for %1…")
                   .arg(QFileInfo(filePath).fileName()));

  m_api->setFileTags(
      groupId, remoteFileId, tags,
      [this, localFileId, filePath](const QList<ApiTag> &applied) {
        m_db->setPendingTags(localFileId, false);
        m_pdfModel->setPendingMeta(filePath, false);

        // What the server holds, which is not always what was sent: a teammate
        // may have added one in the same moment.
        QStringList names;
        for (const ApiTag &tag : applied)
          names << tag.name;
        m_tagCtrl->applyRemoteFileTags(filePath, names);
        reloadTagVocabulary();
        if (filePath == m_selectedFilePath)
          refreshDetailPane();
        showActivity(QStringLiteral("✓ Tags saved"), 4000);
      },
      [this, filePath](const ApiError &error) {
        // Still on this machine, still on screen, still going up with the next
        // sync — so an unreachable server is worth a line, not a modal.
        showActivity(QStringLiteral("Tags for %1 saved here — they go up on "
                                    "the next sync")
                         .arg(QFileInfo(filePath).fileName()),
                     8000);
        if (!error.isNetworkFailure())
          showError(error);
      });
}

void MainWindow::pushTagVocabularyOp(const QString &folderPath, TagVocabOp op,
                                     const QString &tagName,
                                     const QString &newName) {
  static const auto opName = [](TagVocabOp o) {
    switch (o) {
    case TagVocabOp::Create:
      return QStringLiteral("create");
    case TagVocabOp::Rename:
      return QStringLiteral("rename");
    case TagVocabOp::Delete:
      return QStringLiteral("delete");
    }
    return QString();
  };

  const int groupId = groupIdForFolder(folderPath);
  const auto queue = [this, folderPath, op, tagName, newName]() {
    m_db->queuePendingTagOp(folderPath, opName(op), tagName, newName);
  };

  if (groupId < 0 || !m_api->isAuthenticated()) {
    queue();
    showActivity(QStringLiteral("Tag change saved on this machine — it goes "
                                "up once '%1' is shared")
                     .arg(groupNameForFolder(folderPath)),
                 6000);
    return;
  }

  const auto onFail = [this, queue](const ApiError &error) {
    queue();
    showActivity(
        QStringLiteral("Tag change saved here — it goes up on the next sync"),
        8000);
    if (!error.isNetworkFailure())
      showError(error);
  };

  if (op == TagVocabOp::Create) {
    m_api->createTag(
        groupId, tagName,
        [this](const ApiTag &) { showActivity(QStringLiteral("✓ Tag saved"), 4000); },
        onFail);
    return;
  }

  // Rename/delete: the local mirror has no stored server-side id for a
  // group's tag, so it is resolved by name against the group's current
  // vocabulary first — the same lazy-by-name shape resolveRemoteFile() uses
  // for files.
  m_api->listGroupTags(
      groupId,
      [this, groupId, op, tagName, newName, onFail](const QList<ApiTag> &tags) {
        int foundId = -1;
        for (const ApiTag &t : tags) {
          if (t.name.compare(tagName, Qt::CaseInsensitive) == 0) {
            foundId = t.id;
            break;
          }
        }
        if (foundId < 0) {
          // Not on the server under this name — a teammate already renamed
          // or deleted it, or this device's record is stale. Nothing to
          // force; the next reloadTagVocabulary() corrects the local mirror.
          showActivity(QStringLiteral("Tag change had nothing to apply — "
                                      "vocabulary already up to date"),
                       6000);
          return;
        }
        if (op == TagVocabOp::Rename)
          m_api->renameTag(
              groupId, foundId, newName,
              [this](const ApiTag &) {
                showActivity(QStringLiteral("✓ Tag renamed"), 4000);
              },
              onFail);
        else
          m_api->deleteTag(
              groupId, foundId,
              [this]() { showActivity(QStringLiteral("✓ Tag deleted"), 4000); },
              onFail);
      },
      onFail);
}

QString MainWindow::localPathForRemoteFile(int groupId, int remoteFileId) {
  if (groupId < 0 || remoteFileId < 0)
    return {};
  return m_db->pathForRemoteFile(groupId, remoteFileId);
}

void MainWindow::refreshRemoteFileTags(int groupId, int remoteFileId) {
  const QString filePath = localPathForRemoteFile(groupId, remoteFileId);
  if (filePath.isEmpty())
    return;

  m_api->listFileTags(groupId, remoteFileId,
                      [this, filePath](const QList<ApiTag> &tags) {
                        QStringList names;
                        for (const ApiTag &tag : tags)
                          names << tag.name;
                        m_tagCtrl->applyRemoteFileTags(filePath, names);
                        if (filePath == m_selectedFilePath)
                          refreshDetailPane();
                      });
}

void MainWindow::onRenameFileRequested(const QString &filePath) {
  const QFileInfo info(filePath);
  bool ok = false;
  const QString name = QInputDialog::getText(
      this, QStringLiteral("Rename PDF"), QStringLiteral("New name:"),
      QLineEdit::Normal, info.completeBaseName(), &ok);
  if (!ok)
    return;

  QString error;
  const QString newPath = m_pdfCtrl->renameFile(filePath, name, &error);
  if (newPath.isEmpty()) {
    QMessageBox::warning(this, QStringLiteral("Rename PDF"), error);
    return;
  }
  if (m_selectedFilePath == filePath)
    m_selectedFilePath = newPath;
  // The group learns the new name when the folder watcher's rescan
  // re-registers the file (its registered hash was just cleared).
}

void MainWindow::onRemoveFileRequested(const QString &filePath) {
  const PdfFile file = m_pdfModel->fileByPath(filePath);
  if (!file.isValid())
    return;

  // Asking twice for the same file would send a second removal for something
  // already on its way out, and the second one would fail with "no such file".
  if (m_removingFiles.contains(filePath)) {
    showActivity(
        QStringLiteral("'%1' is already being removed…").arg(file.fileName),
        4000);
    return;
  }

  const QString folderPath = groupFolderFor(filePath);
  const int groupId = groupIdForFolder(folderPath);
  const ApiGroup group = groupById(groupId);
  const QString uuid = m_db->fileUuid(filePath);
  const int remoteFileId = (groupId >= 0 && !uuid.isEmpty())
                               ? m_db->remoteFileId(groupId, uuid)
                               : -1;

  if (!group.isValid() || remoteFileId < 0) {
    QMessageBox::information(
        this, QStringLiteral("Not Shared Yet"),
        QStringLiteral("'%1' is not in a group yet, so there is nothing to "
                       "remove from one. Sign in and sync the folder first, or "
                       "delete the file in your file manager to get rid of "
                       "your own copy.")
            .arg(file.fileName));
    return;
  }

  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Remove From Group"));
  dlg.setMinimumWidth(460);
  auto *layout = new QVBoxLayout(&dlg);

  auto *body = new QLabel(
      QStringLiteral(
          "Remove '%1' from '%2'?\n\nIt stops being listed for every member of "
          "the group, along with the notes and tags it has there. The copies "
          "other members already have on their own machines are untouched.")
          .arg(file.fileName, group.name),
      &dlg);
  body->setWordWrap(true);
  layout->addWidget(body);

  // The distinction the whole dialog exists to make: a PDF that merely
  // disappears from the folder is a download waiting to happen, and only this
  // removal is a decision about shared state.
  auto *note = new QLabel(
      QStringLiteral(
          "Deleting a PDF in your file manager never does this — the "
          "next sync downloads it again. Only removing it here "
          "takes it out of the group."),
      &dlg);
  note->setWordWrap(true);
  note->setStyleSheet(QStringLiteral("color: #8a8d95; font-size: 8pt;"));
  layout->addWidget(note);

  auto *purge = new QCheckBox(
      QStringLiteral("Also delete the stored copy from cloud storage"), &dlg);
  purge->setEnabled(group.isOwner());
  purge->setToolTip(
      group.isOwner()
          ? QStringLiteral("Destroys the uploaded file for everyone. This "
                           "cannot be undone.")
          : QStringLiteral("Only '%1's owner can delete the stored copy.")
                .arg(group.name));
  layout->addWidget(purge);

  auto *warning = new QLabel(
      QStringLiteral(
          "⚠ Deleting the stored copy cannot be undone. Members who do not "
          "already hold this file will not be able to download it again. If "
          "another group shares the same file, the stored copy is kept and "
          "only this group loses it."),
      &dlg);
  warning->setWordWrap(true);
  warning->setStyleSheet(QStringLiteral("color: #c0392b;"));
  warning->setVisible(false);
  layout->addWidget(warning);
  connect(purge, &QCheckBox::toggled, warning, &QLabel::setVisible);

  auto *deleteLocal =
      new QCheckBox(QStringLiteral("Also delete my local copy from %1")
                        .arg(QDir::toNativeSeparators(folderPath)),
                    &dlg);
  layout->addWidget(deleteLocal);

  // Keeping the local copy is a real choice, but not a quiet one: this folder
  // *is* the group, so the next scan hands the file straight back to it.
  auto *keepNote = new QLabel(
      QStringLiteral(
          "If you keep your local copy, the next scan of this folder "
          "adds the file back to the group."),
      &dlg);
  keepNote->setWordWrap(true);
  keepNote->setStyleSheet(QStringLiteral("color: #8a8d95; font-size: 8pt;"));
  layout->addWidget(keepNote);
  connect(deleteLocal, &QCheckBox::toggled, keepNote,
          [keepNote](bool checked) { keepNote->setVisible(!checked); });

  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Cancel, Qt::Horizontal, &dlg);
  auto *confirm = buttons->addButton(QStringLiteral("Remove"),
                                     QDialogButtonBox::AcceptRole);
  connect(confirm, &QPushButton::clicked, &dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  layout->addWidget(buttons);

  if (dlg.exec() != QDialog::Accepted)
    return;

  const bool alsoPurge = purge->isChecked();
  const bool alsoDeleteLocal = deleteLocal->isChecked();
  const QString fileName = file.fileName;

  // From here on nothing waits. The row is marked as on its way out, the status
  // bar says so, and the user is free to select other files, search, or start a
  // removal somewhere else while this one is in flight.
  m_removingFiles.insert(filePath);
  m_pdfModel->setPendingRemoval(filePath, true);
  showActivity(
      QStringLiteral("Removing %1 from %2…").arg(fileName, group.name));

  // Whichever way it ends, the mark has to come off — otherwise the row stays
  // greyed out forever and the file can never be removed again.
  const auto finished = [this, filePath](const QString &status,
                                         int clearAfter) {
    m_removingFiles.remove(filePath);
    m_pdfModel->setPendingRemoval(filePath, false);
    showActivity(status, clearAfter);
  };

  m_api->removeFile(
      groupId, remoteFileId, alsoPurge,
      [this, groupId, uuid, filePath, fileName, alsoDeleteLocal,
       finished](const ApiFileRemoval &result) {
        // The cached id points at a link that no longer exists; leaving it
        // would make the next sync think the file is still registered.
        m_db->forgetRemoteFile(groupId, uuid);

        QString status = QStringLiteral("✓ Removed %1").arg(fileName);
        if (alsoDeleteLocal) {
          if (QFile::remove(filePath)) {
            m_pdfModel->removeFile(filePath);
            m_db->deleteFile(filePath);
            if (m_selectedFilePath == filePath) {
              m_selectedFilePath.clear();
            }
          } else {
            // Worth interrupting for: the file is still on disk, so the next
            // scan hands it straight back to the group and the removal the user
            // asked for quietly undoes itself.
            QMessageBox::warning(
                this, QStringLiteral("Local Copy Kept"),
                QStringLiteral(
                    "'%1' was removed from the group, but your local copy "
                    "could not be deleted — check the file's permissions.\n\n"
                    "It will be added back to the group on the next scan.")
                    .arg(fileName));
            status =
                QStringLiteral("⚠ %1 removed, local copy kept").arg(fileName);
          }
        }

        finished(status, 6000);
        if (result.purged) {
          showActivity(
              QStringLiteral("✓ Removed %1 and deleted its stored copy")
                  .arg(fileName),
              6000);
        }

        reloadGroups([this]() { refreshDetailPane(); });
        refreshAllSyncCounts(true);
      },
      [this, fileName, finished](const ApiError &error) {
        finished(QStringLiteral("⚠ %1 was not removed").arg(fileName), 8000);
        showError(error);
      });
}

void MainWindow::onPdfOpened(const QString & /*filePath*/,
                             const QDateTime & /*when*/) {
  updateStatusBar();
}

// ─────────────────────────────────────────────────────────────────────────────
//  Session
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::restoreSessionOrPrompt() {
  const QString server =
      m_db->getSetting(QStringLiteral("serverUrl")).toString().trimmed();
  const QString refreshToken =
      m_db->getSetting(QStringLiteral("refreshToken")).toString();

  if (server.isEmpty() || refreshToken.isEmpty()) {
    promptSignIn();
    return;
  }

  m_api->setBaseUrl(QUrl(server));

  ApiUser saved;
  saved.id = m_db->getSetting(QStringLiteral("userId"), -1).toInt();
  saved.email = m_db->getSetting(QStringLiteral("userEmail")).toString();
  saved.displayName =
      m_db->getSetting(QStringLiteral("userDisplayName")).toString();
  m_api->restoreSession(refreshToken, saved);

  m_sessionRestoreAttempts = 0;
  attemptSessionRestore();
}

void MainWindow::attemptSessionRestore() {
  // Spend the stored refresh token for a live session.
  m_api->refreshSession([this]() {
                          // Only worth clearing if a retry actually put
                          // something there.
                          if (m_sessionRestoreAttempts > 0)
                            m_scanLabel->clear();
                          onSignedIn();
                        },
                        [this](const ApiError &error) {
                          // The token itself being rejected is the one
                          // failure that is actually about credentials — the
                          // equivalent of a wrong password — so it is the one
                          // worth asking the user about. Anything else (the
                          // server unreachable, or still waking up from a
                          // cold boot on a host that sleeps between visits) is
                          // worth trying again before bothering them.
                          if (error.isAuthFailure()) {
                            clearSavedSession();
                            promptSignIn();
                            return;
                          }

                          constexpr int kMaxAttempts = 6;
                          ++m_sessionRestoreAttempts;
                          if (m_sessionRestoreAttempts >= kMaxAttempts) {
                            // The stored token is left alone: nothing said it
                            // was wrong, only that the server could not be
                            // reached, so it may still be good next time.
                            showError(error);
                            promptSignIn();
                            return;
                          }

                          // Backs off 2s, 4s, 8s, 16s, 30s — long enough to
                          // ride out a free-tier host coming back from sleep
                          // without hammering it while it does.
                          const int delayMs = qMin(
                              30000, 2000 * (1 << (m_sessionRestoreAttempts - 1)));
                          m_scanLabel->setText(
                              QStringLiteral(
                                  "Could not reach the server — retrying (%1/%2)…")
                                  .arg(m_sessionRestoreAttempts)
                                  .arg(kMaxAttempts));
                          QTimer::singleShot(delayMs, this,
                                             &MainWindow::attemptSessionRestore);
                        });
}

void MainWindow::promptSignIn() {
  if (m_signingIn)
    return;
  if (m_readerOnly) {
    // Someone opening a PDF to read it is not asked to sign in first.
    setCollaborationEnabled(false);
    m_userLabel->setText(QStringLiteral("Sign in"));
    return;
  }
  m_signingIn = true;

  LoginDialog dlg(m_api, this);
  dlg.setServerUrl(
      m_db->getSetting(QStringLiteral("serverUrl"),
                       QStringLiteral("https://pdforganizer.pbh-dev.tech"))
          .toString());
  dlg.setEmail(m_db->getSetting(QStringLiteral("userEmail")).toString());

  const bool accepted = dlg.exec() == QDialog::Accepted;
  m_signingIn = false;

  if (!accepted) {
    // Declining is allowed: local browsing keeps working, everything shared
    // is disabled until they sign in from the File menu.
    setCollaborationEnabled(false);
    m_userLabel->setText(QStringLiteral("Sign in"));
    return;
  }

  m_db->setSetting(QStringLiteral("serverUrl"), dlg.serverUrl());
  m_db->setSetting(QStringLiteral("staySignedIn"), dlg.shouldStaySignedIn());
  onSignedIn();
}

void MainWindow::onSignedIn() {
  const ApiUser user = m_api->currentUser();
  m_userLabel->setText(
      QStringLiteral("%1 · %2").arg(user.displayName, m_api->baseUrl().host()));
  saveSession();
  setCollaborationEnabled(true);

  // Notes for whatever is selected are worth asking for right away rather
  // than waiting on the next event — refreshDetailPane() below would get to
  // it anyway once groups reload, but that round trip can take a moment.
  refreshNotes();
  m_notesPollTimer->start();

  reloadGroups([this]() {
    reloadTagVocabulary();
    // Watched folders added while signed out — or on a previous run against a
    // different account — get their groups now.
    reconcileFolderGroups();
    refreshDetailPane();
    // Whatever happened while this machine was away shows up here: every
    // folder gets counted, so the sidebar says which ones are behind before
    // the user clicks anything.
    refreshAllSyncCounts(true);
  });
}

void MainWindow::saveSession() {
  const ApiUser user = m_api->currentUser();
  m_db->setSetting(QStringLiteral("userId"), user.id);
  m_db->setSetting(QStringLiteral("userEmail"), user.email);
  m_db->setSetting(QStringLiteral("userDisplayName"), user.displayName);

  // Only persist the refresh token if the user asked to stay signed in.
  if (m_db->getSetting(QStringLiteral("staySignedIn"), true).toBool())
    m_db->setSetting(QStringLiteral("refreshToken"), m_api->refreshToken());
  else
    m_db->setSetting(QStringLiteral("refreshToken"), QString{});
}

void MainWindow::clearSavedSession() {
  m_db->setSetting(QStringLiteral("refreshToken"), QString{});
  m_db->clearRemoteCache();
}

void MainWindow::onSignOut() {
  m_api->clearSession();
  clearSavedSession();
  m_notesPollTimer->stop();

  m_groups.clear();
  m_members.clear();
  m_foldersTracking.clear();

  // Counts describe an account's groups; signed out there is nothing they could
  // be true about, so the badges and the banner go with them.
  m_syncCounts.clear();
  m_syncStale.clear();
  m_syncInFlight.clear();

  // A green dot means "the group has this"; signed out there is no group it
  // could be true of, so every dot goes with the counts.
  m_pdfModel->clearSyncStates();

  m_userLabel->setText(QStringLiteral("Sign in"));
  setCollaborationEnabled(false);
  refreshDetailPane();
  updateSyncIndicators();
}

void MainWindow::onSessionExpired() {
  clearSavedSession();
  m_notesPollTimer->stop();
  setCollaborationEnabled(false);
  m_userLabel->setText(QStringLiteral("Sign in"));
  promptSignIn();
}

void MainWindow::onApiError(const ApiError &error) { showError(error); }

void MainWindow::onRemoteEvent(const ApiRemoteEvent &event) {
  if (event.groupId < 0)
    return;

  // Whatever else it was, the group moved, so its counts are no longer a fact.
  markSyncPending(event.groupId);

  const bool isActiveGroup = event.groupId == activeGroupId();
  const bool byMe = event.actorId == m_api->currentUser().id;

  // A vocabulary change is global to the sidebar — the chips are one union
  // drawn from every group — so it is reloaded whichever group it happened in.
  //
  // Deleting a tag is the case that needs the most care from here. The chips
  // rebuild themselves, but a filter still pinned to the tag that just vanished
  // would empty the file list with nothing on screen to explain it, and every
  // file carrying that tag would keep drawing it. Both are handled where the
  // vocabulary actually shrinks — see TagController::vocabularyShrank, which
  // the local tag manager reaches by exactly the same route.
  if (event.touchesTags()) {
    reloadTagVocabulary();

    // A tag added to or taken off one file changes only that file, and the
    // event says which: worth re-reading, and not worth reloading anything else.
    if (event.type == QLatin1String(ApiRemoteEvent::FileTagsChanged) &&
        event.fileId >= 0) {
      refreshRemoteFileTags(event.groupId, event.fileId);
    }

    if (isActiveGroup)
      refreshDetailPane();
  }

  if (event.touchesGroup()) {
    const ApiGroup before = groupById(event.groupId);
    if (!byMe && before.isValid() &&
        event.type == QLatin1String(ApiRemoteEvent::GroupDeleted)) {
      showActivity(QStringLiteral("'%1' was deleted by its owner")
                       .arg(before.name),
                   10000);
    }
    if (!byMe && before.isValid() &&
        event.type == QLatin1String(ApiRemoteEvent::MemberRemoved) &&
        event.userId == m_api->currentUser().id) {
      showActivity(QStringLiteral("You were removed from '%1' by its owner")
                       .arg(before.name),
                   10000);
    }
    reloadGroups([this]() {
      reloadTagVocabulary();
      refreshDetailPane();
      refreshAllSyncCounts(true);
    });
  }

  if (event.touchesNotes()) {
    // Pull only the file the note is on, whether it is selected here or open
    // in the reader; the store tells whoever is showing it.
    const QString uuid = m_store->fileForRemote(event.groupId, event.fileId);
    if (!uuid.isEmpty())
      m_store->sync(uuid);
    else if (event.fileId < 0 && isActiveGroup)
      refreshNotes();
  }

  if (event.touchesFiles()) {
    // The file list a group holds is what group.fileCount reports, and the
    // detail pane prints it.
    reloadGroups([this]() { refreshGroupHeader(); });

    // Someone else adding a file is exactly the case worth saying out loud:
    // nothing on this machine changed, so without this the folder would just
    // quietly start being behind.
    if (!byMe && event.type == QLatin1String(ApiRemoteEvent::FileRegistered)) {
      const ApiGroup group = groupById(event.groupId);
      if (group.isValid()) {
        showActivity(
            QStringLiteral("A file was added to '%1' — sync to download it")
                .arg(group.name),
            10000);
      }
    }
  }
}

void MainWindow::showError(const ApiError &error) {
  QMessageBox box(this);
  box.setIcon(error.httpStatus == 403 || error.httpStatus == 409
                  ? QMessageBox::Warning
                  : QMessageBox::Critical);
  box.setWindowTitle(error.title());
  box.setText(error.message);
  box.setStandardButtons(QMessageBox::Ok);
  box.exec();
}

void MainWindow::setCollaborationEnabled(bool enabled) {
  if (m_signInAction)
    m_signInAction->setEnabled(!enabled);
  if (m_signOutAction)
    m_signOutAction->setEnabled(enabled);
  if (m_deletedGroupsAction)
    m_deletedGroupsAction->setEnabled(enabled);
  if (m_exportReferencesAction)
    m_exportReferencesAction->setEnabled(enabled);
  // Redeeming a share code needs an account for the membership to attach to.
  if (m_joinFolderAction) {
    m_joinFolderAction->setEnabled(enabled);
    m_joinFolderAction->setToolTip(
        enabled ? QString{}
                : QStringLiteral("Sign in first — joining a group needs an "
                                 "account"));
  }
  refreshDetailPane();
}

// ─────────────────────────────────────────────────────────────────────────────
//  Backend helpers
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::reloadGroups(std::function<void()> onDone) {
  if (!m_api->isAuthenticated()) {
    if (onDone)
      onDone();
    return;
  }

  m_api->listGroups([this, onDone](const QList<ApiGroup> &groups) {
    m_api->listDeletedGroups([this, onDone, groups](
                                 const QList<ApiGroup> &deleted) {
      m_groups = groups;
      m_deletedGroups.clear();
      for (const ApiGroup &group : deleted)
        m_deletedGroups.insert(group.id, group);

      // A folder whose group has gone — deleted by its owner, or we were
      // removed from it — must not keep pointing at a dead id. Dropping the
      // mapping lets the next reconcile re-create or re-adopt one. A group
      // pending deletion is not gone yet: its owner may still restore it.
      for (const QString &folder : m_db->mappedFolders()) {
        const int mapped = m_db->folderGroupId(folder);
        if (mapped >= 0 && !groupById(mapped).isValid() &&
            !m_deletedGroups.contains(mapped))
          m_db->forgetFolderGroup(folder);
      }

      if (onDone)
        onDone();
    });
  });
}

// ─────────────────────────────────────────────────────────────────────────────
//  Folder-derived groups
//
//  Every directory that directly holds a PDF is a group, and it holds exactly
//  the PDFs sitting in it — not the ones in its subdirectories, which are
//  groups of their own. Everything below turns that sentence into backend
//  state.
// ─────────────────────────────────────────────────────────────────────────────

QString MainWindow::rootFolderFor(const QString &path) const {
  QString best;
  for (const QString &root : m_folderModel->allFolders()) {
    if (!isWithin(path, root))
      continue;
    // A root nested inside another wins, so the innermost one owns the path.
    if (root.length() > best.length())
      best = root;
  }
  return best;
}

QString MainWindow::groupFolderFor(const QString &filePath) const {
  if (filePath.isEmpty() || rootFolderFor(filePath).isEmpty())
    return {};
  return QFileInfo(filePath).absolutePath();
}

QStringList MainWindow::foldersHoldingPdfs() const {
  QStringList folders;
  for (const PdfFile &file : m_pdfModel->allFiles()) {
    const QString folder = groupFolderFor(file.filePath);
    if (!folder.isEmpty() && !folders.contains(folder))
      folders << folder;
  }
  return folders;
}

QString MainWindow::groupNameForFolder(const QString &folderPath) const {
  const QString root = rootFolderFor(folderPath);
  if (root.isEmpty())
    return QDir(folderPath).dirName();

  QString rootName = QDir(root).dirName();
  if (rootName.isEmpty())
    rootName = root; // a filesystem root has no directory name

  // Two watched roots can share a basename ("…/Work/Papers", "…/Home/Papers");
  // qualify both, so their subfolder groups stay distinguishable too.
  for (const QString &other : m_folderModel->allFolders()) {
    if (other != root && QDir(other).dirName() == rootName) {
      const QString parent = QFileInfo(root).dir().dirName();
      if (!parent.isEmpty())
        rootName = QStringLiteral("%1 (%2)").arg(rootName, parent);
      break;
    }
  }

  // Subfolders carry their path below the root, so "2023" under two different
  // roots reads as "Papers/2023" and "Invoices/2023" rather than twice "2023".
  const QString relative = QDir(root).relativeFilePath(folderPath);
  if (relative.isEmpty() || relative == QLatin1String("."))
    return rootName;
  return QStringLiteral("%1/%2").arg(rootName, relative);
}

int MainWindow::groupIdForFolder(const QString &folderPath) const {
  if (folderPath.isEmpty())
    return -1;
  const int mapped = m_db->folderGroupId(folderPath);
  return groupById(mapped).isValid() ? mapped : -1;
}

void MainWindow::reconcileFolderGroups() {
  if (!m_api->isAuthenticated())
    return;

  for (const QString &folder : foldersHoldingPdfs())
    syncFolderGroup(folder);
}

void MainWindow::reconcileFoldersUnder(const QString &rootPath) {
  if (!m_api->isAuthenticated())
    return;

  for (const QString &folder : foldersHoldingPdfs()) {
    if (isWithin(folder, rootPath))
      syncFolderGroup(folder);
  }
}

void MainWindow::syncFolderGroup(const QString &folderPath) {
  if (!m_api->isAuthenticated() || folderPath.isEmpty())
    return;

  // Deleted but restorable: neither sync into it nor replace it with a new
  // group, which a restore would then leave as a duplicate.
  if (m_deletedGroups.contains(m_db->folderGroupId(folderPath)))
    return;

  const int mapped = groupIdForFolder(folderPath);
  if (mapped >= 0) {
    trackFilesIn(mapped, folderPath);
    // Whatever this folder's tags queued while it had no group — or while
    // the last attempt to reach this one failed — rides along now. Files
    // still unregistered are left for trackFilesIn()'s banner and an actual
    // sync, not registered quietly here.
    syncPendingTagsAndNotes(mapped, folderPath);
    return;
  }

  // Sign-out clears the ids but keeps the name of the group this directory last
  // belonged to, so re-attaching to it is tried before anything else. Role is
  // not checked here: a folder joined by share code belongs to a group someone
  // else owns, and its local name is unrelated to the group's, so the
  // remembered name is the only thing that can find it again.
  const QString remembered = m_db->folderGroupName(folderPath);
  if (!remembered.isEmpty()) {
    const ApiGroup previous = groupByName(remembered);
    if (previous.isValid() && !previous.isPersonal) {
      m_db->storeFolderGroup(folderPath, previous.id, previous.name);
      trackFilesIn(previous.id, folderPath);
      syncPendingTagsAndNotes(previous.id, folderPath);
      refreshDetailPane();
      return;
    }
  }

  // A directory earns a group by holding a PDF of its own. Pure container
  // directories — ones whose PDFs all live further down — get nothing.
  if (filesIn(folderPath).isEmpty())
    return;

  // No memory of a previous group, so fall back to the name this directory
  // implies, and adopt it only if we own it — someone else's group of the same
  // name is a coincidence, not this folder.
  const QString name = groupNameForFolder(folderPath);
  const ApiGroup existing = groupByName(name);
  if (existing.isValid() && existing.isOwner() && !existing.isPersonal) {
    m_db->storeFolderGroup(folderPath, existing.id, existing.name);
    trackFilesIn(existing.id, folderPath);
    syncPendingTagsAndNotes(existing.id, folderPath);
    refreshDetailPane();
    return;
  }

  // Scans overlap — a directory change can land while the group for that same
  // directory is still being created — so hold the folder until it comes back
  // or a second group would be created under the same name.
  if (m_foldersCreatingGroup.contains(folderPath))
    return;
  m_foldersCreatingGroup.insert(folderPath);

  m_api->createGroup(
      name,
      [this, folderPath](const ApiGroup &group) {
        m_foldersCreatingGroup.remove(folderPath);
        m_db->storeFolderGroup(folderPath, group.id, group.name);
        reloadGroups([this, folderPath, group]() {
          trackFilesIn(group.id, folderPath);
          syncPendingTagsAndNotes(group.id, folderPath);
          refreshDetailPane();
        });
      },
      [this, folderPath](const ApiError &error) {
        m_foldersCreatingGroup.remove(folderPath);
        showError(error);
      });
}

QStringList MainWindow::filesIn(const QString &folderPath) const {
  QStringList paths;
  for (const PdfFile &file : m_pdfModel->allFiles()) {
    // Directly in this directory only; a PDF one level down belongs to that
    // level's own group.
    if (file.folderPath == folderPath)
      paths << file.filePath;
  }
  return paths;
}

void MainWindow::trackFilesIn(int groupId, const QString &folderPath) {
  if (groupId < 0 || m_foldersTracking.contains(folderPath))
    return;

  QStringList pending;
  for (const QString &filePath : filesIn(folderPath)) {
    const QString uuid = m_db->fileUuid(filePath);
    if (!uuid.isEmpty() && m_db->remoteFileId(groupId, uuid) >= 0)
      continue;
    pending << filePath;
  }

  // Files this machine holds that the group has never been told about. They are
  // not registered here on purpose — that is a sync's job, and a sync is the
  // user's decision. What happens now is only that the folder starts saying so.
  //
  // The group named is the one the *files* are in, not whatever happens to be
  // selected: a PDF dropped into a folder nobody is looking at still has to
  // light that folder up.
  markSyncPending(groupId);

  if (pending.isEmpty())
    return;

  showActivity(QStringLiteral("%1 new file(s) in %2 — sync to share them")
                   .arg(pending.size())
                   .arg(groupNameForFolder(folderPath)),
               8000);
}

// ─────────────────────────────────────────────────────────────────────────────
//  How far out of sync a group is
// ─────────────────────────────────────────────────────────────────────────────

MainWindow::SyncPlan MainWindow::planSync(int groupId,
                                          const ApiSyncStatus &status) {
  SyncPlan plan;
  const QString folderPath = m_db->folderForGroup(groupId);
  if (folderPath.isEmpty())
    return plan; // No local folder for this group: nothing to compare against.

  // What this machine actually holds, by identity. Names are irrelevant — the
  // same PDF can sit under a different name on every member's disk — and so,
  // now, is content: a file this machine has already registered keeps the
  // same uuid across an edit, so an annotated PDF is still "here" as far as
  // this comparison cares.
  // A local file answers to two names, and the group may know it by either.
  // Its uuid is the usual one — but when the backend joined this file to a
  // listing already held under someone else's uuid (same content, registered
  // there first), the only name the two sides share is that listing's id. Both
  // are collected, or a file the group demonstrably has reads as one it has
  // never heard of.
  QSet<QString> localUuids;
  QSet<int> localRemoteIds;
  for (const QString &filePath : filesIn(folderPath)) {
    // Empty means this path has never been registered with anyone, so it
    // cannot be what any of the group's entries refer to.
    const QString uuid = m_db->fileUuid(filePath);
    if (uuid.isEmpty())
      continue;
    localUuids.insert(uuid);
    const int remoteId = m_db->remoteFileId(groupId, uuid);
    if (remoteId >= 0)
      localRemoteIds.insert(remoteId);
  }

  const auto heldHere = [&localUuids, &localRemoteIds](const ApiFile &file) {
    return localUuids.contains(file.uuid) || localRemoteIds.contains(file.id);
  };

  QSet<QString> groupUuids;
  QSet<int> groupFileIds;
  for (const ApiFile &file : status.files) {
    groupUuids.insert(file.uuid);
    groupFileIds.insert(file.id);
    // Stored for the group but absent here: a download. A file nobody has
    // uploaded yet is not — there is nothing to fetch.
    if (file.uploaded && !heldHere(file))
      plan.toDownload << file;
  }

  // Registered but never uploaded, and we are the ones holding it.
  for (const ApiFile &file : status.pending) {
    if (heldHere(file))
      plan.toUpload << file;
  }

  for (const QString &filePath : filesIn(folderPath)) {
    const QString uuid = m_db->fileUuid(filePath);
    if (uuid.isEmpty()) {
      ++plan.unregistered;
      continue;
    }
    if (groupUuids.contains(uuid))
      continue;
    // Not named in the group's list under this uuid, but registration handed
    // back a listing id that *is* in it: this is the second local copy of a
    // PDF the group already has. It is shared — counting it as an upload would
    // badge a folder that no sync could ever bring down to zero.
    const int remoteId = m_db->remoteFileId(groupId, uuid);
    if (remoteId < 0 || !groupFileIds.contains(remoteId))
      ++plan.unregistered;
  }

  // Tag and note edits are deliberately not counted. They are sent when they
  // are written, and when they cannot be they wait for their file — so they
  // are never a reason to tell someone their folder needs syncing.
  return plan;
}

QSet<int> MainWindow::filesWithPendingMetadata(const QString &folderPath) const {
  QSet<int> pendingIds;
  if (folderPath.isEmpty())
    return pendingIds;

  QSet<int> anywhere;
  for (const int fileId : m_db->getFilesWithPendingTags())
    anywhere.insert(fileId);
  for (const int fileId : m_db->getFilesWithPendingNotes())
    anywhere.insert(fileId);

  for (const PdfFile &file : m_pdfModel->allFiles()) {
    if (file.folderPath == folderPath && anywhere.contains(file.id))
      pendingIds.insert(file.id);
  }
  return pendingIds;
}

void MainWindow::refreshPendingMetaMarks(const QString &folderPath) {
  if (folderPath.isEmpty())
    return;
  const QSet<int> pending = filesWithPendingMetadata(folderPath);
  for (const PdfFile &file : m_pdfModel->allFiles()) {
    if (file.folderPath == folderPath)
      m_pdfModel->setPendingMeta(file.filePath, pending.contains(file.id));
  }
}

void MainWindow::markFileSyncState(const QString &filePath, int state,
                                   const QString &detail) {
  if (filePath.isEmpty())
    return;
  m_pdfModel->setSyncState(filePath, static_cast<PdfModel::SyncState>(state),
                           detail);
}

void MainWindow::applyFileSyncStates(int groupId,
                                     const ApiSyncStatus &status) {
  const QString folderPath = m_db->folderForGroup(groupId);
  if (folderPath.isEmpty())
    return;

  const ApiGroup group = groupById(groupId);
  const QString groupName =
      group.isValid() ? group.name : groupNameForFolder(folderPath);

  // By uuid and by listing id both, for the reason planSync() spells out: a
  // second local copy of a PDF the group already holds is listed under the
  // uuid that got there first, and matching on uuid alone would draw it as a
  // file only this machine has.
  QSet<QString> uploaded;
  QSet<QString> registered;
  QSet<int> uploadedIds;
  QSet<int> registeredIds;
  for (const ApiFile &file : status.files) {
    registered.insert(file.uuid);
    registeredIds.insert(file.id);
    if (file.uploaded) {
      uploaded.insert(file.uuid);
      uploadedIds.insert(file.id);
    }
  }

  const QSet<int> pendingMeta = filesWithPendingMetadata(folderPath);

  for (const PdfFile &file : m_pdfModel->allFiles()) {
    if (file.folderPath != folderPath)
      continue;

    // A file being moved right now owns its own dot until the transfer ends;
    // overwriting it here would flicker it back to amber mid-upload.
    if (m_pdfModel->syncState(file.filePath) != PdfModel::SyncTransferring) {
      const QString uuid = m_db->fileUuid(file.filePath);
      const int remoteId = m_db->remoteFileId(groupId, uuid);
      if (uploaded.contains(uuid) || uploadedIds.contains(remoteId)) {
        markFileSyncState(file.filePath, PdfModel::SyncSynced,
                          QStringLiteral("Stored for '%1'.").arg(groupName));
      } else if (registered.contains(uuid) || registeredIds.contains(remoteId)) {
        markFileSyncState(
            file.filePath, PdfModel::SyncLocalOnly,
            QStringLiteral("Listed in '%1', but nobody has uploaded its "
                           "contents yet — sync to send yours.")
                .arg(groupName));
      } else {
        markFileSyncState(
            file.filePath, PdfModel::SyncLocalOnly,
            QStringLiteral("Only on this machine — sync '%1' to share it.")
                .arg(groupName));
      }
    }

    m_pdfModel->setPendingMeta(file.filePath, pendingMeta.contains(file.id));
  }
}

// Deliberately git's vocabulary: ↑ is what this machine owes the group, ↓ is
// what the group owes this machine.
QString MainWindow::SyncCounts::badge() const {
  QStringList parts;
  if (uploads > 0)
    parts << QStringLiteral("↑%1").arg(uploads);
  if (downloads > 0)
    parts << QStringLiteral("↓%1").arg(downloads);
  return parts.join(QLatin1Char(' '));
}

QString MainWindow::SyncCounts::describe() const {
  QStringList lines;
  if (uploads > 0) {
    lines << QStringLiteral("↑ %1 file(s) to upload — held here, not stored "
                            "for the group yet")
                 .arg(uploads);
  }
  if (downloads > 0) {
    lines << QStringLiteral("↓ %1 file(s) to download — stored for the group, "
                            "missing from this folder")
                 .arg(downloads);
  }
  if (lines.isEmpty()) {
    lines << (known ? QStringLiteral(
                          "This folder and the group hold the same files.")
                    : QStringLiteral("Not counted yet."));
  }
  return lines.join(QLatin1Char('\n'));
}

MainWindow::SyncCounts MainWindow::countsFor(int groupId) const {
  return m_syncCounts.value(groupId);
}

void MainWindow::refreshSyncCounts(bool force) {
  refreshSyncCountsFor(activeGroupId(), force);
  updateSyncButton();
}

void MainWindow::refreshSyncCountsFor(int groupId, bool force) {
  if (groupId < 0 || !m_api->isAuthenticated())
    return;

  // refreshDetailPane() runs on every selection change, so a group is only
  // re-counted when the answer could actually have moved: the first time it is
  // asked about, or after something said the counts went stale.
  const bool known = m_syncCounts.value(groupId).known;
  if (!force && known && !m_syncStale.contains(groupId))
    return;
  // One request per group at a time. A scan finishing can mark a dozen folders
  // stale at once, and each of them re-entering here must not stack up round
  // trips for a question already being asked.
  if (m_syncInFlight.contains(groupId))
    return;

  m_syncInFlight.insert(groupId);
  m_syncStale.remove(groupId);
  m_api->syncStatus(
      groupId,
      [this, groupId](const ApiSyncStatus &status) {
        m_syncInFlight.remove(groupId);

        // The group may have been dropped while this was in flight — its folder
        // unwatched, or its membership left — and counts for a group we no
        // longer have a folder for would badge nothing.
        if (!groupById(groupId).isValid()) {
          m_syncCounts.remove(groupId);
          updateSyncIndicators();
          return;
        }

        const SyncPlan plan = planSync(groupId, status);
        SyncCounts counts;
        counts.uploads = plan.uploads();
        counts.downloads = plan.downloads();
        counts.known = true;
        m_syncCounts.insert(groupId, counts);

        // The same reply answers the per-file question, so the dots are set
        // from it rather than costing a second round trip.
        applyFileSyncStates(groupId, status);

        updateSyncButton();
        updateSyncIndicators();

        // Something moved while this very question was in flight — a
        // registration finishing, or a teammate's event arriving — and
        // markSyncPending() could only leave the mark, because the guard above
        // turns it away while a request for this group is outstanding. Asking
        // again is what keeps that mark from being lost: without it the counts
        // stay at what was true *before* the change, which is how a folder ends
        // up badged "↑1 to upload" while a sync finds nothing left to send.
        if (m_syncStale.contains(groupId))
          refreshSyncCountsFor(groupId, false);
      },
      [this, groupId](const ApiError &) {
        // An unreachable server is not worth a modal here — the indicators keep
        // whatever they last knew, and Sync itself will report the failure.
        // The group stays stale so the next prompt tries again.
        m_syncInFlight.remove(groupId);
        m_syncStale.insert(groupId);
      });
}

void MainWindow::refreshAllSyncCounts(bool force) {
  if (!m_api->isAuthenticated())
    return;

  // Every directory with a group, whether or not anything in it is selected —
  // the sidebar badges exist precisely to speak for the ones that are not.
  QSet<int> live;
  for (const QString &folder : m_db->mappedFolders()) {
    const int groupId = groupIdForFolder(folder);
    if (groupId < 0)
      continue;
    live.insert(groupId);
    refreshSyncCountsFor(groupId, force);
  }

  // Counts for a group that no longer has a folder here would badge a folder
  // that is gone and keep the banner offering to sync it.
  for (const int groupId : m_syncCounts.keys()) {
    if (!live.contains(groupId))
      m_syncCounts.remove(groupId);
  }

  updateSyncIndicators();
}

void MainWindow::updateSyncButton() {
  if (!m_syncBtn)
    return;

  const int groupId = activeGroupId();

  // While this group is syncing the button stops being an invitation and
  // becomes a status: pressing it again could only duplicate work in flight.
  if (groupId >= 0 && groupId == m_syncingGroup) {
    m_syncStatus->setText(QStringLiteral("Syncing now. The status bar shows how far along it is."));
    m_syncStatus->show();
    m_syncBtn->setText(QStringLiteral("Syncing…"));
    m_syncBtn->setEnabled(false);
    m_syncBtn->setToolTip(
        QStringLiteral("This folder is syncing in the background. Carry on — "
                       "the status bar shows how far along it is."));
    return;
  }

  const SyncCounts counts = countsFor(groupId);
  const QString badge = counts.badge();
  m_syncBtn->setEnabled(groupId >= 0);
  m_syncBtn->setText(badge.isEmpty() ? QStringLiteral("Sync")
                                     : QStringLiteral("Sync %1").arg(badge));

  QStringList status;
  if (groupId >= 0 && !counts.known)
    status << QStringLiteral("Checking what changed…");
  else if (groupId >= 0 && counts.inSync())
    status << QStringLiteral("Up to date with the group");
  if (counts.uploads > 0)
    status << QStringLiteral("%1 to upload").arg(counts.uploads);
  if (counts.downloads > 0)
    status << QStringLiteral("%1 new from the group").arg(counts.downloads);
  m_syncStatus->setText(status.join(QStringLiteral("  ·  ")));
  m_syncStatus->setVisible(!status.isEmpty());

  QString tip = counts.describe();
  if (m_syncingGroup >= 0) {
    const ApiGroup busy = groupById(m_syncingGroup);
    tip += QStringLiteral("\n\n'%1' is syncing right now; this one waits its "
                          "turn.")
               .arg(busy.isValid() ? busy.name : QStringLiteral("Another folder"));
  }
  m_syncBtn->setToolTip(tip);
}

int MainWindow::mostOutOfSyncGroup() const {
  // Downloads win over uploads: a file the group has and this machine does not
  // is the case a member cannot discover any other way — their folder simply
  // looks complete. Being ahead is at least visible on disk.
  int best = -1;
  int bestScore = 0;
  for (auto it = m_syncCounts.constBegin(); it != m_syncCounts.constEnd();
       ++it) {
    const SyncCounts &counts = it.value();
    const int score = counts.downloads * 1000 + counts.uploads;
    if (score > bestScore) {
      bestScore = score;
      best = it.key();
    }
  }
  return best;
}

void MainWindow::updateSyncIndicators() {
  // ── Sidebar badges ────────────────────────────────────────────────────────
  QHash<QString, QString> badges;
  QHash<QString, QString> tooltips;
  for (const QString &folder : m_db->mappedFolders()) {
    const int groupId = groupIdForFolder(folder);
    if (groupId < 0)
      continue;
    const SyncCounts counts = countsFor(groupId);
    const QString badge = counts.badge();
    if (badge.isEmpty())
      continue;
    badges.insert(folder, badge);
    tooltips.insert(folder, counts.describe());
  }
  // A folder whose group is pending deletion is paused, and says why.
  for (const QString &folder : m_db->mappedFolders()) {
    const auto pending = m_deletedGroups.constFind(m_db->folderGroupId(folder));
    if (pending == m_deletedGroups.constEnd())
      continue;
    badges.insert(folder, QStringLiteral("⏸"));
    tooltips.insert(
        folder,
        QStringLiteral("'%1' was deleted%2 and can be restored until %3. "
                       "Sharing is paused until then.\nFile ▸ Deleted Groups "
                       "to restore it or start a new group from this folder.")
            .arg(pending->name,
                 pending->isOwner() ? QString{}
                                    : QStringLiteral(" by its owner"),
                 QLocale().toString(pending->purgeAt.toLocalTime(),
                                    QLocale::ShortFormat)));
  }
  m_folderTreeModel->setSyncBadges(badges, tooltips);

  // ── Status-bar banner ─────────────────────────────────────────────────────
  if (!m_syncBanner)
    return;

  // A transfer in flight owns the title bar; it is saying something more
  // immediate than "there is work waiting", and the two would fight over it.
  const bool transferring = transferActive();

  const int groupId = mostOutOfSyncGroup();
  const ApiGroup group = groupById(groupId);
  if (groupId < 0 || !group.isValid()) {
    m_syncBanner->hide();
    if (!transferring)
      setWindowTitle(QStringLiteral("PDF Organizer"));
    return;
  }

  const SyncCounts counts = countsFor(groupId);
  QStringList parts;
  if (counts.downloads > 0)
    parts << QStringLiteral("↓%1 to download").arg(counts.downloads);
  if (counts.uploads > 0)
    parts << QStringLiteral("↑%1 to upload").arg(counts.uploads);

  // How many *other* groups are also behind, so one busy folder does not hide
  // the fact that three of them need attention.
  int alsoWaiting = 0;
  for (auto it = m_syncCounts.constBegin(); it != m_syncCounts.constEnd();
       ++it) {
    if (it.key() != groupId && !it.value().inSync())
      ++alsoWaiting;
  }

  QString text = QStringLiteral("%1 in '%2'")
                     .arg(parts.join(QStringLiteral(", ")), group.name);
  if (alsoWaiting > 0)
    text += QStringLiteral(" (+%1 more folder(s))").arg(alsoWaiting);

  m_syncBanner->setText(text);
  m_syncBanner->setToolTip(
      QStringLiteral("%1\n\nClick to sync '%2' now, in the background — you can "
                     "keep working while it runs. Nothing is transferred until "
                     "you do.")
          .arg(counts.describe(), group.name));
  // Offering to start a second transfer on top of one already running would be
  // an offer that cannot be honoured.
  m_syncBanner->setEnabled(!transferring);
  m_syncBanner->show();

  // Marked in the title so a minimised window still says there is something
  // waiting.
  if (!transferring)
    setWindowTitle(QStringLiteral("PDF Organizer  •"));
}

void MainWindow::markSyncPending(int groupId) {
  if (groupId < 0)
    return;
  m_syncStale.insert(groupId);
  refreshSyncCountsFor(groupId, false);
}

void MainWindow::registerNext(const QString &folderPath, int groupId,
                              QStringList pending) {
  const QString groupName = groupNameForFolder(folderPath);

  // Releasing the in-flight marker has to happen however the chain ends, or a
  // later scan of the same folder would find it permanently "already running".
  const auto finished = [this, folderPath, groupName](const QString &status) {
    m_foldersTracking.remove(folderPath);
    m_scanLabel->setText(status.arg(groupName));
    QTimer::singleShot(3000, m_scanLabel, [this]() { m_scanLabel->clear(); });
    reloadGroups([this]() { refreshDetailPane(); });
  };

  if (pending.isEmpty()) {
    finished(QStringLiteral("✓ %1 up to date"));
    return;
  }

  const QString filePath = pending.takeFirst();
  m_scanLabel->setText(QStringLiteral("Adding %1 file(s) to %2…")
                           .arg(pending.size() + 1)
                           .arg(groupName));

  // One at a time: a directory can hold hundreds of PDFs and each registration
  // is a round trip. resolveRemoteFile caches the id it gets back, so a rescan
  // of the same folder costs nothing.
  resolveRemoteFile(
      groupId, filePath,
      [this, folderPath, groupId, pending](int) {
        registerNext(folderPath, groupId, pending);
      },
      [this, finished](const ApiError &error) {
        // One failure means the rest would almost certainly fail the same way,
        // so stop and report once rather than opening a modal per file.
        finished(QStringLiteral("⚠ %1 not fully shared"));
        showError(error);
      });
}

void MainWindow::reloadTagVocabulary() {
  if (!m_api->isAuthenticated())
    return;

  // The sidebar shows one vocabulary drawn from every group the user belongs
  // to, even though storage is partitioned per group.
  m_api->listAllTags([this](const QList<ApiTag> &tags) {
    QStringList names;
    for (const ApiTag &tag : tags) {
      if (!names.contains(tag.name, Qt::CaseInsensitive))
        names << tag.name;
    }
    m_tagCtrl->applyRemoteVocabulary(names);
  });
}

QString MainWindow::contentHashFor(const QString &filePath) {
  const QFileInfo info(filePath);
  if (!info.exists())
    return {};

  const QString cached =
      m_db->cachedHash(filePath, info.size(), info.lastModified());
  if (!cached.isEmpty())
    return cached;

  const QString hash = ApiClient::hashFile(filePath);
  if (!hash.isEmpty())
    m_db->storeHash(filePath, hash, info.size(), info.lastModified());
  return hash;
}

QString MainWindow::fileUuidFor(const QString &filePath) {
  return m_db->ensureFileUuid(filePath);
}

void MainWindow::resolveRemoteFile(
    int groupId, const QString &filePath, std::function<void(int)> onReady,
    std::function<void(const ApiError &)> onFailed) {
  const auto fail = [this, onFailed](const ApiError &error) {
    if (onFailed)
      onFailed(error);
    else
      showError(error);
  };

  if (groupId < 0 || !m_api->isAuthenticated()) {
    fail(ApiError::network(
        QStringLiteral("Sign in before sharing files with a group.")));
    return;
  }

  const QString hash = contentHashFor(filePath);
  if (hash.isEmpty()) {
    fail(ApiError::network(QStringLiteral("Could not read %1 to identify it.")
                               .arg(QFileInfo(filePath).fileName())));
    return;
  }

  const QString uuid = fileUuidFor(filePath);

  // Cached and still current: nothing about this file has changed since it
  // was last registered, so there is nothing worth a round trip for.
  const int cached = m_db->remoteFileId(groupId, uuid);
  if (cached >= 0 && m_db->registeredHash(uuid) == hash) {
    onReady(cached);
    return;
  }

  const PdfFile local = m_pdfModel->fileByPath(filePath);
  const QFileInfo info(filePath);

  // Registration is idempotent on the backend, two ways: repeating the same
  // uuid repoints this exact listing at whatever content came with it — which
  // is what happens here when the cache above missed because the file was
  // annotated since — and a uuid the group has never seen falls back to
  // matching by content, so two members registering the same unmodified PDF
  // still land on one record.
  m_api->registerFile(
      groupId, uuid, hash, info.fileName(), info.size(), local.pageCount,
      [this, groupId, filePath, uuid, hash, onReady](const ApiFile &file) {
        // The listing answers under its own uuid, and that is not always the
        // one just sent: a uuid the group has never seen whose *content* it
        // already holds joins the existing listing, and that listing keeps
        // whichever uuid got there first — a teammate's, or this machine's own
        // for a second copy of the same PDF. Adopting it is what stops this
        // machine tracking a file by a name the group will never say back.
        // Without it the group's list and this folder never line up: every
        // later comparison reads the file as one the group has never been told
        // about, so the folder stays badged "to upload" with nothing a sync can
        // do about it. Downloads already adopt for the same reason.
        QString tracked = uuid;
        if (!file.uuid.isEmpty() && file.uuid != uuid) {
          // One path per uuid: the identity table enforces it, and the row that
          // already holds this one is a *different* local copy of the same
          // content, not this file. It keeps its own uuid and is recognised by
          // the listing id instead — see planSync().
          const QString owner = m_db->pathForUuid(file.uuid);
          if ((owner.isEmpty() || owner == filePath) &&
              m_db->adoptFileUuid(filePath, file.uuid))
            tracked = file.uuid;
        }
        m_db->storeRemoteFileId(groupId, tracked, file.id, hash);
        onReady(file.id);
      },
      onFailed); // empty → ApiClient falls back to the modal
}

QString MainWindow::activeFolderPath() const {
  // A selected file is the most specific answer: it names one directory, and
  // that directory is one group.
  const QString fileFolder = groupFolderFor(m_selectedFilePath);
  if (groupIdForFolder(fileFolder) >= 0)
    return fileFolder;

  // Otherwise the folder clicked in the sidebar decides. This is what keeps a
  // group reachable after its last local file is gone: the directory → group
  // mapping outlives the files, so the folder can still be selected, synced,
  // and its PDFs pulled back down — no share code needed.
  if (!m_selectedFolderPath.isEmpty())
    return m_selectedFolderPath;
  return fileFolder;
}

int MainWindow::activeGroupId() const {
  return groupIdForFolder(activeFolderPath());
}

void MainWindow::exportReferences() {
  ApiGroup group = activeGroup();
  if (!group.isValid()) {
    QStringList names;
    for (const ApiGroup &g : std::as_const(m_groups))
      names << g.name;
    if (names.isEmpty()) {
      QMessageBox::information(
          this, QStringLiteral("Export References"),
          QStringLiteral("References are exported per group. Share a folder "
                         "as a group first."));
      return;
    }
    bool ok = false;
    const QString name = QInputDialog::getItem(
        this, QStringLiteral("Export References"),
        QStringLiteral("Group to export:"), names, 0, false, &ok);
    if (!ok)
      return;
    group = groupByName(name);
  }

  QString filter;
  const QString path = QFileDialog::getSaveFileName(
      this, QStringLiteral("Export References"),
      QDir::home().filePath(group.name + QStringLiteral(".bib")),
      QStringLiteral("BibTeX (*.bib);;RIS (*.ris)"), &filter);
  if (path.isEmpty())
    return;
  const bool ris = path.endsWith(QLatin1String(".ris"), Qt::CaseInsensitive) ||
                   filter.startsWith(QLatin1String("RIS"));
  m_api->exportReferences(
      group.id, ris ? QStringLiteral("ris") : QStringLiteral("bibtex"), -1,
      [this, path](const QString &text) {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) ||
            file.write(text.toUtf8()) < 0 || !file.commit()) {
          QMessageBox::warning(this, QStringLiteral("Export References"),
                               QStringLiteral("Could not write %1.").arg(path));
          return;
        }
        showActivity(QStringLiteral("Saved references to %1").arg(path), 5000);
      },
      [this](const ApiError &error) { showError(error); });
}

ApiGroup MainWindow::activeGroup() const { return groupById(activeGroupId()); }

ApiGroup MainWindow::groupById(int groupId) const {
  if (groupId < 0)
    return {};
  for (const ApiGroup &group : m_groups) {
    if (group.id == groupId)
      return group;
  }
  return {};
}

ApiGroup MainWindow::groupByName(const QString &name) const {
  for (const ApiGroup &group : m_groups) {
    if (group.name.compare(name, Qt::CaseSensitive) == 0)
      return group;
  }
  return {};
}

// ─────────────────────────────────────────────────────────────────────────────
//  Notes
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::onAddNote() {
  const QString body = m_noteEdit->toPlainText().trimmed();
  if (body.isEmpty())
    return;

  if (activeGroupId() < 0 || m_selectedFilePath.isEmpty())
    return;

  const QString uuid = m_db->ensureFileUuid(m_selectedFilePath);
  if (uuid.isEmpty())
    return;

  // From here the note is in the local store, so nothing can lose it: the
  // store sends it now if the file is in the group, or once it gets there.
  m_noteEdit->clear();
  Annotation note;
  note.fileUuid = uuid;
  note.body = body;
  m_store->create(note);

  // Deliberately no resolveRemoteFile: writing a note must not be what pushes
  // a file into the group. A note on a PDF nobody has shared waits for it.
  if (!m_api->isAuthenticated() || !m_store->targetFor(uuid).isValid()) {
    m_pdfModel->setPendingMeta(m_selectedFilePath, true);
    showActivity(
        QStringLiteral("Summary saved on this machine — it goes up with this file"),
        6000);
  }
}

void MainWindow::pollNotesIfDisconnected() {
  if (!m_api->isAuthenticated())
    return;
  // Push events already cover this while the socket is up; polling on top of
  // that would just be redundant traffic for the same information.
  if (m_api->isRealtimeConnected())
    return;
  refreshNotes();
}

void MainWindow::refreshNotes() {
  drawNotes();
  const QString uuid = m_selectedFilePath.isEmpty()
                           ? QString()
                           : m_db->fileUuid(m_selectedFilePath);
  if (!uuid.isEmpty())
    m_store->sync(uuid);
}

void MainWindow::drawNotes() {
  while (QLayoutItem *item = m_notesLayout->takeAt(0)) {
    if (QWidget *widget = item->widget()) {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }

  const QString uuid = m_selectedFilePath.isEmpty()
                           ? QString()
                           : m_db->fileUuid(m_selectedFilePath);
  int shown = 0;
  if (!uuid.isEmpty()) {
    // The paper's summary only: comments on passages stay in the reader.
    const QList<Annotation> rows = m_store->forFile(uuid);
    for (const Annotation &note : rows) {
      if (note.isReply() || note.isAnchored() || note.body.isEmpty())
        continue;
      const auto replies = std::count_if(
          rows.cbegin(), rows.cend(), [&note](const Annotation &a) {
            return a.parentClientId == note.clientId;
          });
      m_notesLayout->addWidget(buildNoteBubble(note, int(replies)));
      ++shown;
    }
  }
  if (shown == 0) {
    auto *empty = new QLabel(
        QStringLiteral("No summary yet. Note what someone who has not read "
                       "the paper should know: what it found, its caveats, how "
                       "it differs from papers like it. Comments on passages "
                       "stay in the reader."),
        m_notesSection);
    empty->setObjectName(QStringLiteral("detailMeta"));
    empty->setWordWrap(true);
    m_notesLayout->addWidget(empty);
  }
  m_notesSection->setCount(shown ? QString::number(shown) : QString());
  m_notesLayout->addStretch();
}

QWidget *MainWindow::buildNoteBubble(const Annotation &note, int replies) {
  auto *bubble = new QWidget;
  bubble->setObjectName(QStringLiteral("noteBubble"));
  bubble->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
  auto *bl = new QVBoxLayout(bubble);
  bl->setContentsMargins(10, 8, 10, 8);
  bl->setSpacing(6);

  // One wrapping line, so a long name never pushes the pane wider than it is.
  QString when = PdfModel::relativeDate(note.createdAt.toLocalTime());
  if (note.isAnchored())
    when += QStringLiteral(" · p. %1").arg(note.page + 1);
  auto *header = new QLabel(
      QStringLiteral("<b>%1</b>&nbsp; <span style='color:#8a8d95;'>%2</span>")
          .arg((note.authorName.isEmpty() ? QStringLiteral("You") : note.authorName)
                   .toHtmlEscaped(),
               when),
      bubble);
  header->setTextFormat(Qt::RichText);
  header->setWordWrap(true);
  header->setMinimumWidth(1);
  header->setStyleSheet(QStringLiteral("color: #e0e3e8; font-size: 9pt;"));
  bl->addWidget(header);

  if (!note.quote.trimmed().isEmpty()) {
    QString quote = note.quote.simplified();
    if (quote.size() > 160)
      quote = quote.left(160).trimmed() + QStringLiteral("…");
    auto *quoteLabel = new QLabel(QStringLiteral("“%1”").arg(quote), bubble);
    quoteLabel->setWordWrap(true);
    quoteLabel->setMinimumWidth(1);
    quoteLabel->setStyleSheet(QStringLiteral(
        "color: #c9ccd2; background: #2a2d33; border-radius: 5px; padding: 5px 8px;"));
    bl->addWidget(quoteLabel);
  }

  auto *body = new WrapText(bubble);
  body->setObjectName(QStringLiteral("noteBody"));
  body->setRichText(note.body, {}, !note.ai);
  bl->addWidget(body);

  QStringList footer;
  if (note.isPending())
    footer << QStringLiteral("not sent yet");
  else if (note.sync == Annotation::Sync::Rejected)
    footer << QStringLiteral("not shared");
  else if (note.version > 1)
    footer << QStringLiteral("edited %1").arg(
        PdfModel::relativeDate(note.updatedAt.toLocalTime()));
  if (replies > 0)
    footer << (replies == 1 ? QStringLiteral("1 reply")
                            : QStringLiteral("%1 replies").arg(replies));
  if (note.resolved)
    footer << QStringLiteral("resolved");
  auto *footerRow = new QHBoxLayout;
  footerRow->setSpacing(2);
  if (!footer.isEmpty()) {
    auto *meta = new QLabel(footer.join(QStringLiteral(" · ")), bubble);
    meta->setWordWrap(true);
    meta->setMinimumWidth(1);
    meta->setStyleSheet(
        note.isPending()
            ? QStringLiteral("color: #d0a24c; font-size: 8pt;")
            : QStringLiteral("color: #8a8d95; font-size: 8pt;"));
    if (note.isPending())
      meta->setToolTip(QStringLiteral(
          "Written on this machine and not sent yet. It goes to the group "
          "once this file is in it and you are online."));
    footerRow->addWidget(meta, 1);
  } else {
    footerRow->addStretch();
  }

  // Edit and Delete appear only on your own notes. The backend refuses them
  // for anyone else regardless, so this is presentation, not enforcement.
  if (m_store->canEdit(note)) {
    auto *editBtn = new QPushButton(QStringLiteral("Edit"), bubble);
    auto *deleteBtn = new QPushButton(QStringLiteral("Delete"), bubble);
    for (QPushButton *button : {editBtn, deleteBtn}) {
      button->setObjectName(QStringLiteral("detailSectionAction"));
      button->setCursor(Qt::PointingHandCursor);
      footerRow->addWidget(button);
    }
    connect(editBtn, &QPushButton::clicked, this,
            [this, note]() { editNote(note); });
    connect(deleteBtn, &QPushButton::clicked, this,
            [this, note]() { deleteNote(note); });
  }
  if (!footerRow->isEmpty())
    bl->addLayout(footerRow);
  else
    delete footerRow;

  bubble->setStyleSheet(QStringLiteral(
      "QWidget#noteBubble { background: #24262b; border: 1px solid #2b2e33; "
      "border-radius: 8px; } QWidget#noteBubble QLabel { background: transparent; } "
      "#noteBody { background: transparent; border: none; color: #e0e3e8; }"));
  return bubble;
}

void MainWindow::editNote(const Annotation &note) {
  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Edit Note"));
  dlg.setMinimumWidth(420);

  auto *layout = new QVBoxLayout(&dlg);
  auto *editor = new QTextEdit(&dlg);
  editor->setPlainText(note.body);
  layout->addWidget(editor);

  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
  connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  layout->addWidget(buttons);

  if (dlg.exec() != QDialog::Accepted)
    return;

  const QString body = editor->toPlainText().trimmed();
  if (!body.isEmpty())
    m_store->edit(note.clientId, body);
}

void MainWindow::deleteNote(const Annotation &note) {
  const auto reply = QMessageBox::question(
      this, QStringLiteral("Delete Note"),
      QStringLiteral("Delete this note? This cannot be undone."),
      QMessageBox::Yes | QMessageBox::Cancel);
  if (reply != QMessageBox::Yes)
    return;

  m_store->remove(note.clientId);
}

// ─────────────────────────────────────────────────────────────────────────────
//  Groups
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::onRenameGroup() {
  const ApiGroup group = activeGroup();
  if (!group.isValid() || !group.isOwner())
    return;

  bool ok = false;
  const QString name = QInputDialog::getText(
      this, QStringLiteral("Rename Group"),
      QStringLiteral("Group name:\n\nThis renames the group everyone sees. The "
                     "folder on your disk keeps its own name."),
      QLineEdit::Normal, group.name, &ok);
  if (!ok || name.trimmed().isEmpty() || name.trimmed() == group.name)
    return;

  m_api->renameGroup(group.id, name.trimmed(), [this](const ApiGroup &) {
    reloadGroups([this]() { refreshDetailPane(); });
  });
}

void MainWindow::onInviteMember() {
  const ApiGroup group = activeGroup();
  const QString email = m_inviteEdit->text().trimmed();
  if (!group.isValid() || !group.isOwner() || email.isEmpty())
    return;

  m_api->addMember(group.id, email, [this](const ApiMember &) {
    m_inviteEdit->clear();
    refreshMembers();
    reloadGroups();
  });
}

void MainWindow::removeMember(const ApiMember &member) {
  const ApiGroup group = activeGroup();
  if (!group.isValid() || !group.isOwner())
    return;

  const auto reply = QMessageBox::question(
      this, QStringLiteral("Remove Member"),
      QStringLiteral("Remove %1 <%2> from '%3'?\n\nThey lose access to the "
                     "group's files, tags and notes. Notes they wrote stay.")
          .arg(member.displayName, member.email, group.name),
      QMessageBox::Yes | QMessageBox::Cancel);
  if (reply != QMessageBox::Yes)
    return;

  m_api->removeMember(group.id, member.userId, [this]() {
    refreshMembers();
    reloadGroups();
  });
}

void MainWindow::onLeaveGroup() {
  const ApiGroup group = activeGroup();
  if (!group.isValid() || group.isPersonal)
    return;

  QString consequence = QStringLiteral(
      "You lose access to its shared tags and notes. Your local copies of the "
      "PDFs are untouched.");
  if (group.isOwner()) {
    consequence +=
        group.memberCount > 1
            ? QStringLiteral("\n\nYou own this group, so it passes to the "
                             "member who has been in it longest. To choose "
                             "someone else, use Make Owner first.")
            : QStringLiteral("\n\nYou are its only member, so the group is "
                             "deleted. You can restore it for 7 days from "
                             "File ▸ Deleted Groups.");
  }
  const auto reply = QMessageBox::question(
      this, QStringLiteral("Leave Group"),
      QStringLiteral("Leave '%1'?\n\n%2").arg(group.name, consequence),
      QMessageBox::Yes | QMessageBox::Cancel);
  if (reply != QMessageBox::Yes)
    return;

  const int groupId = group.id;
  // The last one out leaves the group pending deletion rather than gone; the
  // folder keeps its link so a restore re-attaches it.
  const bool lastOut = group.isOwner() && group.memberCount <= 1;
  m_api->removeMember(groupId, m_api->currentUser().id, [this, groupId, lastOut]() {
    const QString folder = m_db->folderForGroup(groupId);
    if (!folder.isEmpty() && !lastOut)
      m_db->forgetFolderGroup(folder);
    reloadGroups([this]() {
      reloadTagVocabulary();
      refreshDetailPane();
    });
  });
}

void MainWindow::makeOwner(const ApiMember &member) {
  const ApiGroup group = activeGroup();
  if (!group.isValid() || !group.isOwner())
    return;

  const auto reply = QMessageBox::question(
      this, QStringLiteral("Make Owner"),
      QStringLiteral("Make %1 the owner of '%2'?\n\nThey can then rename it, "
                     "manage members and delete it. You stay on as a member.")
          .arg(member.displayName, group.name),
      QMessageBox::Yes | QMessageBox::Cancel);
  if (reply != QMessageBox::Yes)
    return;

  m_api->transferOwnership(
      group.id, member.userId,
      [this](const ApiGroup &) {
        reloadGroups([this]() {
          refreshMembers();
          refreshDetailPane();
        });
      },
      [this](const ApiError &error) { showError(error); });
}

void MainWindow::onDeleteGroupForEveryone() {
  const ApiGroup group = activeGroup();
  if (!group.isValid() || !group.isOwner() || group.isPersonal)
    return;

  const int others = group.memberCount - 1;
  const auto reply = QMessageBox::warning(
      this, QStringLiteral("Delete for Everyone"),
      QStringLiteral("Delete '%1' for everyone?\n\n%2 other member(s) lose "
                     "access to its shared tags and notes right away. Nobody's "
                     "local PDFs are touched.\n\nYou can restore it for 7 days "
                     "from File ▸ Deleted Groups.")
          .arg(group.name)
          .arg(others),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (reply != QMessageBox::Yes)
    return;

  m_api->deleteGroup(
      group.id,
      [this]() {
        reloadGroups([this]() {
          reloadTagVocabulary();
          refreshDetailPane();
          refreshAllSyncCounts(true);
        });
      },
      [this](const ApiError &error) { showError(error); });
}

void MainWindow::startNewGroupFor(const QString &folderPath) {
  // Forgetting the link (and the remembered name with it) is all it takes:
  // the folder is then one with no group, and syncFolderGroup gives it one.
  m_db->forgetFolderGroup(folderPath);
  syncFolderGroup(folderPath);
  refreshAllSyncCounts(true);
}

void MainWindow::showDeletedGroups() {
  m_api->listDeletedGroups(
      [this](const QList<ApiGroup> &groups) {
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("Deleted Groups"));
        dlg.setMinimumWidth(420);
        auto *layout = new QVBoxLayout(&dlg);

        if (groups.isEmpty()) {
          layout->addWidget(new QLabel(
              QStringLiteral("No deleted groups. A deleted group stays here "
                             "for 7 days, and its owner can restore it."),
              &dlg));
        }
        for (const ApiGroup &group : groups) {
          auto *row = new QHBoxLayout;
          auto *label = new QLabel(
              QStringLiteral("<b>%1</b><br><small>%2 · deleted for good on "
                             "%3</small>")
                  .arg(group.name.toHtmlEscaped(),
                       group.isOwner() ? QStringLiteral("Deleted by you")
                                       : QStringLiteral("Deleted by its owner"),
                       QLocale().toString(group.purgeAt.toLocalTime(),
                                          QLocale::ShortFormat)),
              &dlg);
          row->addWidget(label, 1);
          layout->addLayout(row);

          // Moving on without waiting: only offered where this machine has a
          // folder for the group, since that folder is what gets shared.
          const QString folder = m_db->folderForGroup(group.id);
          if (!folder.isEmpty()) {
            auto *fresh =
                new QPushButton(QStringLiteral("New Group from Folder"), &dlg);
            fresh->setToolTip(QStringLiteral(
                "Share '%1' as a new group you own, with its files and your "
                "local tags. The deleted group's notes stay behind.")
                                  .arg(QDir::toNativeSeparators(folder)));
            row->addWidget(fresh);
            connect(fresh, &QPushButton::clicked, &dlg, [this, fresh, folder]() {
              fresh->setEnabled(false);
              fresh->setText(QStringLiteral("Started"));
              startNewGroupFor(folder);
            });
          }

          if (!group.isOwner())
            continue;
          auto *restore = new QPushButton(QStringLiteral("Restore"), &dlg);
          row->addWidget(restore);
          const int groupId = group.id;
          connect(restore, &QPushButton::clicked, &dlg,
                  [this, restore, groupId]() {
                    restore->setEnabled(false);
                    m_api->restoreGroup(
                        groupId,
                        [this, restore](const ApiGroup &restored) {
                          restore->setText(QStringLiteral("Restored"));
                          showActivity(QStringLiteral("Restored '%1'")
                                           .arg(restored.name),
                                       6000);
                          reloadGroups([this]() {
                            reconcileFolderGroups();
                            reloadTagVocabulary();
                            refreshDetailPane();
                            refreshAllSyncCounts(true);
                          });
                        },
                        [this, restore](const ApiError &error) {
                          restore->setEnabled(true);
                          showError(error);
                        });
                  });
        }

        auto *buttons =
            new QDialogButtonBox(QDialogButtonBox::Close, Qt::Horizontal, &dlg);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        layout->addWidget(buttons);
        dlg.exec();
      },
      [this](const ApiError &error) { showError(error); });
}

// ─────────────────────────────────────────────────────────────────────────────
//  Sharing a group by code
//
//  A share code is the mirror image of adding a folder. Adding one creates a
//  group from a directory you already have; redeeming a code creates the
//  directory from a group someone else already has. Both end with the same
//  thing: a watched folder mapped to a backend group.
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::onCopyShareCode() {
  const ApiGroup group = activeGroup();
  if (!group.isShareable())
    return;

  QGuiApplication::clipboard()->setText(group.shareCode);
  m_scanLabel->setText(
      QStringLiteral("✓ Share code for %1 copied").arg(group.name));
  QTimer::singleShot(4000, m_scanLabel, [this]() { m_scanLabel->clear(); });
}

void MainWindow::onRotateShareCode() {
  const ApiGroup group = activeGroup();
  if (!group.isShareable() || !group.isOwner())
    return;

  const auto reply = QMessageBox::question(
      this, QStringLiteral("Replace Share Code"),
      QStringLiteral("Give '%1' a new share code?\n\nThe current code stops "
                     "working, so anyone you sent it to and who has not joined "
                     "yet will need the new one. The %2 member(s) already in "
                     "the group are unaffected.")
          .arg(group.name)
          .arg(group.memberCount),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (reply != QMessageBox::Yes)
    return;

  m_api->rotateShareCode(group.id, [this](const ApiGroup &updated) {
    QGuiApplication::clipboard()->setText(updated.shareCode);
    reloadGroups([this]() { refreshDetailPane(); });
    QMessageBox::information(
        this, QStringLiteral("New Share Code"),
        QStringLiteral("'%1' now uses:\n\n%2\n\nIt has been copied to your "
                       "clipboard.")
            .arg(updated.name, updated.shareCode));
  });
}

void MainWindow::onJoinSharedFolder() {
  if (!m_api->isAuthenticated()) {
    QMessageBox::information(
        this, QStringLiteral("Sign In First"),
        QStringLiteral("Joining a shared folder needs an account, so the group "
                       "has someone to add. Use File ▸ Sign In."));
    return;
  }

  bool ok = false;
  const QString code = QInputDialog::getText(
      this, QStringLiteral("Join Shared Folder"),
      QStringLiteral("Share code:\n\nPaste the code a group member sent you. "
                     "You'll choose where the folder goes next."),
      QLineEdit::Normal, QString{}, &ok);
  if (!ok || code.trimmed().isEmpty())
    return;

  // The server decides whether this code means anything; nothing local is
  // touched until it says yes.
  m_api->joinGroup(
      code.trimmed(),
      [this](const ApiGroup &group) {
        reloadGroups([this, group]() { setUpJoinedFolder(group); });
      },
      [this](const ApiError &error) {
        // A wrong code is a typo, not a fault worth the generic error modal.
        if (error.code == QLatin1String(ApiError::ShareCodeNotFound)) {
          QMessageBox::warning(
              this, QStringLiteral("Unknown Share Code"),
              QStringLiteral("%1\n\nCodes look like PDFORG-7K2M-9QX4-H3TB.")
                  .arg(error.message));
          return;
        }
        showError(error);
      });
}

void MainWindow::setUpJoinedFolder(const ApiGroup &group) {
  // Rejoining a group whose folder is still here should not build a second copy
  // of it somewhere else.
  const QString existingFolder = m_db->folderForGroup(group.id);
  if (!existingFolder.isEmpty() && QFileInfo::exists(existingFolder)) {
    const auto reply = QMessageBox::question(
        this, QStringLiteral("Already Synced"),
        QStringLiteral("'%1' is already synced to:\n\n%2\n\nDownload any files "
                       "you're missing into it?")
            .arg(group.name, QDir::toNativeSeparators(existingFolder)),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (reply != QMessageBox::Yes)
      return;

    adoptJoinedFolder(existingFolder, group);
    return;
  }

  // Offered next to whatever the user already watches, since that is where they
  // evidently keep PDFs.
  QString defaultParent =
      QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
  const QStringList watched = m_folderModel->allFolders();
  if (!watched.isEmpty()) {
    const QString parentOfWatched = QFileInfo(watched.first()).absolutePath();
    if (QDir(parentOfWatched).exists())
      defaultParent = parentOfWatched;
  }

  JoinGroupDialog dialog(group, defaultParent, watched, this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  const QString target = dialog.targetPath();
  if (target.isEmpty())
    return;

  if (!prepareJoinTarget(target, group))
    return;

  adoptJoinedFolder(target, group);
}

bool MainWindow::prepareJoinTarget(const QString &folderPath,
                                   const ApiGroup &group) {
  const int existing = JoinGroupDialog::entryCount(folderPath);

  if (existing > 0) {
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Folder Already Exists"));
    box.setText(QStringLiteral("'%1' already exists and holds %2 item(s).")
                    .arg(QDir::toNativeSeparators(folderPath))
                    .arg(existing));
    box.setInformativeText(QStringLiteral(
        "Replace it to delete everything in it first and start from the "
        "group's files alone.\n\nKeep it to leave what's there and download "
        "only the group's files alongside — the safer choice if you already "
        "have some of them."));
    QPushButton *replaceBtn =
        box.addButton(QStringLiteral("Replace"), QMessageBox::DestructiveRole);
    QPushButton *keepBtn = box.addButton(QStringLiteral("Keep Existing Files"),
                                         QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(keepBtn);
    box.exec();

    if (box.clickedButton() == replaceBtn) {
      // Deleting someone's files needs a second, unmistakable yes.
      const auto confirm = QMessageBox::warning(
          this, QStringLiteral("Delete %1 Item(s)?").arg(existing),
          QStringLiteral("This permanently deletes everything in:\n\n%1\n\n"
                         "The %2 file(s) shared with '%3' are then downloaded "
                         "into the empty folder. This cannot be undone.")
              .arg(QDir::toNativeSeparators(folderPath))
              .arg(group.fileCount)
              .arg(group.name),
          QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel);
      if (confirm != QMessageBox::Yes)
        return false;

      QDir dir(folderPath);
      if (!dir.removeRecursively()) {
        QMessageBox::critical(
            this, QStringLiteral("Could Not Replace Folder"),
            QStringLiteral("Some of '%1' could not be deleted, so nothing was "
                           "downloaded. Check the folder's permissions.")
                .arg(QDir::toNativeSeparators(folderPath)));
        return false;
      }
    } else if (box.clickedButton() != keepBtn) {
      return false;
    }
  }

  if (!QDir().mkpath(folderPath)) {
    QMessageBox::critical(
        this, QStringLiteral("Could Not Create Folder"),
        QStringLiteral("'%1' could not be created. Check that you can write to "
                       "the location you chose.")
            .arg(QDir::toNativeSeparators(folderPath)));
    return false;
  }
  return true;
}

void MainWindow::adoptJoinedFolder(const QString &folderPath,
                                   const ApiGroup &group) {
  // The mapping goes in before the folder is ever watched. A scan calls
  // syncFolderGroup, which creates a brand-new group for a directory it finds
  // without one — and the local folder's name has nothing to do with the
  // group's, so nothing else here could steer it to the group we just joined.
  m_db->storeFolderGroup(folderPath, group.id, group.name);

  m_api->listFiles(group.id, [this, folderPath,
                              group](const QList<ApiFile> &files) {
    // Content, not names, decides what is already here: a file kept from a
    // previous sync may sit under a different name than the group gives it,
    // and re-downloading it would only produce a numbered duplicate.
    const QStringList present =
        QDir(folderPath)
            .entryList(QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden);
    QSet<QString> localHashes;
    for (const QString &name : present) {
      const QString hash =
          contentHashFor(QDir(folderPath).absoluteFilePath(name));
      if (!hash.isEmpty())
        localHashes.insert(hash);
    }

    QList<ApiFile> pending;
    for (const ApiFile &file : files) {
      if (!localHashes.contains(file.contentHash))
        pending << file;
    }

    if (pending.isEmpty()) {
      QMessageBox::information(
          this, QStringLiteral("Nothing To Download"),
          QStringLiteral("'%1' is synced to:\n\n%2\n\nYou already have all "
                         "%3 of its file(s).")
              .arg(group.name, QDir::toNativeSeparators(folderPath))
              .arg(files.size()));
      watchJoinedFolder(folderPath);
      return;
    }

    // Same background row a sync uses. Joining a folder of a hundred PDFs is
    // exactly the case where being pinned to a modal is worst, and the folder
    // is usable as soon as the first files land.
    if (!beginTransfer(group.id, group.name, QStringLiteral("Downloading"),
                       pending.size())) {
      // Something else is already moving files; the mapping is stored, so
      // syncing the folder later finishes the job.
      watchJoinedFolder(folderPath);
      return;
    }

    // Existing names are off limits so a download never overwrites a file
    // that was already there.
    downloadNext(
        group.id, folderPath, pending, present, 0, 0,
        [this, folderPath, group](int downloaded, int skipped, bool canceled) {
          endTransfer();

          QStringList parts;
          parts << QStringLiteral("↓%1 downloaded").arg(downloaded);
          if (skipped > 0) {
            parts << QStringLiteral("%1 not uploaded by anyone yet")
                         .arg(skipped);
          }
          if (canceled)
            parts << QStringLiteral("stopped early — sync to finish");

          showActivity(QStringLiteral("%1 '%2' — %3")
                           .arg(canceled ? QStringLiteral("⏹ Stopped joining")
                                         : QStringLiteral("✓ Joined"),
                                group.name, parts.join(QStringLiteral(", "))),
                       10000);

          // Whatever arrived is real and worth keeping, so the folder is
          // adopted even after a cancel or a failure.
          watchJoinedFolder(folderPath);
        });
  });
}

void MainWindow::watchJoinedFolder(const QString &folderPath) {
  // Watching starts a scan, which is what turns the downloaded PDFs into rows
  // the rest of the app can see — so it happens after the transfer, not before.
  // Its registration pass costs nothing: downloadNext already cached each
  // file's hash and backend id.
  if (m_folderModel->hasFolder(folderPath)) {
    m_watcher->rescanAll();
  } else {
    m_db->saveFolder(folderPath);
    m_folderModel->addFolder(folderPath); // triggers watcher via signal
  }

  reloadGroups([this]() {
    reloadTagVocabulary();
    refreshDetailPane();
  });
}

QString MainWindow::localNameFor(const ApiFile &file,
                                 const QStringList &taken) {
  // The display name was typed on someone else's machine, so it is untrusted:
  // "../../.ssh/authorized_keys" must land as "authorized_keys" inside the
  // folder, never a directory above it.
  QString base = file.fileName;
  base.replace(QLatin1Char('\\'), QLatin1Char('/'));
  base = base.section(QLatin1Char('/'), -1).trimmed();
  while (base.startsWith(QLatin1Char('.')))
    base.remove(0, 1);
  if (base.isEmpty())
    base = QStringLiteral("document.pdf");

  if (!taken.contains(base, Qt::CaseInsensitive))
    return base;

  // Two members can register different PDFs under one display name; both have
  // to exist locally, so the later one is numbered.
  const QString stem = QFileInfo(base).completeBaseName();
  const QString suffix = QFileInfo(base).suffix();
  for (int n = 2; n < 1000; ++n) {
    const QString candidate =
        suffix.isEmpty()
            ? QStringLiteral("%1 (%2)").arg(stem).arg(n)
            : QStringLiteral("%1 (%2).%3").arg(stem).arg(n).arg(suffix);
    if (!taken.contains(candidate, Qt::CaseInsensitive))
      return candidate;
  }
  return base;
}

void MainWindow::downloadNext(int groupId, const QString &folderPath,
                              QList<ApiFile> pending, QStringList taken,
                              int downloaded, int skipped,
                              std::function<void(int, int, bool)> onDone) {
  const int done = downloaded + skipped;

  if (pending.isEmpty() || transferCanceled()) {
    const bool canceled = transferCanceled() && !pending.isEmpty();
    onDone(downloaded, skipped, canceled);
    return;
  }

  const ApiFile file = pending.takeFirst();
  stepTransfer(QStringLiteral("Downloading"), file.fileName, done);

  // Nothing to fetch: registered in the group, but its bytes were never synced.
  if (!file.uploaded) {
    downloadNext(groupId, folderPath, pending, taken, downloaded, skipped + 1,
                 onDone);
    return;
  }

  const QString name = localNameFor(file, taken);
  taken << name;
  const QString localPath = QDir(folderPath).absoluteFilePath(name);

  m_api->downloadFile(
      groupId, file.id, localPath,
      [this, groupId, folderPath, pending, taken, downloaded, skipped, file,
       localPath, onDone]() {
        // Registering the file again after the scan would mean re-hashing it
        // and a round trip per file; both are already known, so they are cached
        // now. Adopting the listing's own uuid — rather than minting a fresh
        // local one — is what lets this machine recognise its own copy again
        // the next time this same content is registered.
        const QFileInfo info(localPath);
        m_db->storeHash(localPath, file.contentHash, info.size(),
                        info.lastModified());
        m_db->adoptFileUuid(localPath, file.uuid);
        m_db->storeRemoteFileId(groupId, file.uuid, file.id, file.contentHash);
        // The scan that turns it into a row has not run yet, so this is
        // remembered rather than drawn — applyFileSyncStates picks it up.
        markFileSyncState(localPath, PdfModel::SyncSynced,
                          QStringLiteral("Stored for the group."));

        downloadNext(groupId, folderPath, pending, taken, downloaded + 1,
                     skipped, onDone);
      },
      [this, groupId, folderPath, pending, taken, downloaded, skipped, file,
       onDone](const ApiError &error) {
        // One file the group never uploaded should not end the whole download;
        // anything else means the next file would fail the same way.
        if (error.code == QLatin1String(ApiError::NotUploaded)) {
          downloadNext(groupId, folderPath, pending, taken, downloaded,
                       skipped + 1, onDone);
          return;
        }
        showError(error);
        // Whatever did arrive is real and worth keeping, so the caller still
        // gets the totals — a later Sync picks up the rest.
        onDone(downloaded, skipped, true);
      });
}

// ─────────────────────────────────────────────────────────────────────────────
//  Sync
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::onSyncGroup() {
  const int groupId = activeGroupId();
  const ApiGroup group = groupById(groupId);
  if (!group.isValid())
    return;

  // The spam guard, and the reason it lives here rather than on the button: the
  // status-bar banner starts a sync too, and a run can be well under way before
  // any transfer has opened — registering files and flushing queued tags takes
  // round trips of its own. Both entry points meet at this line.
  if (m_syncingGroup == groupId) {
    showActivity(
        QStringLiteral("'%1' is already syncing — this is it").arg(group.name),
        5000);
    return;
  }
  if (m_syncingGroup >= 0 || transferActive()) {
    // Name the folder that is holding things up. A transfer knows its own name
    // even when no sync owns it — joining a shared folder downloads too.
    const ApiGroup busy = groupById(m_syncingGroup);
    QString busyName = busy.isValid() ? busy.name : m_transfer.groupName;
    if (busyName.isEmpty())
      busyName = QStringLiteral("Another folder");
    showActivity(QStringLiteral("'%1' is busy right now — try '%2' again once "
                                "it has finished")
                     .arg(busyName, group.name),
                 6000);
    return;
  }

  m_syncingGroup = groupId;
  updateSyncButton();
  showActivity(QStringLiteral("Syncing '%1'…").arg(group.name));

  // Local work first — registrations, then tags and notes — so the status we
  // then ask for already accounts for everything this machine was sitting on.
  // This is also what turns a queued tag into a real one: the file gets
  // registered here, and its waiting edits go up immediately behind it.
  syncPendingData(groupId, [this, groupId, group]() {
    m_api->syncStatus(
        groupId,
        [this, groupId, group](const ApiSyncStatus &status) {
          applyFileSyncStates(groupId, status);
          runSync(groupId, group, planSync(groupId, status));
        },
        [this, groupId](const ApiError &error) {
          finishSync(groupId);
          showError(error);
        });
  });
}

void MainWindow::finishSync(int groupId) {
  if (m_syncingGroup == groupId)
    m_syncingGroup = -1;
  updateSyncButton();
}

void MainWindow::runSync(int groupId, const ApiGroup &group,
                         const SyncPlan &plan) {
  const QString folderPath = m_db->folderForGroup(groupId);

  if (plan.toUpload.isEmpty() && plan.toDownload.isEmpty()) {
    // "Nothing to move" and "up to date" are not the same sentence. The badge,
    // the banner and the Sync button all count an unregistered file as an
    // upload, so claiming this folder is up to date while any remain would
    // contradict the three indicators still pointing at it — and syncPendingData
    // has already had its go at registering them by the time we get here, so
    // these are the ones it could not.
    if (plan.unregistered > 0) {
      showActivity(QStringLiteral("⚠ '%1' — %2 file(s) could not be shared "
                                  "with the group; try syncing again")
                       .arg(group.name)
                       .arg(plan.unregistered),
                   8000);
      finishSync(groupId);
      refreshAllSyncCounts(true);
      return;
    }

    // Not worth a modal: the user asked a question and the answer is "nothing".
    // Interrupting them to say so would be the only interruption in the whole
    // flow, and it would be the one carrying the least news.
    showActivity(QStringLiteral("✓ '%1' is already up to date").arg(group.name),
                 6000);
    finishSync(groupId);
    refreshAllSyncCounts(true);
    return;
  }

  const QList<ApiFile> toDownload = plan.toDownload;
  // One bar for both halves, so the count does not restart halfway through.
  const int totalFiles = plan.toUpload.size() + toDownload.size();
  if (!beginTransfer(groupId, group.name,
                     plan.toUpload.isEmpty() ? QStringLiteral("Downloading")
                                             : QStringLiteral("Uploading"),
                     totalFiles)) {
    finishSync(groupId);
    return;
  }

  const int uploadCount = plan.toUpload.size();

  // Uploads before downloads: a member who is both ahead and behind should
  // hand over what only they have before spending time pulling.
  const auto startDownloads = [this, groupId, group, folderPath, toDownload,
                               uploadCount](int uploaded, int uploadSkipped,
                                            bool canceled) {
    const auto report = [this, groupId, group, uploaded, uploadSkipped](
                            int downloaded, int downloadSkipped, bool stopped) {
      endTransfer();
      finishSync(groupId);

      QStringList parts;
      if (uploaded > 0)
        parts << QStringLiteral("↑%1 uploaded").arg(uploaded);
      if (downloaded > 0)
        parts << QStringLiteral("↓%1 downloaded").arg(downloaded);
      if (uploadSkipped > 0)
        parts << QStringLiteral("%1 already stored").arg(uploadSkipped);
      if (downloadSkipped > 0)
        parts << QStringLiteral("%1 not uploaded by anyone yet")
                     .arg(downloadSkipped);
      if (parts.isEmpty())
        parts << QStringLiteral("nothing to move");

      showActivity(QStringLiteral("%1 '%2' — %3")
                       .arg(stopped ? QStringLiteral("⏹ Stopped syncing")
                                    : QStringLiteral("✓ Synced"),
                            group.name, parts.join(QStringLiteral(", "))),
                   stopped ? 10000 : 8000);

      // Downloaded PDFs are only files on disk until a scan turns them into
      // rows, which is also what re-registers them locally.
      if (downloaded > 0)
        m_watcher->rescanAll();

      refreshAllSyncCounts(true);
      refreshDetailPane();
    };

    if (canceled || toDownload.isEmpty()) {
      report(0, 0, canceled);
      return;
    }

    // The download half counts its own files from zero; the bar carries on from
    // where the uploads left it.
    m_transfer.base = uploadCount;
    stepTransfer(QStringLiteral("Downloading"), QString{}, 0);

    // Names already in the folder are off limits, so a re-download never
    // overwrites a file that is sitting there under the same name.
    const QStringList taken =
        QDir(folderPath)
            .entryList(QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden);
    downloadNext(groupId, folderPath, toDownload, taken, 0, 0, report);
  };

  if (plan.toUpload.isEmpty()) {
    startDownloads(0, 0, false);
    return;
  }

  uploadNext(groupId, plan.toUpload, 0, 0, startDownloads);
}

void MainWindow::syncPendingData(int groupId, std::function<void()> onDone) {
  const QString folderPath = m_db->folderForGroup(groupId);
  QStringList pendingFiles;
  if (!folderPath.isEmpty()) {
    for (const QString &filePath : filesIn(folderPath)) {
      const QString uuid = m_db->fileUuid(filePath);
      if (!uuid.isEmpty() && m_db->remoteFileId(groupId, uuid) >= 0)
        continue;
      pendingFiles << filePath;
    }
  }

  // Only this folder's files. A tag written on a PDF in some other watched
  // directory belongs to *that* directory's group, and sending it here would
  // register the file in the wrong one — a file's group is decided by where it
  // sits, and nothing else is allowed to decide it either.
  const QSet<int> mine = filesWithPendingMetadata(folderPath);
  // By value: this outlives the call, riding through the callback chain below.
  const auto onlyMine = [mine](const QList<int> &ids) {
    QList<int> kept;
    for (const int id : ids) {
      if (mine.contains(id))
        kept << id;
    }
    return kept;
  };

  // Vocabulary edits first, then registrations, then the per-file edits
  // waiting on them: a rename or delete of a tag name should already have
  // landed by the time a file's own tag assignment might reference it, and a
  // file nobody had shared yet finally has somewhere to go once registered.
  const QList<int> pendingOps = m_db->pendingTagOpIds(folderPath);
  syncNextPendingTagOp(groupId, pendingOps, [this, groupId, folderPath,
                                             pendingFiles, onlyMine, onDone]() {
    syncNextPendingFile(groupId, pendingFiles, [this, groupId, folderPath,
                                                onlyMine, onDone]() {
      const QList<int> pendingTags = onlyMine(m_db->getFilesWithPendingTags());
      syncNextPendingTag(groupId, pendingTags, [this, groupId, folderPath,
                                                onlyMine, onDone]() {
        const QList<int> pendingNotes = onlyMine(m_db->getFilesWithPendingNotes());
        syncNextPendingNote(groupId, pendingNotes,
                            [this, folderPath, onDone]() {
                              refreshPendingMetaMarks(folderPath);
                              // onDone is optional — callers that only want
                              // the drain to happen (syncFolderGroup's, e.g.)
                              // pass none.
                              if (onDone)
                                onDone();
                            });
      });
    });
  });
}

void MainWindow::syncNextPendingTagOp(int groupId, QList<int> pendingOpIds,
                                      std::function<void()> onDone) {
  if (pendingOpIds.isEmpty()) {
    onDone();
    return;
  }
  const int opId = pendingOpIds.takeFirst();
  const DatabaseManager::PendingTagOp op = m_db->pendingTagOp(opId);
  if (op.id < 0) {
    // Gone already — a concurrent drain (sign-in and a reconnect landing
    // close together) beat this one to it.
    syncNextPendingTagOp(groupId, pendingOpIds, onDone);
    return;
  }

  const auto done = [this, groupId, pendingOpIds, onDone, opId]() {
    m_db->removePendingTagOp(opId);
    syncNextPendingTagOp(groupId, pendingOpIds, onDone);
  };
  // Left queued on failure — retried on the next drain rather than blocking
  // whatever else is waiting behind it.
  const auto skip = [this, groupId, pendingOpIds, onDone]() {
    syncNextPendingTagOp(groupId, pendingOpIds, onDone);
  };

  if (op.op == QStringLiteral("create")) {
    m_api->createTag(
        groupId, op.tagName, [done](const ApiTag &) { done(); },
        [skip](const ApiError &) { skip(); });
    return;
  }

  // Rename/delete: the local mirror has no stored server-side id for a
  // group's tag, so it is resolved by name against the group's current
  // vocabulary first — the same lazy-by-name shape resolveRemoteFile() uses
  // for files.
  m_api->listGroupTags(
      groupId,
      [this, groupId, op, done, skip](const QList<ApiTag> &tags) {
        int foundId = -1;
        for (const ApiTag &t : tags) {
          if (t.name.compare(op.tagName, Qt::CaseInsensitive) == 0) {
            foundId = t.id;
            break;
          }
        }
        if (foundId < 0) {
          // Already gone (or renamed) on the server under this name —
          // nothing left to apply. reloadTagVocabulary() reconciles the
          // local mirror if this device's copy was actually wrong.
          done();
          return;
        }
        if (op.op == QStringLiteral("rename"))
          m_api->renameTag(groupId, foundId, op.newName,
                           [done](const ApiTag &) { done(); },
                           [skip](const ApiError &) { skip(); });
        else
          m_api->deleteTag(groupId, foundId, [done]() { done(); },
                           [skip](const ApiError &) { skip(); });
      },
      [skip](const ApiError &) { skip(); });
}

void MainWindow::syncPendingTagsAndNotes(int groupId, const QString &folderPath) {
  if (groupId < 0 || folderPath.isEmpty())
    return;

  // Only files the group already knows about — an unregistered file's tags
  // or notes stay queued until an actual sync registers it. Checked once up
  // front rather than per-drain-step, since knownRemoteFileId() never
  // registers anything itself (that's the whole reason it's safe to call
  // outside of a sync) but a stale answer would still be wrong to act on.
  const QSet<int> mine = filesWithPendingMetadata(folderPath);
  const auto registeredOnly = [this, groupId](const QList<int> &ids) {
    const QList<PdfFile> all = m_pdfModel->allFiles();
    QList<int> kept;
    for (const int fileId : ids) {
      for (const PdfFile &f : all) {
        if (f.id == fileId && knownRemoteFileId(groupId, f.filePath) >= 0) {
          kept << fileId;
          break;
        }
      }
    }
    return kept;
  };

  const QList<int> pendingOps = m_db->pendingTagOpIds(folderPath);
  syncNextPendingTagOp(groupId, pendingOps, [this, groupId, folderPath, mine,
                                             registeredOnly]() {
    QList<int> pendingTags;
    for (const int fileId : m_db->getFilesWithPendingTags())
      if (mine.contains(fileId))
        pendingTags << fileId;
    pendingTags = registeredOnly(pendingTags);

    syncNextPendingTag(groupId, pendingTags, [this, groupId, folderPath, mine,
                                              registeredOnly]() {
      QList<int> pendingNotes;
      for (const int fileId : m_db->getFilesWithPendingNotes())
        if (mine.contains(fileId))
          pendingNotes << fileId;
      pendingNotes = registeredOnly(pendingNotes);

      syncNextPendingNote(groupId, pendingNotes, [this, folderPath]() {
        refreshPendingMetaMarks(folderPath);
      });
    });
  });
}

void MainWindow::syncNextPendingFile(int groupId, QStringList pending,
                                     std::function<void()> onDone) {
  if (pending.isEmpty()) {
    onDone();
    return;
  }
  const QString filePath = pending.takeFirst();
  resolveRemoteFile(
      groupId, filePath,
      [this, groupId, pending, onDone](int) {
        syncNextPendingFile(groupId, pending, onDone);
      },
      [this, groupId, pending, onDone](const ApiError &error) {
        // One file failing is not the rest failing: a PDF that cannot be read
        // here, or one the server rejects on its own merits, must not strand
        // every file queued behind it as unregistered — they would be counted
        // as uploads by a badge that no sync could then clear.
        //
        // An unreachable server is the one exception. Every file after this one
        // would only wait out the same timeout to reach the same answer, so the
        // queue stops and stays queued for the next attempt.
        if (error.isNetworkFailure()) {
          onDone();
          return;
        }
        syncNextPendingFile(groupId, pending, onDone);
      });
}

void MainWindow::syncNextPendingTag(int groupId, QList<int> pendingFiles,
                                    std::function<void()> onDone) {
  if (pendingFiles.isEmpty()) {
    onDone();
    return;
  }
  const int fileId = pendingFiles.takeFirst();
  const QList<PdfFile> files = m_pdfModel->allFiles();
  PdfFile target;
  for (const PdfFile &f : files) {
    if (f.id == fileId) {
      target = f;
      break;
    }
  }
  if (!target.isValid()) {
    syncNextPendingTag(groupId, pendingFiles, onDone);
    return;
  }

  resolveRemoteFile(
      groupId, target.filePath,
      [this, groupId, target, fileId, pendingFiles, onDone](int remoteFileId) {
        const QStringList tags = m_db->getFileTags(fileId);
        m_api->setFileTags(groupId, remoteFileId, tags,
                           [this, fileId, groupId, pendingFiles,
                            onDone](const QList<ApiTag> &) {
                             m_db->setPendingTags(fileId, false);
                             syncNextPendingTag(groupId, pendingFiles, onDone);
                           });
      },
      [this, groupId, pendingFiles, onDone](const ApiError &) {
        syncNextPendingTag(groupId, pendingFiles, onDone);
      });
}

void MainWindow::syncNextPendingNote(int groupId, QList<int> pendingFiles,
                                     std::function<void()> onDone) {
  if (pendingFiles.isEmpty()) {
    onDone();
    return;
  }
  const int fileId = pendingFiles.takeFirst();
  const auto next = [this, groupId, pendingFiles, onDone]() {
    syncNextPendingNote(groupId, pendingFiles, onDone);
  };
  QString path;
  for (const PdfFile &f : m_pdfModel->allFiles()) {
    if (f.id == fileId) {
      path = f.filePath;
      break;
    }
  }
  const QString uuid = path.isEmpty() ? QString() : m_db->fileUuid(path);
  if (uuid.isEmpty()) {
    next();
    return;
  }

  // Unlike writing a note, syncing is the moment a file joins its group, so
  // registering it here is what lets notes made before that go up.
  resolveRemoteFile(
      groupId, path,
      [this, uuid, next](int) { m_store->sync(uuid, next); },
      [next](const ApiError &) { next(); });
}

void MainWindow::uploadNext(int groupId, QList<ApiFile> pending, int uploaded,
                            int skipped,
                            std::function<void(int, int, bool)> onDone) {
  const int done = uploaded + skipped;

  if (pending.isEmpty() || transferCanceled()) {
    const bool canceled = transferCanceled() && !pending.isEmpty();
    onDone(uploaded, skipped, canceled);
    return;
  }

  const ApiFile file = pending.takeFirst();

  // The backend knows the file by its listing; the local path that maps to
  // its uuid is the copy on this machine to send, if it is still there.
  QString localPath = m_db->pathForUuid(file.uuid);
  if (!localPath.isEmpty() && !QFileInfo::exists(localPath))
    localPath.clear();

  if (localPath.isEmpty()) {
    // Another member registered it; we simply do not hold a copy to upload.
    uploadNext(groupId, pending, uploaded, skipped + 1, onDone);
    return;
  }

  stepTransfer(QStringLiteral("Uploading"), file.fileName, done);
  // The row for this file says what is happening to it, so the answer is in
  // the same place the user is already looking.
  markFileSyncState(localPath, PdfModel::SyncTransferring,
                    QStringLiteral("Uploading…"));

  m_api->uploadFile(
      groupId, file.id, localPath,
      [this, groupId, pending, uploaded, skipped, localPath,
       onDone](const ApiUploadResult &result) {
        markFileSyncState(localPath, PdfModel::SyncSynced,
                          QStringLiteral("Stored for the group."));
        uploadNext(groupId, pending, uploaded + (result.uploaded ? 1 : 0),
                   skipped + (result.uploaded ? 0 : 1), onDone);
      },
      [this, uploaded, skipped, localPath, onDone](const ApiError &error) {
        markFileSyncState(localPath, PdfModel::SyncLocalOnly,
                          QStringLiteral("Upload failed — still only on this "
                                         "machine."));
        showError(error);
        // Reported as a stop rather than a completion: the rest never went up,
        // and the download half should not run on the back of a failure.
        onDone(uploaded, skipped, true);
      });
}

void MainWindow::onSearchTextChanged(const QString &text) {
  m_proxy->setSearchText(text);
  m_textSearchDelay->start(250);
  updateStatusBar();
}

void MainWindow::runTextSearch() {
  const QString text = m_proxy->searchText();
  // A word or two of text is worth a look; one or two letters match everything.
  const QStringList paths =
      text.size() >= 3 ? m_db->pathsMatchingText(text) : QStringList{};
  m_proxy->setTextMatches(QSet<QString>(paths.cbegin(), paths.cend()));
  updateStatusBar();
}

void MainWindow::openTagManager() {
  // The vocabulary is edited against the local mirror regardless of
  // group/login state, exactly like onEditTagsRequested() — there just has to
  // be a folder in context to name in the dialog title and to queue edits
  // against until it has a group.
  const QString folderPath = activeFolderPath();
  if (folderPath.isEmpty())
    return;

  const int groupId = activeGroupId();
  const QString groupName =
      groupId >= 0 ? activeGroup().name : groupNameForFolder(folderPath);

  TagManagerDialog dlg(m_api, m_tagCtrl, folderPath, groupId, groupName, this);
  connect(&dlg, &TagManagerDialog::tagsChanged, this, [this]() {
    reloadTagVocabulary();
    m_folderPanel->refresh();
  });
  connect(&dlg, &TagManagerDialog::vocabularyOpPending, this,
          [this, folderPath](TagVocabOp op, const QString &name,
                             const QString &newName) {
            pushTagVocabularyOp(folderPath, op, name, newName);
          });
  dlg.exec();
  m_folderPanel->refresh();
}

void MainWindow::openSettings() {
  openSettingsAt(int(SettingsDialog::Page::General), this);
}

void MainWindow::openSettingsAt(int page, QWidget *over) {
  SettingsDialog dlg(m_db, over ? over : this);
  dlg.showPage(SettingsDialog::Page(page));
  connect(&dlg, &SettingsDialog::darkModeChanged, this,
          &MainWindow::applyDarkTheme);
  connect(&dlg, &SettingsDialog::panelsChanged, this,
          &MainWindow::applyPanelVisibility);
  connect(&dlg, &SettingsDialog::serverChanged, this,
          [this](const QString &serverUrl) {
            // A different server means different accounts and ids entirely.
            m_api->clearSession();
            m_api->setBaseUrl(QUrl(serverUrl));
            onSignOut();
            promptSignIn();
          });
  dlg.exec();
}

void MainWindow::updateStatusBar() {
  const int total = m_pdfModel->totalCount();
  const int visible = m_proxy->rowCount();

  if (total == visible)
    m_statusLabel->setText(
        QStringLiteral("%1 paper%2")
            .arg(total)
            .arg(total == 1 ? QLatin1String("") : QLatin1String("s")));
  else
    m_statusLabel->setText(
        QStringLiteral("%1 of %2 papers").arg(visible).arg(total));

  int recent = 0;
  int unread = 0;
  for (const PdfFile &file : m_pdfModel->allFiles()) {
    recent += SearchFilterProxy::inCollection(SearchFilterProxy::Collection::Recent, file.lastOpened);
    unread += SearchFilterProxy::inCollection(SearchFilterProxy::Collection::Unread, file.lastOpened);
  }
  m_folderPanel->setCounts(total, recent, unread);
  showCurrentView();
}

void MainWindow::onScanFinished(const QString &folder) {
  m_scanLabel->setText(
      QStringLiteral("✓ Scanned: %1").arg(QDir(folder).dirName()));

  // Clear the message after 3 seconds
  QTimer::singleShot(3000, m_scanLabel, [this]() { m_scanLabel->clear(); });

  // The scan is what tells us which directories under this root hold PDFs, so
  // it is also when their groups get created and their files registered.
  // Anything already known to the backend is skipped, so a rescan is cheap.
  reconcileFoldersUnder(folder);

  // A scan is the only way a file appearing or disappearing on disk is ever
  // noticed, so it is also the moment the counts stop being trustworthy.
  refreshAllSyncCounts(true);
}

QWidget *MainWindow::buildDetailPane() {
  auto *scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("detailScroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setMinimumWidth(260);

  auto *pane = new QWidget;
  pane->setObjectName(QStringLiteral("detailPane"));
  auto *root = new QVBoxLayout(pane);
  root->setContentsMargins(16, 16, 16, 16);
  root->setSpacing(6);

  // ── The paper ─────────────────────────────────────────────────────────────
  m_detailHint = new QLabel(pane);
  m_detailHint->setObjectName(QStringLiteral("detailHint"));
  m_detailHint->setWordWrap(true);
  root->addWidget(m_detailHint);

  m_fileBlock = new QWidget(pane);
  auto *fileLayout = new QVBoxLayout(m_fileBlock);
  fileLayout->setContentsMargins(0, 0, 0, 0);
  fileLayout->setSpacing(12);

  auto *titles = new QVBoxLayout;
  titles->setSpacing(4);
  m_detailTitle = new QLabel(m_fileBlock);
  m_detailTitle->setObjectName(QStringLiteral("detailTitle"));
  m_detailTitle->setWordWrap(true);
  m_detailTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_detailMeta = new QLabel(m_fileBlock);
  m_detailMeta->setObjectName(QStringLiteral("detailMeta"));
  m_detailMeta->setWordWrap(true);
  // Tags belong to the paper, so they sit with its name, not in a section.
  m_detailTags = new QLabel(m_fileBlock);
  m_detailTags->setObjectName(QStringLiteral("detailTags"));
  m_detailTags->setWordWrap(true);
  m_detailTags->setTextFormat(Qt::RichText);
  titles->addWidget(m_detailTitle);
  titles->addWidget(m_detailMeta);
  titles->addSpacing(2);
  titles->addWidget(m_detailTags);
  fileLayout->addLayout(titles);
  connect(m_detailTags, &QLabel::linkActivated, this, [this]() {
    if (!m_selectedFilePath.isEmpty())
      onEditTagsRequested(m_selectedFilePath);
  });

  auto *actions = new QHBoxLayout;
  actions->setSpacing(6);
  auto *openBtn = new QPushButton(QStringLiteral("Open"), m_fileBlock);
  openBtn->setToolTip(QStringLiteral(
      "Read it here, with the group's highlights and notes (Enter)"));
  auto *revealBtn = new QPushButton(QStringLiteral("Show in Folder"), m_fileBlock);
  actions->addWidget(openBtn);
  actions->addWidget(revealBtn);
  actions->addStretch();
  fileLayout->addLayout(actions);
  connect(openBtn, &QPushButton::clicked, this, [this]() {
    if (!m_selectedFilePath.isEmpty())
      onFileActivated(m_selectedFilePath);
  });
  connect(revealBtn, &QPushButton::clicked, this, [this]() {
    if (!m_selectedFilePath.isEmpty())
      PdfOpener::reveal(m_selectedFilePath);
  });

  root->addWidget(m_fileBlock);

  // ── Sync ──────────────────────────────────────────────────────────────────
  // The folder's one everyday action, so it sits right under the paper in a
  // card of its own, outside the sections that fold away.
  m_syncCard = new QFrame(pane);
  m_syncCard->setObjectName(QStringLiteral("detailCard"));
  auto *syncLayout = new QVBoxLayout(m_syncCard);
  syncLayout->setContentsMargins(14, 12, 14, 14);
  syncLayout->setSpacing(3);
  m_groupHeader = new QLabel(m_syncCard);
  m_groupHeader->setObjectName(QStringLiteral("groupName"));
  m_groupHeader->setWordWrap(true);
  m_syncStatus = new QLabel(m_syncCard);
  m_syncStatus->setObjectName(QStringLiteral("detailMeta"));
  m_syncStatus->setWordWrap(true);
  m_syncBtn = new QPushButton(QStringLiteral("Sync"), m_syncCard);
  m_syncBtn->setObjectName(QStringLiteral("primaryButton"));
  syncLayout->addWidget(m_groupHeader);
  syncLayout->addWidget(m_syncStatus);
  syncLayout->addSpacing(8);
  syncLayout->addWidget(m_syncBtn);
  root->addSpacing(10);
  root->addWidget(m_syncCard);

  m_infoSection = new DetailSection(QStringLiteral("info"), QStringLiteral("Info"), pane);
  m_detailInfo = new QLabel(m_infoSection);
  m_detailInfo->setObjectName(QStringLiteral("detailInfo"));
  m_detailInfo->setWordWrap(true);
  m_detailInfo->setTextFormat(Qt::RichText);
  m_detailInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_infoSection->body()->addWidget(m_detailInfo);
  root->addSpacing(8);
  root->addWidget(m_infoSection);

  // ── Signed out: one invitation instead of a wall of disabled controls ─────
  m_signInCard = new QFrame(pane);
  m_signInCard->setObjectName(QStringLiteral("detailCard"));
  auto *card = new QVBoxLayout(m_signInCard);
  card->setContentsMargins(14, 12, 14, 14);
  card->setSpacing(6);
  auto *cardTitle = new QLabel(QStringLiteral("Read together"), m_signInCard);
  cardTitle->setObjectName(QStringLiteral("cardTitle"));
  auto *cardText = new QLabel(
      QStringLiteral("Sign in to share a folder with your group. Its papers, "
                     "tags, highlights and notes then stay in sync for "
                     "everyone in it."),
      m_signInCard);
  cardText->setObjectName(QStringLiteral("cardText"));
  cardText->setWordWrap(true);
  auto *signInBtn = new QPushButton(QStringLiteral("Sign In…"), m_signInCard);
  signInBtn->setObjectName(QStringLiteral("primaryButton"));
  signInBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  connect(signInBtn, &QPushButton::clicked, m_signInAction, &QAction::trigger);
  card->addWidget(cardTitle);
  card->addWidget(cardText);
  card->addSpacing(4);
  card->addWidget(signInBtn);
  root->addSpacing(8);
  root->addWidget(m_signInCard);

  // ── Group ─────────────────────────────────────────────────────────────────
  // Not a picker: the file's folder decides its group, so this only reports
  // which group that is and who is in it.
  auto *groupSection = new DetailSection(QStringLiteral("group"),
                                         QStringLiteral("Group"), pane);
  m_groupBlock = groupSection;
  QVBoxLayout *groupLayout = groupSection->body();
  auto *moreBtn = new QToolButton(groupSection);
  moreBtn->setObjectName(QStringLiteral("detailMore"));
  moreBtn->setIcon(ReaderStyle::icon(ReaderStyle::Icon::More));
  moreBtn->setPopupMode(QToolButton::InstantPopup);
  moreBtn->setToolTip(QStringLiteral("More group actions"));
  moreBtn->setAccessibleName(QStringLiteral("More group actions"));
  auto *groupMenu = new QMenu(moreBtn);
  m_renameGroupAction = groupMenu->addAction(QStringLiteral("Rename Group…"));
  m_leaveGroupAction = groupMenu->addAction(QStringLiteral("Leave Group…"));
  groupMenu->addSeparator();
  // Rare and irreversible for anyone holding the old code or the files, so
  // these sit one level down rather than beside the everyday buttons.
  m_rotateCodeAction = groupMenu->addAction(QStringLiteral("Replace Share Code…"));
  m_deleteGroupAction = groupMenu->addAction(QStringLiteral("Delete for Everyone…"));
  moreBtn->setMenu(groupMenu);
  groupSection->actions()->addWidget(moreBtn);

  m_groupMeta = new QLabel(groupSection);
  m_groupMeta->setObjectName(QStringLiteral("detailMeta"));
  m_groupMeta->setWordWrap(true);
  groupLayout->addWidget(m_groupMeta);

  // The code that lets someone else join this group. Shown rather than hidden
  // behind a dialog, because handing it to a teammate is the whole workflow.
  auto *codeRow = new QHBoxLayout;
  codeRow->setSpacing(6);
  m_shareCodeLabel = new QLabel(groupSection);
  m_shareCodeLabel->setObjectName(QStringLiteral("shareCode"));
  m_shareCodeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_shareBtn = new QPushButton(QStringLiteral("Copy"), groupSection);
  m_shareBtn->setObjectName(QStringLiteral("detailSectionAction"));
  m_shareBtn->setCursor(Qt::PointingHandCursor);
  codeRow->addWidget(m_shareCodeLabel, 1);
  codeRow->addWidget(m_shareBtn);
  groupLayout->addLayout(codeRow);

  m_membersTitle = new QLabel(QStringLiteral("Members"), groupSection);
  m_membersTitle->setObjectName(QStringLiteral("detailSubhead"));
  groupLayout->addSpacing(4);
  groupLayout->addWidget(m_membersTitle);
  auto *memberBody = new QWidget(groupSection);
  m_membersLayout = new QVBoxLayout(memberBody);
  m_membersLayout->setContentsMargins(0, 0, 0, 0);
  m_membersLayout->setSpacing(2);
  m_membersLayout->addStretch();
  groupLayout->addWidget(memberBody);

  m_inviteRow = new QWidget(groupSection);
  auto *inviteLayout = new QHBoxLayout(m_inviteRow);
  inviteLayout->setContentsMargins(0, 4, 0, 0);
  inviteLayout->setSpacing(6);
  m_inviteEdit = new QLineEdit(m_inviteRow);
  m_inviteEdit->setPlaceholderText(QStringLiteral("teammate@example.com"));
  m_inviteBtn = new QPushButton(QStringLiteral("Invite"), m_inviteRow);
  inviteLayout->addWidget(m_inviteEdit, 1);
  inviteLayout->addWidget(m_inviteBtn);
  groupLayout->addWidget(m_inviteRow);

  // ── Summary ───────────────────────────────────────────────────────────────
  // What someone who has not read the paper should know. Comments on passages
  // stay in the reader.
  m_notesSection = new DetailSection(QStringLiteral("summary"),
                                     QStringLiteral("Summary"), pane);
  m_notesBlock = m_notesSection;
  QVBoxLayout *notesLayout = m_notesSection->body();
  auto *noteBody = new QWidget(m_notesSection);
  m_notesLayout = new QVBoxLayout(noteBody);
  m_notesLayout->setContentsMargins(0, 0, 0, 0);
  m_notesLayout->setSpacing(8);
  m_notesLayout->addStretch();
  notesLayout->addWidget(noteBody);
  m_noteEdit = new QTextEdit(m_notesSection);
  m_noteEdit->setObjectName(QStringLiteral("summaryEdit"));
  m_noteEdit->setAcceptRichText(false);
  m_noteEdit->setPlaceholderText(QStringLiteral("Add to the summary…"));
  m_noteEdit->setMaximumHeight(80);
  notesLayout->addWidget(m_noteEdit);
  m_addNoteBtn = new QPushButton(QStringLiteral("Add"), m_notesSection);
  notesLayout->addWidget(m_addNoteBtn, 0, Qt::AlignRight);
  root->addWidget(groupSection);
  root->addWidget(m_notesSection);
  root->addStretch();

  connect(m_renameGroupAction, &QAction::triggered, this,
          &MainWindow::onRenameGroup);
  connect(m_leaveGroupAction, &QAction::triggered, this,
          &MainWindow::onLeaveGroup);
  connect(m_deleteGroupAction, &QAction::triggered, this,
          &MainWindow::onDeleteGroupForEveryone);
  connect(m_rotateCodeAction, &QAction::triggered, this,
          &MainWindow::onRotateShareCode);
  connect(m_syncBtn, &QPushButton::clicked, this, &MainWindow::onSyncGroup);
  connect(m_shareBtn, &QPushButton::clicked, this,
          &MainWindow::onCopyShareCode);
  connect(m_addNoteBtn, &QPushButton::clicked, this, &MainWindow::onAddNote);
  connect(m_inviteBtn, &QPushButton::clicked, this,
          &MainWindow::onInviteMember);
  connect(m_inviteEdit, &QLineEdit::returnPressed, this,
          &MainWindow::onInviteMember);

  scroll->setWidget(pane);
  return scroll;
}

void MainWindow::refreshDetailPane() {
  if (!m_detailTitle)
    return;

  const PdfFile file = m_pdfModel->fileByPath(m_selectedFilePath);
  const bool hasFile = file.isValid();
  const bool online = m_api && m_api->isAuthenticated();

  m_fileBlock->setVisible(hasFile);
  m_infoSection->setVisible(hasFile);
  m_detailHint->setVisible(!hasFile);
  m_detailHint->setText(
      online ? QStringLiteral("Select a paper to see its details and the "
                              "group's notes on it.")
             : QStringLiteral("Select a paper to see its details."));

  if (hasFile) {
    // The wrapped text carries invisible break points, so the untouched name
    // stays reachable on hover.
    m_detailTitle->setText(breakableText(file.fileName));
    m_detailTitle->setToolTip(file.fileName);

    QStringList meta{QDir(file.folderPath).dirName(), file.formattedSize()};
    if (file.pageCount > 0)
      meta << (file.pageCount == 1
                   ? QStringLiteral("1 page")
                   : QStringLiteral("%1 pages").arg(file.pageCount));
    m_detailMeta->setText(meta.join(QStringLiteral("  ·  ")));

    // The dot on the row says which state this file is in; the pane is where
    // there is room to say what that means and what would change it.
    QString state;
    if (online) {
      switch (m_pdfModel->syncState(file.filePath)) {
      case PdfModel::SyncSynced:
        state = QStringLiteral("Shared with the group");
        break;
      case PdfModel::SyncTransferring:
        state = QStringLiteral("Transferring now…");
        break;
      case PdfModel::SyncLocalOnly:
        state = QStringLiteral("Only on this computer — sync to share it");
        break;
      case PdfModel::SyncUnknown:
        break;
      }
    }

    const auto row = [](const QString &key, const QString &value) {
      return QStringLiteral("<tr><td style='color:#8a8d95; padding:3px 14px 3px 0;'>%1</td>"
                            "<td style='padding:3px 0;'>%2</td></tr>")
          .arg(key, value);
    };
    QString rows;
    rows += row(QStringLiteral("Opened"),
                file.lastOpened.isValid() ? PdfModel::relativeDate(file.lastOpened)
                                          : QStringLiteral("Never"));
    if (file.lastModified.isValid())
      rows += row(QStringLiteral("Modified"), PdfModel::relativeDate(file.lastModified));
    rows += row(QStringLiteral("Location"), breakableText(file.folderPath).toHtmlEscaped());
    if (!state.isEmpty())
      rows += row(QStringLiteral("Sharing"), state);
    m_detailInfo->setText(QStringLiteral("<table cellspacing='0' cellpadding='0'>%1</table>").arg(rows));
    m_detailInfo->setToolTip(file.filePath);

    QStringList tags;
    for (const QString &tag : file.tags)
      tags << QStringLiteral("<span style='background:#2b2e34; color:#d4d7dc;'>&nbsp;%1&nbsp;</span>")
                  .arg(tag.toHtmlEscaped());
    tags << QStringLiteral("<a href='tags' style='color:#8ab4ff; text-decoration:none;'>%1</a>")
                .arg(file.tags.isEmpty() ? QStringLiteral("+ Add tags") : QStringLiteral("Edit tags"));
    m_detailTags->setText(QStringLiteral("<div style='line-height:170%;'>%1</div>")
                              .arg(tags.join(QStringLiteral("&nbsp; "))));
  }

  m_signInCard->setVisible(!online);
  refreshGroupHeader();

  const ApiGroup group = activeGroup();
  const bool hasGroup = group.isValid();
  const bool isOwner = hasGroup && group.isOwner();
  const bool groupShown = online && !activeFolderPath().isEmpty();
  m_groupBlock->setVisible(groupShown);
  m_syncCard->setVisible(groupShown);

  // Only the group's owner — whoever added the folder, unless they handed it on — may rename it
  // or change who is in it. Everyone else gets the roster and a way out.
  m_renameGroupAction->setEnabled(isOwner && !group.isPersonal);
  m_leaveGroupAction->setEnabled(hasGroup && !group.isPersonal);
  m_leaveGroupAction->setToolTip(
      isOwner ? QStringLiteral("Leave this group; it passes to the member who "
                               "has been in it longest.")
              : QString{});
  m_deleteGroupAction->setEnabled(isOwner && !group.isPersonal);
  m_syncBtn->setEnabled(hasGroup);
  // Only actually asks the server when the group changed; see
  // refreshSyncCounts.
  refreshSyncCounts();

  // Any member may pass the code on — it is how the group grows, and the owner
  // has no way to hand it out privately anyway once someone has joined.
  const bool shareable = group.isShareable();
  m_shareBtn->setVisible(shareable);
  m_shareBtn->setToolTip(
      shareable ? QStringLiteral("Copy '%1's share code — anyone with it can "
                                 "join and sync this folder")
                      .arg(group.name)
                : QStringLiteral("Only a shared group has a code"));
  m_rotateCodeAction->setEnabled(shareable && isOwner);
  m_shareCodeLabel->setVisible(shareable);
  m_shareCodeLabel->setText(
      shareable ? QStringLiteral("<span style='color:#8a8d95;'>Code</span>&nbsp;&nbsp;%1")
                      .arg(group.shareCode.toHtmlEscaped())
                : QString{});
  m_shareCodeLabel->setToolTip(
      shareable ? QStringLiteral("Anyone who has this code can join the group.")
                : QString{});

  m_inviteRow->setVisible(isOwner && !group.isPersonal);

  refreshMembers();

  // Writing a note never needs a sync and never waits for one. On a file the
  // group has not been told about it is kept here and goes up behind the file,
  // so the field says that rather than refusing.
  const bool canWriteNotes = online && hasFile && activeGroupId() >= 0;
  const bool shared =
      canWriteNotes && knownRemoteFileId(activeGroupId(), m_selectedFilePath) >= 0;
  m_notesBlock->setVisible(canWriteNotes);
  m_noteEdit->setEnabled(canWriteNotes);
  m_addNoteBtn->setEnabled(canWriteNotes);
  if (shared) {
    m_noteEdit->setPlaceholderText(
        QStringLiteral("Add to the summary for '%1'…").arg(activeGroup().name));
  } else {
    m_noteEdit->setPlaceholderText(
        QStringLiteral("Add to the summary; it is shared once the file syncs…"));
  }

  refreshNotes();
}

void MainWindow::refreshGroupHeader() {
  // The detail pane is built before the toolbar, so both halves have to exist
  // before either is written to.
  if (!m_groupHeader || !m_groupLabel)
    return;

  const bool online = m_api && m_api->isAuthenticated();
  const QString folder = activeFolderPath();
  const ApiGroup group = activeGroup();

  // The toolbar and the detail pane name the same thing, so they are filled in
  // together and can never disagree.
  m_groupHeader->setToolTip(QString{});
  m_groupMeta->setToolTip(QString{});

  if (!online) {
    m_groupHeader->setText(QStringLiteral("—"));
    m_groupMeta->setText(
        QStringLiteral("Sign in to share a folder's PDFs with a group."));
    m_groupLabel->clear();
    return;
  }

  if (folder.isEmpty()) {
    m_groupHeader->setText(QStringLiteral("Nothing selected"));
    m_groupMeta->setText(
        QStringLiteral("A group is a directory. Select a folder or a file to "
                       "see its group."));
    m_groupLabel->clear();
    return;
  }

  if (!group.isValid()) {
    // The directory is watched but its group has not been created yet —
    // usually a scan still in flight, or a failed registration.
    m_groupHeader->setText(breakableText(groupNameForFolder(folder)));
    m_groupHeader->setToolTip(groupNameForFolder(folder));
    m_groupMeta->setText(
        QStringLiteral("Not shared yet — this directory's group is still being "
                       "set up."));
    m_groupMeta->setToolTip(folder);
    m_groupLabel->setText(QStringLiteral("Group being set up"));
    return;
  }

  m_groupHeader->setText(breakableText(group.name));
  m_groupHeader->setToolTip(group.name);
  m_groupMeta->setText(
      QStringLiteral("%1  ·  %2")
          .arg(group.isOwner() ? QStringLiteral("You created it")
                               : QStringLiteral("You're a member"),
               group.fileCount == 1
                   ? QStringLiteral("1 paper shared")
                   : QStringLiteral("%1 papers shared").arg(group.fileCount)));
  // Subdirectories are groups of their own, so say what this count covers.
  m_groupMeta->setToolTip(
      QStringLiteral("The PDFs directly in %1. Its subfolders are groups of "
                     "their own.")
          .arg(folder));
  m_groupLabel->setText(QStringLiteral("Group: %1").arg(group.name));
}

void MainWindow::refreshMembers() {
  if (!m_membersLayout)
    return;

  // Clear first, so a failed reload never leaves someone else's roster on
  // screen next to this group's name.
  while (QLayoutItem *item = m_membersLayout->takeAt(0)) {
    delete item->widget();
    delete item;
  }

  const ApiGroup group = activeGroup();
  if (!group.isValid() || !m_api->isAuthenticated()) {
    m_members.clear();
    m_membersTitle->setText(QStringLiteral("Members"));
    m_membersLayout->addStretch();
    return;
  }

  const int groupIdAtRequest = group.id;
  m_api->listMembers(groupIdAtRequest, [this, groupIdAtRequest](
                                           const QList<ApiMember> &members) {
    // The user may have selected a file in another folder meanwhile.
    if (groupIdAtRequest != activeGroupId())
      return;

    m_members = members;
    while (QLayoutItem *item = m_membersLayout->takeAt(0)) {
      delete item->widget();
      delete item;
    }

    const ApiGroup current = activeGroup();
    m_membersTitle->setText(
        QStringLiteral("Members  ·  %1").arg(m_members.size()));
    for (const ApiMember &member : m_members)
      m_membersLayout->addWidget(buildMemberRow(member, current));

    m_membersLayout->addStretch();
  });
}

QWidget *MainWindow::buildMemberRow(const ApiMember &member,
                                    const ApiGroup &group) {
  auto *row = new QWidget;
  row->setObjectName(QStringLiteral("memberRow"));
  auto *rl = new QHBoxLayout(row);
  rl->setContentsMargins(0, 3, 0, 3);
  rl->setSpacing(8);

  const QString name =
      member.displayName.isEmpty() ? member.email : member.displayName;
  auto *avatar = new QLabel(name.left(1).toUpper(), row);
  avatar->setObjectName(QStringLiteral("memberAvatar"));
  avatar->setFixedSize(24, 24);
  avatar->setAlignment(Qt::AlignCenter);
  avatar->setStyleSheet(QStringLiteral("background: %1;")
                            .arg(ReaderStyle::authorColor(member.userId).name()));
  rl->addWidget(avatar, 0, Qt::AlignTop);

  // Name over address, so a long address wraps instead of pushing the role off the pane.
  auto *who = new QVBoxLayout;
  who->setSpacing(0);
  auto *nameLabel = new QLabel(name, row);
  nameLabel->setObjectName(QStringLiteral("memberName"));
  auto *email = new QLabel(member.email, row);
  email->setObjectName(QStringLiteral("detailMeta"));
  email->setWordWrap(true);
  email->setTextInteractionFlags(Qt::TextSelectableByMouse);
  who->addWidget(nameLabel);
  if (member.email != name)
    who->addWidget(email);
  else
    email->hide();
  row->setToolTip(QStringLiteral("Joined %1")
                      .arg(member.joinedAt.toLocalTime().toString(
                          QStringLiteral("yyyy-MM-dd"))));
  rl->addLayout(who, 1);

  auto *role = new QLabel(member.isOwner() ? QStringLiteral("Owner")
                                           : QStringLiteral("Member"),
                          row);
  role->setStyleSheet(member.isOwner()
                          ? QStringLiteral("color: #9fb3ff; font-size: 8pt;")
                          : QStringLiteral("color: #6a6d75; font-size: 8pt;"));
  rl->addWidget(role, 0, Qt::AlignTop);

  // Only the owner removes people or hands the group on, and never to or from
  // themselves — the backend enforces both rules regardless.
  if (group.isOwner() && !member.isOwner() && !group.isPersonal) {
    auto *ownerBtn = new QPushButton(QStringLiteral("Make owner"), row);
    ownerBtn->setFlat(true);
    ownerBtn->setCursor(Qt::PointingHandCursor);
    ownerBtn->setToolTip(QStringLiteral("Hand this group to %1. You stay on "
                                        "as a member.")
                             .arg(member.displayName));
    ownerBtn->setStyleSheet(
        QStringLiteral("padding: 0 6px; font-size: 8pt; color: #8a8d95;"));
    rl->addWidget(ownerBtn);
    connect(ownerBtn, &QPushButton::clicked, this,
            [this, member]() { makeOwner(member); });
  }
  if (group.isOwner() && !member.isOwner()) {
    auto *removeBtn = new QPushButton(QStringLiteral("✕"), row);
    removeBtn->setFlat(true);
    removeBtn->setCursor(Qt::PointingHandCursor);
    removeBtn->setToolTip(
        QStringLiteral("Remove %1 from this group").arg(member.displayName));
    removeBtn->setStyleSheet(
        QStringLiteral("padding: 0 6px; font-size: 9pt; color: #8a8d95;"));
    rl->addWidget(removeBtn);
    connect(removeBtn, &QPushButton::clicked, this,
            [this, member]() { removeMember(member); });
  }

  return row;
}

void MainWindow::applyPanelVisibility(bool showFolderPanel,
                                      bool showRecentPanel) {
  constexpr int kFolderDefaultWidth = 220;
  constexpr int kRecentDefaultWidth = 300;

  const bool folderWasVisible = m_folderPanel->isVisible();
  const bool recentWasVisible = m_detailPane->isVisible();

  m_folderPanel->setVisible(showFolderPanel);
  m_detailPane->setVisible(showRecentPanel);
  for (auto [action, on] : {std::pair{m_sidebarAction, showFolderPanel},
                            std::pair{m_detailsAction, showRecentPanel}}) {
    const QSignalBlocker quiet(action);
    action->setChecked(on);
  }

  // While a panel stays shown across the change, its width is left alone —
  // that is the user's manual resize to keep. Only a panel that just came
  // back from being hidden snaps to its default; there is no "last width" to
  // remember for something that was not on screen to be dragged.
  QList<int> sizes = m_splitter->sizes();
  if (showFolderPanel && !folderWasVisible)
    sizes[0] = kFolderDefaultWidth;
  else if (!showFolderPanel)
    sizes[0] = 0;

  if (showRecentPanel && !recentWasVisible)
    sizes[2] = kRecentDefaultWidth;
  else if (!showRecentPanel)
    sizes[2] = 0;

  m_splitter->setSizes(sizes);
}

void MainWindow::applyDarkTheme(bool enabled) {
  // Placeholders come from the palette, not the style sheet, and the default is too dark here.
  QPalette palette = qApp->palette();
  palette.setColor(QPalette::PlaceholderText, enabled ? QColor(0x8a, 0x8d, 0x95)
                                                      : QApplication::style()->standardPalette().color(QPalette::PlaceholderText));
  qApp->setPalette(palette);
  if (!enabled) {
    qApp->setStyleSheet(QString{});
    return;
  }

  qApp->setStyleSheet(ReaderStyle::styleSheet() + QStringLiteral(R"(
        QWidget {
            background-color: #1e2024;
            color: #e0e3e8;
            font-family: "Segoe UI", "SF Pro Text", "Helvetica Neue", sans-serif;
            font-size: 9pt;
        }
        QMainWindow, QDialog { background-color: #1e2024; }
        QToolTip {
            background-color: #2a2d33;
            color: #e0e3e8;
            border: 1px solid #3a3d42;
            border-radius: 5px;
            padding: 4px 7px;
        }

        /* ── Toolbar ── */
        QToolBar {
            background: #27292e;
            border-bottom: 1px solid #30333a;
            spacing: 4px;
            padding: 3px 6px;
        }
        QToolBar QToolButton {
            background: transparent;
            border: none;
            border-radius: 4px;
            padding: 4px 10px;
            color: #b0b3b8;
        }
        QToolBar QToolButton:hover   { background: #30333a; color: #e0e3e8; }
        QWidget#toolbarSpacer { background: transparent; }
        QToolBar QToolButton:checked { background: #2b4060; color: #6ea8ff; }

        /* ── Search box ── */
        QLineEdit {
            background: #2d3035;
            border: 1px solid #3a3d42;
            border-radius: 6px;
            padding: 5px 10px;
            color: #e0e3e8;
            selection-background-color: #2b4060;
        }
        QLineEdit:focus { border-color: #4d8eff; }
        QTextEdit#summaryEdit {
            background: #2d3035;
            border: 1px solid #474b52;
            border-radius: 6px;
            padding: 4px 6px;
            color: #e0e3e8;
            selection-background-color: #2b4060;
        }
        QTextEdit#summaryEdit:focus { border-color: #4d8eff; }

        /* ── Scroll bars ── */
        QScrollBar:vertical {
            background: #1e2024; width: 8px; margin: 0;
        }
        QScrollBar::handle:vertical {
            background: #3a3d42; border-radius: 4px; min-height: 24px;
        }
        QScrollBar::handle:vertical:hover { background: #4a4d52; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }

        QScrollBar:horizontal {
            background: #1e2024; height: 8px; margin: 0;
        }
        QScrollBar::handle:horizontal {
            background: #3a3d42; border-radius: 4px; min-width: 24px;
        }
        QScrollBar::handle:horizontal:hover { background: #4a4d52; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }

        /* ── Menu bar ── */
        QMenuBar {
            background: #27292e;
            border-bottom: 1px solid #30333a;
        }
        QMenuBar::item { padding: 4px 10px; background: transparent; }
        QMenuBar::item:selected { background: #2b4060; border-radius: 4px; }

        QMenu {
            background: #27292e;
            border: 1px solid #3a3d42;
            border-radius: 6px;
            padding: 4px;
        }
        QMenu::item { padding: 6px 20px; border-radius: 4px; }
        QMenu::item:selected { background: #2b4060; }
        QMenu::separator { height: 1px; background: #3a3d42; margin: 3px 6px; }

        /* ── Table / list views ── */
        QTableView, QListView, QListWidget {
            background: #1e2024;
            alternate-background-color: #222428;
            border: none;
            outline: none;
        }
        QTableView::item:selected, QListView::item:selected,
        QListWidget::item:selected {
            background: #2b4060;
            color: #e0e3e8;
        }
        QHeaderView::section {
            background: #1e2024;
            color: #8a8d95;
            border: none;
            border-bottom: 1px solid #30333a;
            padding: 6px 10px;
            font-size: 8.5pt;
        }
        QHeaderView::section:hover { background: #2d3035; color: #e0e3e8; }

        /* ── Splitter ── */
        QSplitter::handle { background: #30333a; width: 1px; height: 1px; }
        QSplitter::handle:horizontal {
            width: 5px; background: #1e2024; border-left: 1px solid #30333a;
        }

        /* ── Dock ── */
        QDockWidget {
            titlebar-close-icon: none;
            titlebar-normal-icon: none;
            background: #1e2024;
        }
        QDockWidget::title {
            background: #27292e;
            padding: 6px 10px;
            border-bottom: 1px solid #30333a;
            font-weight: bold;
            font-size: 8pt;
            color: #8a8d95;
            text-transform: uppercase;
        }

        /* ── Status bar ── */
        QStatusBar {
            background: #27292e;
            border-top: 1px solid #30333a;
            color: #8a8d95;
            font-size: 8pt;
        }
        QStatusBar::item { border: none; }
        QStatusBar QLabel { background: transparent; padding: 0 6px; }

        /* ── Buttons ── */
        QPushButton {
            background: #2d3035;
            border: 1px solid #3a3d42;
            border-radius: 5px;
            padding: 5px 14px;
            color: #e0e3e8;
        }
        QPushButton:hover   { background: #30333a; border-color: #4a4d52; }
        QPushButton:pressed { background: #2b4060; border-color: #4d8eff; }
        QPushButton:disabled, QToolButton:disabled {
            background: #222428; border-color: #2a2d32; color: #5f626a;
        }
        QLineEdit:disabled, QTextEdit:disabled {
            background: #222428; border-color: #2a2d32; color: #5f626a;
        }
        QPushButton#primaryButton {
            background: #4d8eff; border-color: #4d8eff; color: #ffffff; font-weight: 600;
        }
        QPushButton#primaryButton:hover { background: #6a9fff; border-color: #6a9fff; }
        QPushButton#primaryButton:pressed { background: #3f78db; }
        QPushButton#linkButton, QPushButton#accountButton {
            background: transparent; border: none; padding: 0 4px; color: #6ea8ff;
        }
        QPushButton#linkButton:hover, QPushButton#accountButton:hover { color: #9cc4ff; }
        QPushButton#accountButton { font-size: 8pt; color: #a4a7ae; }
        QLabel#groupStatus { color: #8a8d95; font-size: 8pt; padding: 0 8px; }
        QPushButton#dangerButton {
            background: #4a1a1a; border-color: #8b2020; color: #ff6b6b;
        }
        QPushButton#dangerButton:hover { background: #5a2020; border-color: #b02020; }
        QPushButton#iconButton {
            background: transparent; border: none;
            font-size: 14pt; color: #7a7d85;
        }
        QPushButton#iconButton:hover { color: #4d8eff; }

        /* ── Section labels ── */
        QLabel#sectionLabel {
            color: #8a8d95;
            font-size: 8pt;
            font-weight: bold;
            letter-spacing: 1px;
        }
        QWidget#sectionHeader { background: #1e2024; }

        /* ── Library sidebar ── */
        QPushButton#libraryRow {
            background: transparent; border: none; border-radius: 5px;
            min-height: 28px; padding: 0;
        }
        QPushButton#libraryRow:hover { background: #27292e; }
        QPushButton#libraryRow:checked { background: #2b4060; }
        QPushButton#libraryRow QLabel { background: transparent; }
        QLabel#libraryCount { color: #8a8d95; font-size: 8pt; }
        QPushButton#tagRow {
            background: transparent; border: none; border-radius: 5px;
            padding: 4px 8px; text-align: left; color: #c8cbd0;
        }
        QPushButton#tagRow:hover { background: #27292e; }
        QPushButton#tagRow:checked { background: #2b4060; color: #e0e3e8; }
        QWidget#tagList { background: #1e2024; }
        QToolButton#sidebarAdd, QToolButton#detailMore {
            background: transparent; border: none; border-radius: 4px; padding: 4px;
        }
        QToolButton#sidebarAdd:hover, QToolButton#detailMore:hover { background: #30333a; }
        QToolButton#sidebarAdd::menu-indicator, QToolButton#detailMore::menu-indicator { image: none; }
        QTreeView#folderTree { background: #1e2024; border: none; outline: none; }
        QTreeView#folderTree::item { padding: 4px 2px; border-radius: 4px; }
        QTreeView#folderTree::item:hover { background: #27292e; }
        QTreeView#folderTree::item:selected { background: #2b4060; color: #e0e3e8; }

        /* ── Search ── */
        QLineEdit#librarySearch { padding: 5px 8px; border-radius: 7px; }

        /* ── Empty library ── */
        QWidget#libraryEmpty { background: #1e2024; }
        QLabel#emptyTitle { font-size: 14pt; font-weight: 600; color: #e0e3e8; }
        QLabel#emptyText { color: #a4a7ae; font-size: 9.5pt; }

        /* ── Detail pane ── */
        QScrollArea#detailScroll, QWidget#detailPane { background: #1e2024; }
        QLabel#detailHint { color: #8a8d95; }
        QLabel#detailTitle { font-size: 11pt; font-weight: 600; color: #e0e3e8; }
        QLabel#detailMeta { color: #8a8d95; font-size: 8.5pt; }
        QLabel#groupName { font-weight: 600; color: #e0e3e8; }
        QFrame#detailRule { background: #2b2e33; border: none; }
        QToolButton#detailSectionHeader {
            background: transparent; border: none; text-align: left;
            padding: 10px 0; color: #c8cbd0; font-weight: 600; font-size: 9pt;
        }
        QToolButton#detailSectionHeader:hover { color: #e0e3e8; }
        QLabel#detailSectionCount { color: #8a8d95; font-size: 8pt; padding-right: 4px; }
        QPushButton#detailSectionAction {
            background: transparent; border: none; border-radius: 5px;
            padding: 3px 8px; color: #8ab4ff; font-size: 8.5pt;
        }
        QPushButton#detailSectionAction:hover { background: #27292e; color: #a9c7ff; }
        QLabel#detailSubhead { color: #8a8d95; font-size: 8pt; font-weight: 600; }
        QLabel#memberAvatar { color: #1e2024; border-radius: 12px; font-size: 8pt; font-weight: 700; }
        QLabel#memberName { color: #e0e3e8; }
        QLabel#shareCode {
            font-family: "JetBrains Mono", "Cascadia Mono", "Menlo", monospace;
            font-size: 9pt; color: #c8cbd0;
        }
        QFrame#detailCard {
            background: #25272c; border: 1px solid #30333a; border-radius: 8px;
        }
        QFrame#detailCard QLabel { background: transparent; }
        QLabel#cardTitle { font-size: 10pt; font-weight: 600; }
        QLabel#cardText { color: #a4a7ae; }

        /* ── Input / combo ── */
        QComboBox {
            background: #2d3035;
            border: 1px solid #3a3d42;
            border-radius: 5px;
            padding: 4px 8px;
            color: #e0e3e8;
        }
        QComboBox::drop-down { border: none; width: 18px; }
        QComboBox QAbstractItemView {
            background: #27292e;
            border: 1px solid #3a3d42;
            selection-background-color: #2b4060;
        }

        /* ── Group boxes ── */
        QGroupBox {
            border: 1px solid #3a3d42;
            border-radius: 6px;
            margin-top: 12px;
            padding: 12px 8px 8px 8px;
            color: #8a8d95;
            font-size: 8pt;
            font-weight: bold;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 12px;
            padding: 0 4px;
        }

        /* ── Settings ── */
        QTabWidget#settingsPages::pane { border: none; border-top: 1px solid #30333a; padding-top: 8px; }
        QTabWidget#settingsPages QTabBar::tab {
            background: transparent;
            color: #8a8d95;
            padding: 6px 14px;
            border: none;
            border-bottom: 2px solid transparent;
        }
        QTabWidget#settingsPages QTabBar::tab:selected { color: #e0e3e8; border-bottom-color: #4d8eff; }
        QTabWidget#settingsPages QTabBar::tab:hover { color: #e0e3e8; }
        QTreeWidget#shortcutTree {
            background: #1b1d21;
            border: 1px solid #30333a;
            border-radius: 6px;
            outline: none;
        }
        QTreeWidget#shortcutTree::item { padding: 3px 2px; }
        QTreeWidget#shortcutTree::item:selected { background: #2b4060; color: #e0e3e8; }
        QLabel#settingsNote { color: #d0a24c; font-size: 8pt; }

        /* ── Checkbox ── */
        QCheckBox { color: #e0e3e8; spacing: 6px; }
        QCheckBox::indicator {
            width: 16px; height: 16px;
            border: 1px solid #3a3d42;
            border-radius: 3px;
            background: #2d3035;
        }
        QCheckBox::indicator:checked {
            background: #4d8eff;
            border-color: #4d8eff;
        }

        /* ── Dialog button box ── */
        QDialogButtonBox QPushButton {
            min-width: 80px;
        }

        /* ── Scan label ── */
        QLabel#scanLabel { color: #3a8a3a; font-size: 8pt; }

        /* ── Background activity ── */
        QLabel#activityLabel { color: #9fb3ff; font-size: 8pt; }

        /* ── "You are out of sync" banner ── */
        QPushButton#syncBanner {
            background: #2b4060;
            border: 1px solid #4d8eff;
            border-radius: 9px;
            padding: 1px 10px;
            color: #9fb3ff;
            font-size: 8pt;
        }
        QPushButton#syncBanner:hover { background: #35507a; color: #cfe0ff; }
        QPushButton#syncBanner:disabled {
            background: #24262b;
            border-color: #3a3d42;
            color: #6a6d75;
        }

        /* ── Files moving in the background ── */
        QLabel#transferLabel { color: #4d8eff; font-size: 8pt; }
        QProgressBar#transferBar {
            background: #2d3035;
            border: 1px solid #3a3d42;
            border-radius: 6px;
        }
        QProgressBar#transferBar::chunk {
            background: #4d8eff;
            border-radius: 5px;
        }
        QPushButton#transferStop {
            padding: 0 8px;
            font-size: 8pt;
            color: #c0392b;
        }
        QPushButton#transferStop:hover { color: #e8503a; }
        QPushButton#transferStop:disabled { color: #6a6d75; }
    )"));
}

// ─────────────────────────────────────────────────────────────────────────────
//  Layout persistence
// ─────────────────────────────────────────────────────────────────────────────

void MainWindow::restoreLayout() {
  QSettings qs;
  restoreGeometry(qs.value(QStringLiteral("geometry")).toByteArray());
  restoreState(qs.value(QStringLiteral("windowState")).toByteArray());

  // Dark mode default ON
  const bool dark = m_db->getSetting(QStringLiteral("darkMode"), true).toBool();
  applyDarkTheme(dark);

  applyPanelVisibility(
      m_db->getSetting(QStringLiteral("showFolderPanel"), true).toBool(),
      m_db->getSetting(QStringLiteral("showRecentPanel"), true).toBool());

  // Default view
  const QString view =
      m_db->getSetting(QStringLiteral("defaultView"), QStringLiteral("list"))
          .toString();
  if (view == QLatin1String("grid"))
    switchToGridView();
  else
    switchToListView();
}

void MainWindow::saveLayout() {
  QSettings qs;
  qs.setValue(QStringLiteral("geometry"), saveGeometry());
  qs.setValue(QStringLiteral("windowState"), saveState());
}

void MainWindow::closeEvent(QCloseEvent *event) {
  saveLayout();
  event->accept();
}

QString MainWindow::dataDir() const {
  const QString appData =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  const QString dataDirPath = appData + QStringLiteral("/data");
  QDir().mkpath(dataDirPath);
  return dataDirPath;
}

QString MainWindow::dbPath() const {
  return dataDir() + QStringLiteral("/pdforganizer.db");
}
