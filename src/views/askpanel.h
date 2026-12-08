#pragma once
#include <QPolygonF>
#include <QWidget>
#include <functional>

#include "api/aiclient.h"

class AnnotationStore;
class DatabaseManager;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class ReaderPane;

/// The Ask drawer: a private conversation about the paper with an AI run from
/// this computer, which the reader can sum up as a note for the group.
class AskPanel : public QWidget
{
    Q_OBJECT

public:
    AskPanel(ReaderPane* pane, AnnotationStore* store, DatabaseManager* db, const QString& fileUuid);
    ~AskPanel() override;

    /// Explain a passage the reader selected, in this panel.
    void explain(const QString& selection, int page, const QList<QPolygonF>& shapes);
    /// Point the next questions at a passage, so only it and its page are sent.
    void askAbout(const QString& selection, int page, const QList<QPolygonF>& shapes);

signals:
    /// The reader wants the AI settings.
    void setupRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Anchor
    {
        int              page = -1;
        QList<QPolygonF> shapes;
        QString          quote;
        QString          asked;   ///< the reader's own question, kept with the answer if it is shared
    };

    bool shared() const;
    void clearFocus();
    bool leaveComment(const QString& text, const Anchor& anchor);
    void refreshState();
    void ask(const QString& question);
    void send(const QString& shown, const QString& question, const Anchor& anchor,
              std::function<void(AiClient::Done, AiClient::Failed)> request);
    void withPaperText(std::function<void(const QString&)> then);
    QList<AiClient::Turn> recentTurns(qsizetype from = 0) const;
    void addQuestion(const QString& text);
    void addAnswer(const QString& text, const Anchor& anchor);
    void writeNote();
    void showNoteDraft(const QString& text);
    void dropNote();
    void scrollToEnd();
    void clearConversation();
    void signIn();

    ReaderPane*      m_pane;
    AnnotationStore* m_store;
    DatabaseManager* m_db;
    QString          m_uuid;
    QString          m_paperText;
    QString          m_chat;   ///< this conversation's Gemini tab
    QList<AiClient::Turn> m_turns;
    bool             m_busy = false;
    Anchor           m_focus;
    qsizetype        m_focusStart = 0;

    QFrame*         m_setup = nullptr;
    QLabel*         m_setupText = nullptr;
    QPushButton*    m_signInButton = nullptr;
    QScrollArea*    m_scroll = nullptr;
    QLabel*         m_privacy = nullptr;
    QPushButton*    m_clearButton = nullptr;
    QWidget*        m_empty = nullptr;
    QVBoxLayout*    m_conversation = nullptr;
    QFrame*         m_note = nullptr;
    QWidget*        m_composer = nullptr;
    QPushButton*    m_noteButton = nullptr;
    QFrame*         m_focusChip = nullptr;
    QLabel*         m_focusQuote = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPushButton*    m_askButton = nullptr;
};
