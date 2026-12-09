#include "settingsdialog.h"
#include "views/readerstyle.h"
#include "database/databasemanager.h"
#include <QVBoxLayout>
#include <QFormLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QLabel>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>

#include "api/aiclient.h"
#include "utils/shortcuts.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QSettings>

SettingsDialog::SettingsDialog(DatabaseManager* db, QWidget* parent)
    : QDialog(parent), m_db(db)
{
    setWindowTitle(QStringLiteral("Settings"));
    setMinimumWidth(520);
    buildUi();
    loadSettings();
}

void SettingsDialog::buildUi()
{
    auto* outer = new QVBoxLayout(this);
    m_pages = new QTabWidget(this);
    m_pages->setObjectName(QStringLiteral("settingsPages"));
    outer->addWidget(m_pages);
    auto* general = new QWidget(m_pages);
    auto* root = new QVBoxLayout(general);

    // ── Appearance ────────────────────────────────────────────────────────────
    auto* appearGrp = new QGroupBox(QStringLiteral("Appearance"), this);
    auto* form      = new QFormLayout(appearGrp);

    m_darkModeCheck = new QCheckBox(QStringLiteral("Dark mode"), this);
    form->addRow(m_darkModeCheck);

    m_defaultViewCbo = new QComboBox(this);
    m_defaultViewCbo->addItem(QStringLiteral("List View"),  QStringLiteral("list"));
    m_defaultViewCbo->addItem(QStringLiteral("Grid View"),  QStringLiteral("grid"));
    form->addRow(QStringLiteral("Default view:"), m_defaultViewCbo);

    m_showFolderPanelCheck =
        new QCheckBox(QStringLiteral("Show folder panel"), this);
    form->addRow(m_showFolderPanelCheck);

    m_showRecentPanelCheck =
        new QCheckBox(QStringLiteral("Show details panel"), this);
    form->addRow(m_showRecentPanelCheck);

    root->addWidget(appearGrp);

    // ── Account ───────────────────────────────────────────────────────────────
    auto* accountGrp  = new QGroupBox(QStringLiteral("Account"), this);
    auto* accountForm = new QFormLayout(accountGrp);

    m_serverEdit = new QLineEdit(this);
    m_serverEdit->setPlaceholderText(QStringLiteral("https://coolwebsite.com"));
    accountForm->addRow(QStringLiteral("Server:"), m_serverEdit);

    m_accountLabel = new QLabel(this);
    m_accountLabel->setWordWrap(true);
    accountForm->addRow(QStringLiteral("Signed in as:"), m_accountLabel);

    m_staySignedInCheck =
        new QCheckBox(QStringLiteral("Stay signed in on this computer"), this);
    accountForm->addRow(m_staySignedInCheck);

    auto* note = new QLabel(
        QStringLiteral("Changing the server signs you out. Groups, tags and "
                       "notes live on the server, not on this machine."), this);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color: #8a8d95; font-size: 8pt;"));
    accountForm->addRow(note);

    root->addWidget(accountGrp);
    root->addStretch();
    m_pages->addTab(general, QStringLiteral("General"));
    m_pages->addTab(buildShortcutsPage(), QStringLiteral("Shortcuts"));
    m_pages->addTab(buildAiPage(), QStringLiteral("AI"));

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(buttons);
}

