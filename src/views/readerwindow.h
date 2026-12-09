#pragma once
#include <QHash>
#include <QMainWindow>
#include <QPointer>

class DatabaseManager;
class QStackedWidget;
class QTabWidget;
class QVBoxLayout;
class ReaderPane;

/// The reader: one window, one tab per open paper.
class ReaderWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit ReaderWindow(DatabaseManager* db, QWidget* parent = nullptr);

    /// Show @p filePath, reusing its tab when it is already open.
    ReaderPane* open(const QString& filePath);
    QList<ReaderPane*> panes() const;
    /// The page shown with no paper open: open a file, drop one, or pick a recent one.
    void showStart();
    void chooseFiles();

    static bool isPdf(const QString& path);

signals:
    void paneOpened(ReaderPane* pane);
    /// The paper in front changed; nullptr once the window closes.
    void currentPaneChanged(ReaderPane* pane);
    void libraryRequested();
    /// The last tab closed; the owner decides between the start page and closing.
    void lastTabClosed();

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void closeTab(int index);
    /// Asks before closing papers whose closing throws something away; true to go ahead.
    bool confirmClose(const QList<ReaderPane*>& panes);
    void updateTitle();
    void applyFocusMode(bool on);
    void showToolTab(ReaderPane* owner, QWidget* page, const QString& name);
    ReaderPane* paneAt(int index) const;
    QWidget* buildStart();
    void refreshRecent();
    void remember(const QString& filePath);

    DatabaseManager* m_db;
    QStackedWidget*  m_stack;
    QTabWidget*      m_tabs;
    QWidget*         m_start = nullptr;
    QVBoxLayout*     m_recent = nullptr;
    bool             m_focusFullScreen = false;
    QHash<QWidget*, QPointer<ReaderPane>> m_toolOwners;   ///< tabs a paper opened, such as its citations
};
