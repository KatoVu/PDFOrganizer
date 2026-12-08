#pragma once
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QUrl>
#include <QStringList>

/**
 * @brief Value types mirroring the backend's JSON payloads.
 *
 * These are plain structs with a `fromJson` factory — no Qt meta-object
 * machinery, so they are cheap to copy into lambdas.
 */

// ─────────────────────────────────────────────────────────────────────────────
//  Errors
// ─────────────────────────────────────────────────────────────────────────────

/**
 * @brief One failure, in the shape every backend endpoint returns.
 *
 * The backend writes `message` for humans, so it can go straight into a
 * QMessageBox without rephrasing. `code` is the stable machine-readable half —
 * use it when a specific failure needs specific handling (see
 * ApiError::StaleNote).
 */
struct ApiError
{
    int         httpStatus = 0;         ///< 0 when the request never reached the server
    QString     code;                   ///< e.g. "forbidden", "stale_note"
    QString     message;                ///< Human-readable; safe to show as-is
    QJsonObject detail;                 ///< Endpoint-specific extras

    // Codes worth branching on.
    static constexpr auto Unauthorized       = "unauthorized";
    static constexpr auto Forbidden          = "forbidden";
    static constexpr auto NotFound           = "not_found";
    static constexpr auto AiNotConfigured    = "ai_not_configured";
    static constexpr auto StaleNote          = "stale_note";
    static constexpr auto TagExists          = "tag_exists";
    static constexpr auto EmailTaken         = "email_taken";
    static constexpr auto UserNotFound       = "user_not_found";
    static constexpr auto OwnerLocked        = "owner_locked";
    static constexpr auto StorageUnconfigured = "storage_unconfigured";
    static constexpr auto NetworkFailure     = "network_failure";
    static constexpr auto ShareCodeNotFound  = "share_code_not_found";
    /// The file is registered in the group but its bytes were never uploaded,
    /// so there is nothing to download yet.
    static constexpr auto NotUploaded        = "not_uploaded";

    [[nodiscard]] bool isNetworkFailure() const { return httpStatus == 0; }
    [[nodiscard]] bool isAuthFailure()    const { return httpStatus == 401; }

    /// Short title for the modal, derived from the kind of failure.
    [[nodiscard]] QString title() const;

    static ApiError fromJson(int httpStatus, const QJsonObject& obj);
    static ApiError network(const QString& message);
};

// ─────────────────────────────────────────────────────────────────────────────
//  Resources
// ─────────────────────────────────────────────────────────────────────────────

struct ApiUser
{
    int     id = -1;
    QString email;
    QString displayName;

    [[nodiscard]] bool isValid() const { return id >= 0; }
    static ApiUser fromJson(const QJsonObject& obj);
};

struct ApiGroup
{
    int       id = -1;
    QString   name;
    int       ownerId = -1;
    bool      isPersonal = false;
    QString   myRole;               ///< "owner" or "member"
    int       memberCount = 0;
    int       fileCount = 0;
    QDateTime createdAt;
    /// The string to hand someone so they can join this group — holding it is
    /// itself the permission, so treat it like a password. Empty for a personal
    /// group, which nobody else may join.
    QString   shareCode;
    /// Set only on a group pending deletion (see ApiClient::listDeletedGroups).
    QDateTime deletedAt;
    QDateTime purgeAt;

    [[nodiscard]] bool isValid() const { return id >= 0; }
    [[nodiscard]] bool isOwner() const { return myRole == QLatin1String("owner"); }
    [[nodiscard]] bool isShareable() const {
        return isValid() && !isPersonal && !shareCode.isEmpty();
    }
    static ApiGroup fromJson(const QJsonObject& obj);
};

struct ApiMember
{
    int       userId = -1;
    QString   email;
    QString   displayName;
    QString   role;
    QDateTime joinedAt;

    [[nodiscard]] bool isOwner() const { return role == QLatin1String("owner"); }
    static ApiMember fromJson(const QJsonObject& obj);
};

struct ApiFile
{
    int         id = -1;
    /// The client-assigned identity this listing is anchored to. Stable across
    /// a re-registration that changes contentHash (the file was annotated),
    /// which is what lets a client recognise "the same file, edited" instead
    /// of treating it as new.
    QString     uuid;
    QString     contentHash;
    QString     fileName;
    qint64      fileSizeBytes = 0;
    int         pageCount = 0;
    bool        uploaded = false;
    QDateTime   uploadedAt;
    QStringList tags;

    [[nodiscard]] bool isValid() const { return id >= 0; }
    static ApiFile fromJson(const QJsonObject& obj);
};

struct ApiTag
{
    int     id = -1;
    int     groupId = -1;
    QString name;

    static ApiTag fromJson(const QJsonObject& obj);
};

struct ApiNote
{
    int       id = -1;
    int       groupId = -1;
    int       fileId = -1;
    int       authorId = -1;
    QString   authorName;
    QString   body;
    int       version = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
    /// True when the signed-in user wrote this note. Only then may the client
    /// offer Edit/Delete — the backend enforces the same rule regardless.
    bool      editable = false;
    QString   clientId;
    int       parentId = -1;
    QString   kind = QStringLiteral("note");
    int       page = -1;
    QJsonArray geometry;     ///< polygons of [x, y] page fractions
    QString   quote;
    QString   color;
    bool      resolved = false;
    bool      anchorCurrent = true;
    bool      ai = false;
    qint64    rev = 0;
    bool      deleted = false;

    [[nodiscard]] bool isValid() const { return id >= 0; }
    static ApiNote fromJson(const QJsonObject& obj);
};

