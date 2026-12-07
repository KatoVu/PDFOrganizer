#pragma once
#include <QJsonArray>
#include <QPolygonF>
#include <QWidget>
#include <functional>

class AnnotationStore;
class ApiClient;
class DatabaseManager;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class ReaderPane;
struct ApiError;

/// The Ask drawer: the group's summary of the paper, and private questions
/// about it answered by the server's AI.
class AskPanel : public QWidget
{
    Q_OBJECT

public:
    AskPanel(ReaderPane* pane, AnnotationStore* store, ApiClient* api, DatabaseManager* db,
             const QString& fileUuid);

    /// Explain a passage the reader selected, in this panel.
    void explain(const QString& selection, int page, const QList<QPolygonF>& shapes);

protected:
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Anchor
    {
        int              page = -1;
        QList<QPolygonF> shapes;
        QString          quote;
    };

    bool available() const;
    void refreshState();
    void loadSummary();
    void showSummary(const QString& text);
    void summarize();
    void ask();
    void send(const QString& shown, const QString& question, const Anchor& anchor,
              std::function<void(std::function<void(const QString&)>, std::function<void(const ApiError&)>)> request);
    void withPaperText(std::function<void(const QString&)> then);
    QJsonArray recentTurns() const;
    void addQuestion(const QString& text);
    void addAnswer(const QString& text, const Anchor& anchor);
    QLabel* addPending();
    void failed(QLabel* pending, const ApiError& error);
    void clearConversation();

    ReaderPane*      m_pane;
    AnnotationStore* m_store;
    ApiClient*       m_api;
    DatabaseManager* m_db;
    QString          m_uuid;
    QString          m_paperText;
    QList<QPair<QString, QString>> m_turns;   ///< role, text
    int              m_configured = -1;       ///< -1 unknown
    bool             m_loaded = false;
    bool             m_busy = false;

    QLabel*         m_notice = nullptr;
    QScrollArea*    m_scroll = nullptr;
    QLabel*         m_summary = nullptr;
    QLabel*         m_summaryError = nullptr;
    QPushButton*    m_summaryButton = nullptr;
    QPushButton*    m_clearButton = nullptr;
    QVBoxLayout*    m_conversation = nullptr;
    QLabel*         m_emptyHint = nullptr;
    QWidget*        m_composer = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPushButton*    m_askButton = nullptr;
};