QWidget* SettingsDialog::buildAiPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    auto* intro = new QLabel(QStringLiteral(
        "Ask AI, Explain and the notes it writes use Gemini at gemini.google.com, in a hidden browser on "
        "this computer. There is no API key, and nothing goes through the PDF Organizer server."), page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* account = new QHBoxLayout;
    m_aiStatus = new QLabel(page);
    m_aiStatus->setWordWrap(true);
    m_aiSignIn = new QPushButton(page);
    account->addWidget(m_aiStatus, 1);
    account->addWidget(m_aiSignIn, 0, Qt::AlignTop);
    layout->addLayout(account);

    m_aiForm = new QFormLayout;
    m_aiBrowser = new QComboBox(page);
    m_aiBrowser->addItem(QStringLiteral("Chromium, Chrome or Edge"), int(AiClient::Browser::Chromium));
    m_aiBrowser->addItem(QStringLiteral("Camoufox, downloaded once, harder for bot checks to spot"),
                         int(AiClient::Browser::Camoufox));
    m_aiForm->addRow(QStringLiteral("Browser:"), m_aiBrowser);
    m_aiChromePath = new QLineEdit(page);
    m_aiForm->addRow(QStringLiteral("Browser path:"), m_aiChromePath);
    m_aiShowBrowser = new QCheckBox(QStringLiteral("Show the browser while Gemini answers"), page);
    m_aiForm->addRow(QString(), m_aiShowBrowser);
    layout->addLayout(m_aiForm);

    m_aiNote = new QLabel(page);
    m_aiNote->setWordWrap(true);
    m_aiNote->setStyleSheet(QStringLiteral("color: #8a8d95; font-size: 8pt;"));
    layout->addWidget(m_aiNote);
    layout->addStretch();

    const AiClient::Settings current = AiClient::settings();
    m_aiBrowser->setCurrentIndex(m_aiBrowser->findData(int(current.browser)));
    m_aiChromePath->setText(current.chromePath);
    const QString found = current.chromePath.isEmpty() ? AiClient::chromium() : QString();
    m_aiChromePath->setPlaceholderText(!current.chromePath.isEmpty() ? QStringLiteral("Found by itself when empty")
                                       : found.isEmpty() ? QStringLiteral("None found: give the path to Chrome or Chromium")
                                                         : found);
    m_aiShowBrowser->setChecked(current.showBrowser);

    const QString runtime = AiClient::runtime();
    const QString helper = runtime.isEmpty()
        ? QStringLiteral("Install uv from astral.sh/uv first: a Python helper drives the browser with Playwright.")
        : QFileInfo(runtime).baseName() == QLatin1String("uv")
              ? QStringLiteral("A Python helper drives the browser with Playwright, run by uv, which fetches what "
                               "it needs the first time.")
              : QStringLiteral("A Python helper drives the browser with Playwright, run by %1, which needs the "
                               "packages playwright and camoufox installed.").arg(QDir::toNativeSeparators(runtime));
    m_aiNote->setText(helper + QStringLiteral(
        " Gemini sees your questions and the parts of the paper they need, under your Google account and "
        "Google's terms. If Google asks the browser to prove it is human, turn on Show the browser and pass "
        "the check in its window."));

    connect(m_aiBrowser, &QComboBox::currentIndexChanged, this, &SettingsDialog::showAiBrowser);
    connect(m_aiSignIn, &QPushButton::clicked, this, &SettingsDialog::signInToAi);
    connect(AiClient::instance(), &AiClient::signedInChanged, this, &SettingsDialog::refreshAiStatus);
    showAiBrowser();
    refreshAiStatus();
    return page;
}

void SettingsDialog::showAiBrowser()
{
    m_aiForm->setRowVisible(m_aiChromePath,
                            AiClient::Browser(m_aiBrowser->currentData().toInt()) == AiClient::Browser::Chromium);
}

void SettingsDialog::refreshAiStatus()
{
    const bool signedIn = AiClient::signedIn();
    m_aiStatus->setText(signedIn ? QStringLiteral("Signed in to Google in this browser, so Gemini answers with "
                                                  "your account's limits.")
                                 : QStringLiteral("Not signed in. Gemini also answers signed out, with tighter "
                                                  "limits; sign in to use your own account."));
    m_aiSignIn->setText(signedIn ? QStringLiteral("Sign in again…") : QStringLiteral("Sign in to Gemini…"));
}

void SettingsDialog::saveAiSettings()
{
    AiClient::Settings ai;
    ai.browser = AiClient::Browser(m_aiBrowser->currentData().toInt());
    ai.chromePath = m_aiChromePath->text();
    ai.showBrowser = m_aiShowBrowser->isChecked();
    AiClient::saveSettings(ai);
}

void SettingsDialog::signInToAi()
{
    saveAiSettings();
    m_aiSignIn->setEnabled(false);
    m_aiStatus->setText(QStringLiteral("A browser window opened. Sign in to Google there; it closes by itself "
                                       "once Gemini is ready. The first time can take a few minutes."));
    QPointer<SettingsDialog> self(this);
    AiClient::instance()->signIn(
        [self](const QString&) {
            if (!self)
                return;
            self->m_aiSignIn->setEnabled(true);
            self->refreshAiStatus();
        },
        [self](const QString& message) {
            if (!self)
                return;
            self->m_aiSignIn->setEnabled(true);
            self->m_aiStatus->setText(message);
        });
}

void SettingsDialog::showPage(Page page)
{
    m_pages->setCurrentIndex(int(page));
}

