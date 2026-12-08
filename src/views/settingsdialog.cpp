#include "settingsdialog.h"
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
        "Ask AI, Explain and the notes it writes run from this computer. Choose what "
        "answers: Gemini with your own API key, or a model on this machine through Ollama."), page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_aiForm = new QFormLayout;
    m_aiProvider = new QComboBox(page);
    m_aiProvider->addItem(QStringLiteral("Gemini, with your API key"), int(AiClient::Provider::Gemini));
    m_aiProvider->addItem(QStringLiteral("Ollama, on this computer"), int(AiClient::Provider::Ollama));
    m_aiForm->addRow(QStringLiteral("Answer with:"), m_aiProvider);

    m_aiKey = new QLineEdit(page);
    m_aiKey->setEchoMode(QLineEdit::Password);
    QAction* reveal = m_aiKey->addAction(QIcon(), QLineEdit::TrailingPosition);
    reveal->setText(QStringLiteral("Show"));
    reveal->setToolTip(QStringLiteral("Show or hide the key"));
    reveal->setCheckable(true);
    connect(reveal, &QAction::toggled, m_aiKey, [this](bool shown) {
        m_aiKey->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
    });
    m_aiForm->addRow(QStringLiteral("API key:"), m_aiKey);
    m_aiKeyLink = new QLabel(QStringLiteral(
        "<a href=\"https://aistudio.google.com/apikey\" style=\"color:#8ab4ff;\">Get a key from Google AI Studio</a>"), page);
    m_aiKeyLink->setOpenExternalLinks(true);
    m_aiForm->addRow(QString(), m_aiKeyLink);

    m_ollamaUrl = new QLineEdit(page);
    m_ollamaUrl->setPlaceholderText(QStringLiteral("http://localhost:11434"));
    m_aiForm->addRow(QStringLiteral("Ollama address:"), m_ollamaUrl);

    m_aiModel = new QLineEdit(page);
    m_aiForm->addRow(QStringLiteral("Model:"), m_aiModel);
    layout->addLayout(m_aiForm);

    m_aiNote = new QLabel(page);
    m_aiNote->setWordWrap(true);
    m_aiNote->setStyleSheet(QStringLiteral("color: #8a8d95; font-size: 8pt;"));
    layout->addWidget(m_aiNote);
    layout->addStretch();

    const QSettings stored;
    const AiClient::Settings current = AiClient::settings();
    m_aiProvider->setCurrentIndex(m_aiProvider->findData(int(current.provider)));
    m_aiKey->setText(stored.value(QStringLiteral("ai/apiKey")).toString());
    if (!qEnvironmentVariableIsEmpty("PDFORG_GEMINI_API_KEY"))
        m_aiKey->setPlaceholderText(QStringLiteral("Using PDFORG_GEMINI_API_KEY"));
    m_aiModel->setText(current.model);
    m_ollamaUrl->setText(stored.value(QStringLiteral("ai/ollamaUrl")).toString());
    connect(m_aiProvider, &QComboBox::currentIndexChanged, this, &SettingsDialog::showAiProvider);
    showAiProvider();
    return page;
}

void SettingsDialog::showAiProvider()
{
    const auto provider = AiClient::Provider(m_aiProvider->currentData().toInt());
    const bool gemini = provider == AiClient::Provider::Gemini;
    m_aiForm->setRowVisible(m_aiKey, gemini);
    m_aiForm->setRowVisible(m_aiKeyLink, gemini);
    m_aiForm->setRowVisible(m_ollamaUrl, !gemini);
    m_aiModel->setPlaceholderText(AiClient::defaultModel(provider));
    m_aiNote->setText(gemini
        ? QStringLiteral("Your questions and the paper's text go from this computer straight to Google, "
                         "under your key and Google's terms. The key is kept unencrypted in this computer's "
                         "settings. The PDF Organizer server sees neither.")
        : QStringLiteral("Nothing leaves this computer. Install Ollama and pull a model first, for example "
                         "\u201collama pull %1\u201d. Long papers need a model with a large context window.")
              .arg(AiClient::defaultModel(provider)));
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
    filter->setClearButtonEnabled(true);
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
    AiClient::Settings ai;
    ai.provider = AiClient::Provider(m_aiProvider->currentData().toInt());
    ai.apiKey = m_aiKey->text();
    ai.model = m_aiModel->text();
    ai.ollamaUrl = QUrl(m_ollamaUrl->text().trimmed().isEmpty() ? m_ollamaUrl->placeholderText()
                                                                : m_ollamaUrl->text().trimmed());
    AiClient::saveSettings(ai);

    // A different server means different accounts, groups and file ids, so the
    // cached remote ids and the saved session must not carry over.
    if (server != m_originalServer) {
        m_db->setSetting(QStringLiteral("refreshToken"), QString{});
        m_db->clearRemoteCache();
        emit serverChanged(server);
    }

    QDialog::accept();
}
