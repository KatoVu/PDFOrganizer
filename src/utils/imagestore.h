#pragma once
#include <QObject>
#include <QSet>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <functional>

class ApiClient;
struct ApiError;

/// Pictures attached to comments, kept on this computer under their content hash
/// and on the server per group. A comment's Markdown refers to one as
/// ![](image:<sha256>.<png|jpg|gif>).
class ImageStore : public QObject
{
    Q_OBJECT

public:
    static ImageStore* instance();

    static QString dir()
    {
        return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/images");
    }
    /// Where @p name is kept here, whether or not it has arrived yet.
    static QString path(const QString& name) { return dir() + QLatin1Char('/') + name; }
    /// The pictures @p body refers to.
    static QStringList refs(const QString& body);
    /// Copies a PNG, JPEG or GIF of at most 10 MB into the store; its name, or empty with @p error set.
    static QString add(const QString& file, QString* error);

    /// Uploads those of @p names kept here that the group has not had from this computer.
    void upload(ApiClient* api, int groupId, const QStringList& names, std::function<void()> done,
                std::function<void(const ApiError&)> failed);
    /// Downloads @p names not kept here yet; ready() says when each arrives.
    void fetch(ApiClient* api, int groupId, const QStringList& names);

signals:
    void ready(const QString& name);

private:
    using QObject::QObject;
    static QString sentMark(int groupId, const QString& name);

    QSet<QString> m_fetching;
};
