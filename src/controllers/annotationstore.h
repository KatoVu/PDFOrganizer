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
    void    setColor(const QString& clientId, const QString& color);
    void    remove(const QString& clientId);
    void    setResolved(const QString& clientId, bool resolved);

    void sync(const QString& fileUuid, std::function<void()> onDone = {});

    /// Take back this user's last create, delete or edit on the file; returns what was undone, or empty.
    QString undo(const QString& fileUuid);
    QString redo(const QString& fileUuid);

signals:
    void changed(const QString& fileUuid);
    void problem(const QString& message);

private:
    struct Step
    {
        enum class Op { Create, Remove, Edit } op;
        QList<Annotation> rows;   ///< the row, then any of this user's replies to it
        QString           before;
        QString           after;
    };

    void    record(const QString& fileUuid, Step step);
    QString replay(const QString& fileUuid, bool forward);
    QString restore(const QList<Annotation>& rows);
    QString currentId(QString clientId) const;
    static QString describe(const Step& step);

    /// @p picturesSent: the first in @p queue has had the pictures in its body uploaded.
    void pushNext(const QString& fileUuid, Target target, QStringList queue, bool picturesSent = false);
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
    QHash<QString, QList<Step>> m_undo;
    QHash<QString, QList<Step>> m_redo;
    QHash<QString, QString>     m_renamed;   ///< ids of rows that undo/redo brought back as new rows
    bool                        m_replaying = false;
};
