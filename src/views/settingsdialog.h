#pragma once
#include <QDialog>
#include <QHash>
#include <QKeySequence>
#include <QString>

class DatabaseManager;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;

/**
 * @brief Settings dialog for user preferences (view mode, theme, account).
 *
 * All settings are persisted via DatabaseManager::setSetting. The account
 * section only stores *where* the backend is and whether to keep the session —
 * no service credentials are held on this machine.
 */
class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Page { General, Shortcuts, Ai };

    explicit SettingsDialog(DatabaseManager* db, QWidget* parent = nullptr);
    void showPage(Page page);

signals:
    void darkModeChanged(bool enabled);
    /// The backend address changed, so the caller must sign in again.
    void serverChanged(const QString& serverUrl);
    /// Either panel's visibility changed. A panel switched from hidden back to
    /// shown should return to its default width rather than whatever size a
    /// drag left it at before it was hidden.
    void panelsChanged(bool showFolderPanel, bool showRecentPanel);

private slots:
    void accept() override;

private:
    void buildUi();
    void loadSettings();
    QWidget* buildShortcutsPage();
    QWidget* buildAiPage();
    void showAiBrowser();
    void refreshAiStatus();
    void saveAiSettings();
    void showAiProvider();
    void signInToAi();
    void setShortcut(const QString& id, const QKeySequence& key);
    void refreshShortcutTree();

    DatabaseManager* m_db;
    QCheckBox*  m_darkModeCheck     = nullptr;
    QComboBox*  m_defaultViewCbo    = nullptr;
    QCheckBox*  m_showFolderPanelCheck = nullptr;
    QCheckBox*  m_showRecentPanelCheck = nullptr;
    QLineEdit*  m_serverEdit        = nullptr;
    QLabel*     m_accountLabel      = nullptr;
    QCheckBox*  m_staySignedInCheck = nullptr;
    QString     m_originalServer;
    QTabWidget* m_pages = nullptr;
    QTreeWidget* m_shortcutTree = nullptr;
    QKeySequenceEdit* m_shortcutEdit = nullptr;
    QLabel*     m_shortcutLabel = nullptr;
    QLabel*     m_shortcutNotice = nullptr;
    QHash<QString, QKeySequence> m_keys;
    QFormLayout* m_aiForm = nullptr;
    QComboBox*  m_aiProvider = nullptr;
    QFormLayout* m_aiApiForm = nullptr;
    QLineEdit*  m_aiKey = nullptr;
    QLineEdit*  m_aiModel = nullptr;
    QWidget*    m_aiWebPart = nullptr;
    QLabel*     m_aiIntro = nullptr;
    QComboBox*  m_aiBrowser = nullptr;
    QLineEdit*  m_aiChromePath = nullptr;
    QCheckBox*  m_aiShowBrowser = nullptr;
    QLabel*     m_aiStatus = nullptr;
    QPushButton* m_aiSignIn = nullptr;
    QLabel*     m_aiNote = nullptr;
};
