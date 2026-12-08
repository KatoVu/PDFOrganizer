#pragma once
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>
#include <functional>

class QNetworkAccessManager;

/// AI help on a paper, asked from this computer: Gemini with the reader's
/// own API key, or a model served by Ollama on this machine. The PDF
/// Organizer server is never part of it.
class AiClient : public QObject
{
    Q_OBJECT

public:
    enum class Provider { Gemini, Ollama };

    struct Settings
    {
        Provider provider = Provider::Gemini;
        QString  apiKey;
        QString  model;   ///< empty: the provider's default
        QUrl     ollamaUrl;
    };

    struct Turn
    {
        QString role;   ///< "user" or "model"
        QString text;
    };

    using Done = std::function<void(const QString& answer)>;
    using Failed = std::function<void(const QString& message)>;

    static AiClient* instance();

    static Settings settings();
    static void     saveSettings(const Settings& settings);
    static bool     configured();
    static QString  defaultModel(Provider provider);
    static QString  providerName();
    /// How much of a paper's text one request may carry.
    static int      paperLimit();

    void explain(const QString& passage, const QString& context, Done done, Failed failed);
    /// Answer the last of @p turns, from the whole paper or, given a @p passage, from it and @p text around it.
    void chat(QList<Turn> turns, const QString& text, const QString& passage, Done done, Failed failed);
    /// A note for the paper's other readers from what @p turns found out.
    void note(const QList<Turn>& turns, const QString& passage, Done done, Failed failed);

    /// The request body for @p provider.
    static QByteArray payload(Provider provider, const QString& model, const QString& system,
                              const QList<Turn>& turns);
    /// The answer in a reply body, or empty when there is none.
    static QString answerFrom(Provider provider, const QByteArray& body);

signals:
    void settingsChanged();

private:
    explicit AiClient(QObject* parent = nullptr);
    void generate(const QString& task, const QList<Turn>& turns, Done done, Failed failed);

    QNetworkAccessManager* m_net;
};
