#pragma once
#include <QHash>
#include <QMainWindow>
#include <QPointer>

class DatabaseManager;
class QTabWidget;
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

signals:
    void paneOpened(ReaderPane* pane);
    /// The paper in front changed; nullptr once the window closes.
    void currentPaneChanged(ReaderPane* pane);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void closeTab(int index);
    void updateTitle();
    void applyFocusMode(bool on);
    void showToolTab(ReaderPane* owner, QWidget* page, const QString& name);
    ReaderPane* paneAt(int index) const;

    DatabaseManager* m_db;
    QTabWidget*      m_tabs;
    bool             m_focusFullScreen = false;
    QHash<QWidget*, QPointer<ReaderPane>> m_toolOwners;   ///< tabs a paper opened, such as its citations
};
