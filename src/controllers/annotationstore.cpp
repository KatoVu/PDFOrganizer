#include "annotationstore.h"
#include "utils/imagestore.h"

#include "api/apiclient.h"
#include "database/databasemanager.h"

#include <QFileInfo>
#include <QUuid>

#include <utility>

AnnotationStore::AnnotationStore(DatabaseManager* db, ApiClient* api, QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_api(api)
{}

QList<Annotation> AnnotationStore::forFile(const QString& fileUuid) const
{
    QList<Annotation> rows = m_db->annotationsForFile(fileUuid);
    QHash<int, QString> byServer;
    for (const Annotation& a : std::as_const(rows)) {
        if (a.serverId >= 0)
            byServer.insert(a.serverId, a.clientId);
    }
    QList<Annotation> visible;
    for (Annotation& a : rows) {
        if (a.sync == Annotation::Sync::Delete)
            continue;
        if (a.parentClientId.isEmpty() && a.parentServerId >= 0)
            a.parentClientId = byServer.value(a.parentServerId);
        visible << a;
    }
    return visible;
}

Annotation AnnotationStore::get(const QString& clientId) const
{
    return m_db->annotation(clientId);
}

AnnotationStore::Target AnnotationStore::targetFor(const QString& fileUuid) const
{
    const QString path = m_db->pathForUuid(fileUuid);
    if (path.isEmpty())
        return {};
    const int groupId = m_db->folderGroupId(QFileInfo(path).absolutePath());
    if (groupId < 0)
        return {};
    return {groupId, m_db->remoteFileId(groupId, fileUuid)};
}

QString AnnotationStore::fileForRemote(int groupId, int remoteFileId) const
{
    const QString path = m_db->pathForRemoteFile(groupId, remoteFileId);
    return path.isEmpty() ? QString() : m_db->fileUuid(path);
}

int AnnotationStore::currentUserId() const
{
    return m_api->isAuthenticated() ? m_api->currentUser().id : -1;
}

bool AnnotationStore::canEdit(const Annotation& annotation) const
{
    return annotation.authorId < 0 || annotation.authorId == currentUserId();
}

QString AnnotationStore::create(Annotation annotation)
{
    annotation.clientId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    annotation.serverId = -1;
    annotation.authorId = currentUserId();
    annotation.authorName = m_api->isAuthenticated() ? m_api->currentUser().displayName : tr("You");
    annotation.createdAt = annotation.updatedAt = QDateTime::currentDateTimeUtc();
    annotation.sync = Annotation::Sync::Create;
    if (!m_db->saveAnnotation(annotation))
        return {};
    record(annotation.fileUuid, {Step::Op::Create, {annotation}, {}, {}});
    emit changed(annotation.fileUuid);
    sync(annotation.fileUuid);
    return annotation.clientId;
}

void AnnotationStore::edit(const QString& clientId, const QString& body)
{
    Annotation a = get(clientId);
    if (!a.isValid() || a.body == body)
        return;
    record(a.fileUuid, {Step::Op::Edit, {a}, a.body, body});
    a.body = body;
    a.updatedAt = QDateTime::currentDateTimeUtc();
    if (a.sync == Annotation::Sync::Synced)
        a.sync = Annotation::Sync::Update;
    else if (a.sync == Annotation::Sync::Rejected)
        a.sync = Annotation::Sync::Create;
    m_db->saveAnnotation(a);
    emit changed(a.fileUuid);
    sync(a.fileUuid);
}

void AnnotationStore::setColor(const QString& clientId, const QString& color)
{
    Annotation a = get(clientId);
    if (!a.isValid() || a.color == color || !canEdit(a))
        return;
    a.color = color;
    a.updatedAt = QDateTime::currentDateTimeUtc();
    if (a.sync == Annotation::Sync::Synced)
        a.sync = Annotation::Sync::Update;
    else if (a.sync == Annotation::Sync::Rejected)
        a.sync = Annotation::Sync::Create;
    m_db->saveAnnotation(a);
    emit changed(a.fileUuid);
    sync(a.fileUuid);
}

void AnnotationStore::remove(const QString& clientId)
{
    Annotation a = get(clientId);
    if (!a.isValid())
        return;
    qInfo("annotations: removing %s (%s, page %d)", qPrintable(clientId), qPrintable(a.kind), a.page);
    if (!m_replaying) {
        Step step{Step::Op::Remove, {a}, {}, {}};
        for (const Annotation& reply : forFile(a.fileUuid)) {
            if (reply.parentClientId == clientId && canEdit(reply))
                step.rows << reply;
        }
        record(a.fileUuid, step);
    }
    if (a.serverId < 0) {
        m_db->removeAnnotation(clientId);
    } else {
        a.sync = Annotation::Sync::Delete;
        m_db->saveAnnotation(a);
    }
    emit changed(a.fileUuid);
    sync(a.fileUuid);
}

void AnnotationStore::record(const QString& fileUuid, Step step)
{
    if (m_replaying)
        return;
    QList<Step>& steps = m_undo[fileUuid];
    steps.append(std::move(step));
    if (steps.size() > 100)
        steps.removeFirst();
    m_redo.remove(fileUuid);
}

QString AnnotationStore::currentId(QString clientId) const
{
    while (m_renamed.contains(clientId))
        clientId = m_renamed.value(clientId);
    return clientId;
}

QString AnnotationStore::restore(const QList<Annotation>& rows)
{
    if (rows.isEmpty())
        return {};
    Annotation root = rows.first();
    root.parentClientId = currentId(root.parentClientId);
    if (root.isReply())
        root.parentServerId = get(root.parentClientId).serverId;
    const QString id = create(root);
    if (id.isEmpty())
        return {};
    m_renamed.insert(rows.first().clientId, id);
    for (int i = 1; i < rows.size(); ++i) {
        Annotation reply = rows[i];
        reply.parentClientId = id;
        reply.parentServerId = -1;
        m_renamed.insert(rows[i].clientId, create(reply));
    }
    return id;
}

QString AnnotationStore::describe(const Step& step)
{
    const Annotation& a = step.rows.first();
    const QString what = a.isReply()                            ? tr("reply")
        : a.kind == QLatin1String("ink")                        ? tr("drawing")
        : a.kind == QLatin1String("underline")                  ? tr("underline")
        : a.kind == QLatin1String("area") && a.body.isEmpty()   ? tr("boxed area")
        : a.kind == QLatin1String("highlight") && a.body.isEmpty() ? tr("highlight")
                                                                : tr("comment");
    switch (step.op) {
    case Step::Op::Create: return tr("Added %1").arg(what);
    case Step::Op::Remove: return tr("Deleted %1").arg(what);
    case Step::Op::Edit:   return tr("Edited %1").arg(what);
    }
    return {};
}

QString AnnotationStore::replay(const QString& fileUuid, bool forward)
{
    QList<Step>& from = forward ? m_redo[fileUuid] : m_undo[fileUuid];
    QList<Step>& to = forward ? m_undo[fileUuid] : m_redo[fileUuid];
    while (!from.isEmpty()) {
        const Step step = from.takeLast();
        const QString id = currentId(step.rows.first().clientId);
        const Annotation now = get(id);
        const bool present = now.isValid() && now.sync != Annotation::Sync::Delete;
        // Steps whose row someone else has since deleted are skipped, not replayed onto nothing.
        const bool wantPresent = (step.op == Step::Op::Remove) != forward;
        if (step.op != Step::Op::Edit && present == wantPresent)
            continue;
        if (step.op == Step::Op::Edit && !present)
            continue;
        m_replaying = true;
        if (step.op == Step::Op::Edit)
            edit(id, forward ? step.after : step.before);
        else if (wantPresent)
            restore(step.rows);
        else
            remove(id);
        m_replaying = false;
        to.append(step);
        return describe(step);
    }
    return {};
}

QString AnnotationStore::undo(const QString& fileUuid)
{
    return replay(fileUuid, false);
}

QString AnnotationStore::redo(const QString& fileUuid)
{
    return replay(fileUuid, true);
}

void AnnotationStore::setResolved(const QString& clientId, bool resolved)
{
    const Annotation a = get(clientId);
    if (!a.isValid())
        return;
    if (!m_api->isAuthenticated() || a.serverId < 0) {
        emit problem(tr("Resolving a thread needs a connection to its group."));
        return;
    }
    const QString fileUuid = a.fileUuid;
    m_api->resolveNote(
        a.serverId, resolved,
        [this, fileUuid](const ApiNote& note) {
            store(fileUuid, note);
            emit changed(fileUuid);
        },
        [this](const ApiError& error) { emit problem(error.message); });
}

void AnnotationStore::sync(const QString& fileUuid, std::function<void()> onDone)
{
    if (onDone)
        m_waiting[fileUuid].append(std::move(onDone));
    if (m_running.contains(fileUuid)) {
        m_again.insert(fileUuid);
        return;
    }
    const Target target = targetFor(fileUuid);
    if (fileUuid.isEmpty() || !m_api->isAuthenticated() || !target.isValid()) {
        finish(fileUuid);
        return;
    }
    m_running.insert(fileUuid);
    QStringList queue;
    for (const Annotation& a : m_db->annotationsForFile(fileUuid)) {
        if (a.isPending())
            queue << a.clientId;
    }
    pushNext(fileUuid, target, queue);
}

void AnnotationStore::finish(const QString& fileUuid)
{
    const bool ran = m_running.remove(fileUuid);
    if (m_again.remove(fileUuid)) {
        sync(fileUuid);
        return;
    }
    if (ran)
        emit changed(fileUuid);
    const QList<std::function<void()>> waiting = m_waiting.take(fileUuid);
    for (const auto& callback : waiting)
        callback();
}

void AnnotationStore::pushNext(const QString& fileUuid, Target target, QStringList queue, bool picturesSent)
{
    if (queue.isEmpty()) {
        pull(fileUuid, target);
        return;
    }
    const Annotation a = get(queue.takeFirst());
    const auto next = [this, fileUuid, target, queue] { pushNext(fileUuid, target, queue); };
    if (!a.isValid() || !a.isPending()) {
        next();
        return;
    }
    const auto failed = [this, fileUuid, a, next](const ApiError& error) {
        if (error.isNetworkFailure() || error.isAuthFailure() || error.httpStatus >= 500) {
            finish(fileUuid);
            return;
        }
        rejected(a, error);
        next();
    };
    if (a.sync != Annotation::Sync::Delete && !picturesSent) {
        const QStringList pictures = ImageStore::refs(a.body);
        if (!pictures.isEmpty()) {
            ImageStore::instance()->upload(m_api, target.groupId, pictures, [this, fileUuid, target, queue, a] {
                pushNext(fileUuid, target, QStringList{a.clientId} + queue, true);
            }, failed);
            return;
        }
    }

    switch (a.sync) {
    case Annotation::Sync::Create: {
        QJsonObject payload{
            {QStringLiteral("client_id"), a.clientId},
            {QStringLiteral("body"), a.body},
            {QStringLiteral("kind"), a.kind},
        };
        if (a.isAnchored()) {
            payload.insert(QStringLiteral("page"), a.page);
            payload.insert(QStringLiteral("geometry"), Annotation::geometryToJson(a.geometry));
            if (!a.quote.isEmpty())
                payload.insert(QStringLiteral("quote"), a.quote.left(5000));
        }
        if (!a.color.isEmpty())
            payload.insert(QStringLiteral("color"), a.color);
        if (a.ai)
            payload.insert(QStringLiteral("ai"), true);
        if (a.isReply()) {
            const int parentId = a.parentServerId >= 0 ? a.parentServerId : get(a.parentClientId).serverId;
            if (parentId < 0) {
                next();
                return;
            }
            payload.insert(QStringLiteral("parent_id"), parentId);
        }
        m_api->createAnnotation(
            target.groupId, target.remoteFileId, payload,
            [this, fileUuid, a, next](const ApiNote& note) {
                landed(fileUuid, a, note);
                next();
            },
            failed);
        return;
    }
    case Annotation::Sync::Update:
        m_api->updateNote(
            a.serverId, a.body, a.color, a.version,
            [this, fileUuid, a, next](const ApiNote& note) {
                landed(fileUuid, a, note);
                next();
            },
            failed);
        return;
    case Annotation::Sync::Delete:
        m_api->deleteNote(
            a.serverId,
            [this, a, next] {
                m_db->removeAnnotation(a.clientId);
                next();
            },
            failed);
        return;
    default:
        next();
    }
}

void AnnotationStore::landed(const QString& fileUuid, const Annotation& sent, const ApiNote& note)
{
    Annotation now = get(sent.clientId);
    if (!now.isValid()) {
        m_api->deleteNote(note.id, {}, [](const ApiError&) {});
        return;
    }
    if (now.updatedAt != sent.updatedAt || now.sync == Annotation::Sync::Delete) {
        now.serverId = note.id;
        now.version = note.version;
        if (now.sync == Annotation::Sync::Create)
            now.sync = Annotation::Sync::Update;
        m_db->saveAnnotation(now);
        m_again.insert(fileUuid);
        return;
    }
    store(fileUuid, note, sent.clientId);
}

void AnnotationStore::rejected(const Annotation& annotation, const ApiError& error)
{
    Annotation a = annotation;
    if (a.sync == Annotation::Sync::Create) {
        a.sync = Annotation::Sync::Rejected;
        m_db->saveAnnotation(a);
        emit problem(tr("A note could not be shared: %1").arg(error.message));
        return;
    }
    if (a.sync == Annotation::Sync::Delete && error.httpStatus == 404) {
        m_db->removeAnnotation(a.clientId);
        return;
    }
    // The server's copy wins; the next pull brings it back.
    a.sync = Annotation::Sync::Synced;
    a.rev = 0;
    m_db->saveAnnotation(a);
    if (error.code == QLatin1String(ApiError::StaleNote))
        emit problem(tr("A note changed somewhere else, so your edit was not saved. Your text was:\n%1").arg(annotation.body));
    else
        emit problem(error.message);
}

void AnnotationStore::pull(const QString& fileUuid, Target target)
{
    const qint64 since = m_db->annotationCursor(target.groupId, target.remoteFileId);
    m_api->listNotesSince(
        target.groupId, target.remoteFileId, since,
        [this, fileUuid, target, since](const QList<ApiNote>& notes) {
            qint64 top = since;
            for (const ApiNote& note : notes) {
                store(fileUuid, note);
                top = qMax(top, note.rev);
                ImageStore::instance()->fetch(m_api, target.groupId, ImageStore::refs(note.body));
            }
            m_db->setAnnotationCursor(target.groupId, target.remoteFileId, top);
            finish(fileUuid);
        },
        [this, fileUuid](const ApiError&) { finish(fileUuid); });
}

void AnnotationStore::store(const QString& fileUuid, const ApiNote& note, const QString& localId)
{
    QString id = localId;
    if (id.isEmpty())
        id = note.clientId.isEmpty() ? m_db->annotationIdForServer(note.id) : note.clientId;
    if (id.isEmpty())
        id = QStringLiteral("srv-%1").arg(note.id);

    if (note.deleted) {
        if (get(id).isValid())
            qInfo("annotations: %s was deleted on the server", qPrintable(id));
        m_db->removeAnnotation(id);
        return;
    }

    Annotation a = get(id);
    if (a.isValid() && a.isPending() && localId.isEmpty()) {
        // A local edit is still on its way; keep it, take only what it does not touch.
        a.serverId = note.id;
        a.resolved = note.resolved;
        a.anchorCurrent = note.anchorCurrent;
        a.ai = note.ai;
        m_db->saveAnnotation(a);
        return;
    }

    a.clientId = id;
    a.serverId = note.id;
    a.fileUuid = fileUuid;
    a.parentServerId = note.parentId;
    a.parentClientId = note.parentId >= 0 ? m_db->annotationIdForServer(note.parentId) : QString();
    // Anchors never change on the server, so a copy without one comes from a server too old to keep it.
    if (a.isValid() && a.isAnchored() && note.page < 0) {
        static bool warned = false;
        if (!std::exchange(warned, true))
            emit problem(tr("The server is out of date and does not keep where comments are on the page. "
                            "They stay on this computer, but the group sees them without their passage."));
    } else {
        a.kind = note.kind;
        a.page = note.page;
        a.geometry = Annotation::geometryFromJson(note.geometry);
        a.quote = note.quote;
    }
    a.color = note.color;
    a.body = note.body;
    a.authorId = note.authorId;
    a.authorName = note.authorName;
    a.version = note.version;
    a.rev = note.rev;
    a.resolved = note.resolved;
    a.anchorCurrent = note.anchorCurrent;
    a.createdAt = note.createdAt;
    a.updatedAt = note.updatedAt;
    a.sync = Annotation::Sync::Synced;
    m_db->saveAnnotation(a);
}
