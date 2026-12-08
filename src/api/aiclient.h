#pragma once
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <functional>

class QProcess;

/// AI help on a paper, asked from this computer through Gemini's website in a
/// browser signed in to the reader's Google account. A Python helper shipped
/// inside the app (webchat.bridge) drives that browser with Playwright, one tab
/// per conversation. The PDF Organizer server is never part of it.
class AiClient : public QObject
{
    Q_OBJECT

public:
    enum class Browser { Chromium, Camoufox };

    struct Settings
    {
        Browser browser = Browser::Chromium;
        QString chromePath;   ///< empty: the first Chromium, Chrome or Edge found
        bool    showBrowser = false;
    };

    struct Turn
    {
        QString role;   ///< "user" or "model"
        QString text;
    };

    /// What to type into Gemini: @c opening starts a new chat, @c followUp
    /// continues one whose tab is still open. The helper picks.
    struct Prompt
    {
        QString opening;
        QString followUp;
        bool    openingHasPaper = false;
        bool    followUpHasPaper = false;
        QStringList images;   ///< image files attached to the question
    };

    using Done = std::function<void(const QString& answer)>;
    using Failed = std::function<void(const QString& message)>;

    static AiClient* instance();

    static Settings settings();
    static void     saveSettings(const Settings& settings);
    /// Signed in to Google through signIn(). Gemini also answers signed out, with tighter limits.
    static bool     signedIn();
    /// Gemini showed a sign-in wall instead of answering, so asking waits for signIn().
    static bool     needsSignIn();
    /// The Chromium-family browser to drive, or empty when none is found.
    static QString  chromium();
    /// uv, or a Python to run the helper with; empty when there is neither.
    static QString  runtime();
    /// How much of a paper's text one question may carry.
    static int      paperLimit();
    /// How many questions Gemini answers at once, each in its own tab; the rest wait their turn.
    static constexpr int kParallel = 3;

    /// Each call names the @p chat it belongs to: one conversation, one Gemini tab.
    /// @p images go along when Gemini takes them; imagesBlocked() says when it does not.
    void explain(const QString& chat, const QString& passage, const QString& context, Done done, Failed failed,
                 const QStringList& images = {});
    /// Answer the last of @p turns, from the whole paper or, given a @p passage, from it and @p text around it.
    void chat(const QString& chat, const QList<Turn>& turns, const QString& text, const QString& passage,
              Done done, Failed failed, const QStringList& images = {});
    /// A note for the paper's other readers from what @p turns found out.
    void note(const QString& chat, const QList<Turn>& turns, const QString& passage, Done done, Failed failed);
    /// Close the tab of a conversation the reader cleared or closed.
    void forget(const QString& chat);
    /// A question in @p chat waits for a free tab.
    bool isQueued(const QString& chat) const;
    /// Open a visible browser to sign in to Google; done once Gemini is ready.
    void signIn(Done done, Failed failed);

    static Prompt chatPrompt(const QList<Turn>& turns, const QString& text, const QString& passage, bool paperSent);
    static Prompt explainPrompt(const QString& passage, const QString& context);
    static Prompt notePrompt(const QList<Turn>& turns, const QString& passage);

signals:
    void settingsChanged();
    void signedInChanged();
    /// A queued question in @p chat went to Gemini.
    void started(const QString& chat);
    /// Gemini would not take the images sent in @p chat (signed out), so it answered without them.
    void imagesBlocked(const QString& chat);

private:
    struct Waiting
    {
        QString chat;
        Prompt  prompt;
        Done    done;
        Failed  failed;
    };

    explicit AiClient(QObject* parent = nullptr);
    void    ask(const QString& chat, const Prompt& prompt, Done done, Failed failed);
    void    send(QJsonObject request, Waiting waiting);
    void    pump();
    bool    start(QString* error);
    void    stop(const QString& reason);
    void    readAnswers();
    void    failAll(const QString& message);
    void    setFlag(const char* key, bool value);
    QString stoppedMessage() const;

    QProcess*            m_bridge = nullptr;
    QByteArray           m_buffer;
    QStringList          m_log;
    QHash<int, Waiting>  m_waiting;
    QList<QPair<QJsonObject, Waiting>> m_queue;
    QSet<QString>        m_paperChats;
    int                  m_nextId = 1;
};