QWidget* SettingsDialog::buildShortcutsPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(8);

    auto* filter = new QLineEdit(page);
    filter->setPlaceholderText(QStringLiteral("Filter by action or key"));
    ReaderStyle::clearButton(filter);
    layout->addWidget(filter);

    m_shortcutTree = new QTreeWidget(page);
    m_shortcutTree->setObjectName(QStringLiteral("shortcutTree"));
    m_shortcutTree->setColumnCount(2);
    m_shortcutTree->setHeaderLabels({QStringLiteral("Action"), QStringLiteral("Shortcut")});
    m_shortcutTree->setRootIsDecorated(false);
    m_shortcutTree->setUniformRowHeights(true);
    m_shortcutTree->setMinimumHeight(320);
    m_shortcutTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_shortcutTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_shortcutTree->header()->setStretchLastSection(false);
    QTreeWidgetItem* section = nullptr;
    for (const Shortcuts::Entry& entry : Shortcuts::entries()) {
        m_keys.insert(entry.id, Shortcuts::key(entry.id));
        if (!section || section->text(0) != entry.section) {
            section = new QTreeWidgetItem(m_shortcutTree, {entry.section});
            section->setFlags(Qt::ItemIsEnabled);
            QFont bold = section->font(0);
            bold.setBold(true);
            section->setFont(0, bold);
            section->setFirstColumnSpanned(true);
        }
        auto* item = new QTreeWidgetItem(section, {entry.label});
        item->setData(0, Qt::UserRole, entry.id);
    }
    m_shortcutTree->expandAll();
    layout->addWidget(m_shortcutTree, 1);

    auto* editRow = new QHBoxLayout;
    m_shortcutLabel = new QLabel(QStringLiteral("Select an action to change its key."), page);
    m_shortcutEdit = new QKeySequenceEdit(page);
    m_shortcutEdit->setMaximumSequenceLength(1);
    m_shortcutEdit->setEnabled(false);
    m_shortcutEdit->setMinimumWidth(150);
    auto* clear = new QPushButton(QStringLiteral("None"), page);
    clear->setToolTip(QStringLiteral("Leave this action without a key"));
    auto* reset = new QPushButton(QStringLiteral("Default"), page);
    reset->setToolTip(QStringLiteral("Put back the key it came with"));
    editRow->addWidget(m_shortcutLabel, 1);
    editRow->addWidget(m_shortcutEdit);
    editRow->addWidget(clear);
    editRow->addWidget(reset);
    layout->addLayout(editRow);

    m_shortcutNotice = new QLabel(page);
    m_shortcutNotice->setObjectName(QStringLiteral("settingsNote"));
    m_shortcutNotice->setWordWrap(true);
    m_shortcutNotice->hide();
    layout->addWidget(m_shortcutNotice);

    auto* resetAll = new QPushButton(QStringLiteral("Restore All Defaults"), page);
    layout->addWidget(resetAll, 0, Qt::AlignLeft);

    const auto selectedId = [this] {
        QTreeWidgetItem* item = m_shortcutTree->currentItem();
        return item ? item->data(0, Qt::UserRole).toString() : QString();
    };
    connect(m_shortcutTree, &QTreeWidget::currentItemChanged, this, [this, selectedId, clear, reset] {
        const QString id = selectedId();
        m_shortcutEdit->setEnabled(!id.isEmpty());
        clear->setEnabled(!id.isEmpty());
        reset->setEnabled(!id.isEmpty());
        const QSignalBlocker block(m_shortcutEdit);
        m_shortcutEdit->setKeySequence(id.isEmpty() ? QKeySequence() : m_keys.value(id));
        m_shortcutLabel->setText(id.isEmpty() ? QStringLiteral("Select an action to change its key.")
                                              : QStringLiteral("Key for “%1”").arg(Shortcuts::label(id)));
    });
    connect(m_shortcutTree, &QTreeWidget::itemActivated, this, [this] { m_shortcutEdit->setFocus(); });
    connect(m_shortcutEdit, &QKeySequenceEdit::editingFinished, this,
            [this, selectedId] { setShortcut(selectedId(), m_shortcutEdit->keySequence()); });
    connect(clear, &QPushButton::clicked, this, [this, selectedId] { setShortcut(selectedId(), {}); });
    connect(reset, &QPushButton::clicked, this,
            [this, selectedId] { setShortcut(selectedId(), Shortcuts::defaultKey(selectedId())); });
    connect(resetAll, &QPushButton::clicked, this, [this] {
        for (const Shortcuts::Entry& entry : Shortcuts::entries())
            m_keys.insert(entry.id, entry.fallback);
        m_shortcutNotice->hide();
        refreshShortcutTree();
    });
    connect(filter, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < m_shortcutTree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* group = m_shortcutTree->topLevelItem(i);
            int shown = 0;
            for (int j = 0; j < group->childCount(); ++j) {
                QTreeWidgetItem* item = group->child(j);
                const bool match = text.isEmpty() || item->text(0).contains(text, Qt::CaseInsensitive)
                                   || item->text(1).contains(text, Qt::CaseInsensitive);
                item->setHidden(!match);
                shown += match ? 1 : 0;
            }
            group->setHidden(shown == 0);
        }
    });
    refreshShortcutTree();
    clear->setEnabled(false);
    reset->setEnabled(false);
    return page;
}