struct ApiAiAnswer
{
    QString   text;
    QString   model;
    QDateTime createdAt;
    bool      cached = false;

    static ApiAiAnswer fromJson(const QJsonObject& obj);
};

struct ApiPaper
{
    int         fileId = -1;
    QString     doi;
    QString     arxivId;
    QString     title;
    QStringList authors;
    int         year = 0;
    QString     venue;
    QString     abstract;
    QString     url;
    QString     workType;
    QString     openalexId;
    int         citedByCount = -1;
    QString     source;
    bool        edited = false;

    [[nodiscard]] bool isValid() const { return !title.isEmpty(); }
    /// "Vaswani et al., 2017" style, or the title when there are no authors.
    [[nodiscard]] QString shortCitation() const;
    QJsonObject toJson() const;
    static ApiPaper fromJson(const QJsonObject& obj);
};

struct ApiGraphNode
{
    QString id;   ///< OpenAlex id ("W…") or "s2:" + a Semantic Scholar id
    QString doi;
    QString title;
    int     year = 0;
    QString firstAuthor;
    int     citedByCount = 0;
    int     fileId = -1;        ///< the group's listing, when the group has it
    int     citedByGroup = 0;   ///< how many of the group's papers cite it

    /// "Vaswani 2017", or the start of the title.
    [[nodiscard]] QString label() const;
    /// Where to read about it online.
    [[nodiscard]] QUrl link() const;
    static ApiGraphNode fromJson(const QJsonObject& obj);
};

struct ApiGraph
{
    ApiGraphNode        paper;
    QList<ApiGraphNode> references;
    QList<ApiGraphNode> citedBy;
    static ApiGraph fromJson(const QJsonObject& obj);
};

struct ApiMissing
{
    QList<ApiGraphNode> papers;
    int                 considered = 0;
    int                 total = 0;
    static ApiMissing fromJson(const QJsonObject& obj);
};

struct ApiViewer
{
    int     userId = -1;
    QString name;
};

struct ApiSyncStatus
{
    int           groupId = -1;
    int           totalFiles = 0;
    int           uploadedFiles = 0;
    /// Registered in the group but never uploaded — the upload side of a sync.
    QList<ApiFile> pending;
    /// Every file in the group. The server cannot know what this machine holds
    /// on disk, so the download side is worked out here by subtracting the
    /// content hashes we already have from this list.
    QList<ApiFile> files;

    static ApiSyncStatus fromJson(const QJsonObject& obj);
};

/// What a removal actually did. Detaching a file from a group and destroying
/// the stored copy are separate acts: the second is owner-only and is skipped
/// when another group still shares the same content.
struct ApiFileRemoval
{
    int     fileId = -1;
    bool    detached = false;
    bool    purged = false;
    bool    stillReferenced = false;
    QString message;

    static ApiFileRemoval fromJson(const QJsonObject& obj);
};

struct ApiUploadResult
{
    int     fileId = -1;
    bool    uploaded = false;
    bool    alreadyPresent = false;
    QString message;

    static ApiUploadResult fromJson(const QJsonObject& obj);
};

/**
 * @brief One change another member made, pushed over the WebSocket.
 *
 * Events carry no content — only what changed and where. The client re-fetches
 * whatever it happens to be showing, which is why a session that was offline
 * while things happened recovers on its next reload rather than needing the
 * events it missed.
 *
 * @p actorId is whoever caused it, and it may well be the signed-in user: the
 * same account on a second machine gets the event too, and wants it.
 */
struct ApiRemoteEvent
{
    QString type;           ///< "note_created", "file_registered", …
    int     groupId = -1;
    int     fileId  = -1;   ///< -1 when the change was not about one file
    int     noteId  = -1;
    int     tagId   = -1;
    int     actorId = -1;
    int     userId  = -1;   ///< The member added or removed, for group_member_*

    // Types worth branching on. Anything else still counts as "this group
    // moved", which is all the sync indicators need.
    static constexpr auto FileRegistered  = "file_registered";
    static constexpr auto FileRemoved     = "file_removed";
    static constexpr auto FileUploaded    = "file_uploaded";
    static constexpr auto NoteCreated     = "note_created";
    static constexpr auto NoteUpdated     = "note_updated";
    static constexpr auto NoteDeleted     = "note_deleted";
    static constexpr auto FileTagsChanged = "file_tags_changed";
    static constexpr auto GroupDeleted    = "group_deleted";
    static constexpr auto MemberRemoved   = "group_member_removed";

    [[nodiscard]] bool isValid() const { return !type.isEmpty(); }
    /// True for anything that changes the group's tag vocabulary or a file's
    /// tags — the sidebar chips are rebuilt from scratch either way.
    [[nodiscard]] bool touchesTags() const { return type.startsWith(QLatin1String("tag_")) ||
                                                    type == QLatin1String(FileTagsChanged); }
    [[nodiscard]] bool touchesNotes() const { return type.startsWith(QLatin1String("note_")); }
    /// Deleted, restored, or changed hands: the group list itself moved.
    [[nodiscard]] bool touchesGroup() const { return type.startsWith(QLatin1String("group_")); }
    [[nodiscard]] bool touchesFiles() const { return type.startsWith(QLatin1String("file_")) &&
                                                     type != QLatin1String(FileTagsChanged); }

    static ApiRemoteEvent fromJson(const QJsonObject& obj);
};

struct ApiServerInfo
{
    QString status;
    QString version;
    bool    databaseOk = false;
    bool    storageConfigured = false;
    bool    registrationOpen = true;

    static ApiServerInfo fromJson(const QJsonObject& obj);
};
