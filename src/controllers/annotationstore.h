#pragma once
#include <QHash>
#include <QObject>
#include <QSet>
#include <functional>

#include "models/annotation.h"

class ApiClient;
class DatabaseManager;
struct ApiError;
struct ApiNote;

/**
 * @brief Notes, replies and page marks for every file, kept in the local
 * database and synced with the file's group.
 *
 * Everything is written locally first and shown at once; sync() then pushes
 * what is pending (creates are idempotent by client id) and pulls whatever
 * changed on the server since the file's last rev. A file that is not in a
 * group yet simply keeps its notes pending until it is.
 */
class AnnotationStore : public QObject
{
    Q_OBJECT

public:
    struct Target
    {
        int groupId = -1;
        int remoteFileId = -1;
        [[nodiscard]] bool isValid() const { return groupId >= 0 && remoteFileId >= 0; }
    };

    AnnotationStore(DatabaseManager* db, ApiClient* api, QObject* parent = nullptr);

    /// What to show for a file: everything but pending deletions, oldest first.
    QList<Annotation> forFile(const QString& fileUuid) const;
    Annotation        get(const QString& clientId) const;
    Target            targetFor(const QString& fileUuid) const;
    QString           fileForRemote(int groupId, int remoteFileId) const;
    bool              canEdit(const Annotation& annotation) const;
    int               currentUserId() const;

    /// Fill in identity, author and time, save, and start sending it.
    QString create(Annotation annotation);
    void    edit(const QString& clientId, const QString& body);
    void    remove(const QString& clientId);
    void    setResolved(const QString& clientId, bool resolved);

    void sync(const QString& fileUuid, std::function<void()> onDone = {});

signals:
    void changed(const QString& fileUuid);
    void problem(const QString& message);

private:
    void pushNext(const QString& fileUuid, Target target, QStringList queue);
    void pull(const QString& fileUuid, Target target);
    void finish(const QString& fileUuid);
    void landed(const QString& fileUuid, const Annotation& sent, const ApiNote& note);
    void rejected(const Annotation& annotation, const ApiError& error);
    void store(const QString& fileUuid, const ApiNote& note, const QString& localId = {});

    DatabaseManager* m_db;
    ApiClient*       m_api;
    QSet<QString>    m_running;
    QSet<QString>    m_again;
    QHash<QString, QList<std::function<void()>>> m_waiting;
};