void SettingsDialog::setShortcut(const QString& id, const QKeySequence& key)
{
    if (id.isEmpty())
        return;
    m_keys.insert(id, key);
    QStringList moved;
    for (const QString& other : Shortcuts::conflicts(m_keys)) {
        if (other != id && m_keys.value(other) == key) {
            m_keys.insert(other, QKeySequence());
            moved << QStringLiteral("“%1”").arg(Shortcuts::label(other));
        }
    }
    m_shortcutNotice->setText(QStringLiteral("%1 was on %2, which now has no key.")
                                  .arg(key.toString(QKeySequence::NativeText), moved.join(QStringLiteral(", "))));
    m_shortcutNotice->setVisible(!moved.isEmpty());
    const QSignalBlocker block(m_shortcutEdit);
    m_shortcutEdit->setKeySequence(key);
    refreshShortcutTree();
}

void SettingsDialog::refreshShortcutTree()
{
    for (int i = 0; i < m_shortcutTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* group = m_shortcutTree->topLevelItem(i);
        for (int j = 0; j < group->childCount(); ++j) {
            QTreeWidgetItem* item = group->child(j);
            const QString id = item->data(0, Qt::UserRole).toString();
            const QKeySequence key = m_keys.value(id);
            item->setText(1, key.isEmpty() ? QStringLiteral("—") : key.toString(QKeySequence::NativeText));
            QFont font = item->font(1);
            font.setItalic(key != Shortcuts::defaultKey(id));
            item->setFont(1, font);
            item->setToolTip(1, key == Shortcuts::defaultKey(id)
                                    ? QString()
                                    : QStringLiteral("Changed from %1")
                                          .arg(Shortcuts::defaultKey(id).toString(QKeySequence::NativeText)));
        }
    }
}

void SettingsDialog::loadSettings()
{
    m_darkModeCheck->setChecked(
        m_db->getSetting(QStringLiteral("darkMode"), true).toBool());

    const QString view = m_db->getSetting(
        QStringLiteral("defaultView"), QStringLiteral("list")).toString();
    const int idx = m_defaultViewCbo->findData(view);
    m_defaultViewCbo->setCurrentIndex(idx >= 0 ? idx : 0);

    m_showFolderPanelCheck->setChecked(
        m_db->getSetting(QStringLiteral("showFolderPanel"), true).toBool());
    m_showRecentPanelCheck->setChecked(
        m_db->getSetting(QStringLiteral("showRecentPanel"), true).toBool());

    m_originalServer = m_db->getSetting(QStringLiteral("serverUrl")).toString();
    m_serverEdit->setText(m_originalServer);

    const QString email = m_db->getSetting(QStringLiteral("userEmail")).toString();
    const QString name  =
        m_db->getSetting(QStringLiteral("userDisplayName")).toString();
    m_accountLabel->setText(email.isEmpty()
                                ? QStringLiteral("Not signed in")
                                : QStringLiteral("%1 <%2>").arg(name, email));

    m_staySignedInCheck->setChecked(
        m_db->getSetting(QStringLiteral("staySignedIn"), true).toBool());
}

void SettingsDialog::accept()
{
    const bool dark = m_darkModeCheck->isChecked();
    m_db->setSetting(QStringLiteral("darkMode"), dark);
    m_db->setSetting(QStringLiteral("defaultView"),
                     m_defaultViewCbo->currentData().toString());

    const bool showFolderPanel = m_showFolderPanelCheck->isChecked();
    const bool showRecentPanel = m_showRecentPanelCheck->isChecked();
    m_db->setSetting(QStringLiteral("showFolderPanel"), showFolderPanel);
    m_db->setSetting(QStringLiteral("showRecentPanel"), showRecentPanel);
    emit panelsChanged(showFolderPanel, showRecentPanel);

    const bool stay = m_staySignedInCheck->isChecked();
    m_db->setSetting(QStringLiteral("staySignedIn"), stay);
    if (!stay)
        m_db->setSetting(QStringLiteral("refreshToken"), QString{});

    const QString server = m_serverEdit->text().trimmed();
    m_db->setSetting(QStringLiteral("serverUrl"), server);

    emit darkModeChanged(dark);
    Shortcuts::apply(m_keys);
    saveAiSettings();

    // A different server means different accounts, groups and file ids, so the
    // cached remote ids and the saved session must not carry over.
    if (server != m_originalServer) {
        m_db->setSetting(QStringLiteral("refreshToken"), QString{});
        m_db->clearRemoteCache();
        emit serverChanged(server);
    }

    QDialog::accept();
}
