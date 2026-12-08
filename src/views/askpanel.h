#pragma once
#include <QImage>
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

/// The Ask drawer: private conversations with an AI run from this computer, one
/// about the whole paper and one per passage the reader asked about. Several
/// answer at once while the reader goes on reading; each passage's conversation
/// is marked beside it on the page. They last as long as the paper stays open.
class AskPanel : public QWidget
{
    Q_OBJECT

public:
    AskPanel(ReaderPane* pane, AnnotationStore* store, DatabaseManager* db, const QString& fileUuid);
    ~AskPanel() override;

    /// Explain a passage the reader selected, in a conversation of its own.
    /// With an @p image, the selection was a boxed area and Gemini is shown its picture.
    void explain(const QString& selection, int page, const QList<QPolygonF>& shapes, const QImage& image = {});
    /// Start a conversation about a passage, so only it and its page are sent.
    void askAbout(const QString& selection, int page, const QList<QPolygonF>& shapes, const QImage& image = {});
    /// Conversations that closing the paper throws away.
    int openConversations() const;

signals:
    /// The reader wants the AI settings.
    void setupRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Entry
    {
        QString role;    ///< "user" or "model"
        QString text;    ///< what Gemini was asked, or its answer
        QString shown;   ///< the question as its bubble shows it
        bool    left = false;
        QString comment;   ///< the comment or summary note it was left as
    };

    struct Thread
    {
        QString          id;   ///< its Gemini tab; its mark on the page is "ai:" + id
        int              page = -1;   ///< -1: about the whole paper
        QList<QPolygonF> shapes;
        QString          quote;
        QImage           image;    ///< an area's screenshot, sent to Gemini as a picture
        QString          notice;   ///< e.g. that Gemini would not take the picture
        QList<Entry>     entries;
        QString          asking;   ///< the question being answered, as shown
        QString          error;
        QString          draft;
        QString          note;
        bool             hasNote = false;
        bool             writingNote = false;

        bool busy() const { return !asking.isEmpty() || writingNote; }
        bool talked() const { return !entries.isEmpty() || busy(); }
    };

    Thread*     thread(const QString& id);
    QImage      areaImage() const;
    Thread&     paper() { return m_threads.first(); }
    QString     newThread(int page, const QList<QPolygonF>& shapes, const QString& quote, const QImage& image = {});
    /// The thread's picture as a file to attach, while Gemini has not seen it yet.
    QStringList images(const Thread& thread) const;
    QString     passage(const Thread& thread) const;
    /// Show a conversation, or with an empty @p id the list of them.
    void        open(const QString& id);
    void        remove(const QString& id);
    void        changed(const QString& id);
    void        rebuild();
    void        buildList();
    void        buildThread(const Thread& thread);
    QWidget*    threadCard(const Thread& thread);
    void        addAnswer(const Thread& thread, int index);
    void        addNoteDraft(const Thread& thread);
    QString     stateText(const Thread& thread) const;
    void        refreshState();
    void        updateMarks();
    void        ask(const QString& question);
    /// @p retry goes back into the composer if asking fails.
    void        send(const QString& id, const QString& shown, const QString& question, const QString& retry,
                     std::function<void(AiClient::Done, AiClient::Failed)> request);
    void        withPaperText(std::function<void(const QString&)> then);
    QList<AiClient::Turn> turns(const Thread& thread) const;
    void        writeNote();
    QString     leaveComment(const Thread& thread, const QString& text, const QString& asked);
    void        clearLayout();
    void        scrollToEnd();
    void        signIn();
    QString     signedOutText() const;

    ReaderPane*      m_pane;
    AnnotationStore* m_store;
    DatabaseManager* m_db;
    QString          m_uuid;
    QString          m_paperText;
    QList<Thread>    m_threads;   ///< the whole paper's first, then passages as asked
    QString          m_open;      ///< the conversation shown; empty for the list

    QFrame*         m_setup = nullptr;
    QLabel*         m_setupText = nullptr;
    QPushButton*    m_signInButton = nullptr;
    QLabel*         m_setupTitle = nullptr;
    QLabel*         m_setupBody = nullptr;
    QPushButton*    m_setupButton = nullptr;
    QFrame*         m_signedOut = nullptr;
    QLabel*         m_signedOutText = nullptr;
    QPushButton*    m_signedOutButton = nullptr;
    QWidget*        m_header = nullptr;
    QPushButton*    m_back = nullptr;
    QLabel*         m_title = nullptr;
    QPushButton*    m_removeButton = nullptr;
    QScrollArea*    m_scroll = nullptr;
    QVBoxLayout*    m_content = nullptr;
    QWidget*        m_composer = nullptr;
    QPushButton*    m_noteButton = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPushButton*    m_askButton = nullptr;
};
