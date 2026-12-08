#pragma once
#include <QJsonArray>
#include <QPolygonF>
#include <QWidget>
#include <functional>

class AnnotationStore;
class ApiClient;
class DatabaseManager;
class QFrame;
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
    /// Point the next questions at a passage, so only it and its page are sent.
    void askAbout(const QString& selection, int page, const QList<QPolygonF>& shapes);

protected:
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Anchor
    {
        int              page = -1;
        QList<QPolygonF> shapes;
        QString          quote;
        QString          asked;   ///< the reader's own question, kept with the answer if it is shared
    };

    bool available() const;
    bool shared() const;
    void clearFocus();
    QWidget* offerComment(const QString& text, const Anchor& anchor, QPushButton* leave, QWidget* parent);
    bool leaveComment(const QString& text, const Anchor& anchor);
    void refreshState();
    void loadSummary();
    void showSummary(const QString& text);
    void summarize();
    void ask();
    void send(const QString& shown, const QString& question, const Anchor& anchor,
              std::function<void(std::function<void(const QString&)>, std::function<void(const ApiError&)>)> request);
    void withPaperText(std::function<void(const QString&)> then);
    QJsonArray recentTurns(qsizetype from = 0) const;
    void addQuestion(const QString& text);
    void addAnswer(const QString& text, const Anchor& anchor, bool fresh);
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
    Anchor           m_focus;
    qsizetype        m_focusStart = 0;

    QLabel*         m_notice = nullptr;
    QScrollArea*    m_scroll = nullptr;
    QLabel*         m_summary = nullptr;
    QLabel*         m_summaryError = nullptr;
    QLabel*         m_summaryScope = nullptr;
    QVBoxLayout*    m_summaryOffer = nullptr;
    QFrame*         m_focusChip = nullptr;
    QLabel*         m_focusQuote = nullptr;
    QPushButton*    m_summaryButton = nullptr;
    QPushButton*    m_clearButton = nullptr;
    QVBoxLayout*    m_conversation = nullptr;
    QLabel*         m_emptyHint = nullptr;
    QWidget*        m_composer = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPushButton*    m_askButton = nullptr;
};
