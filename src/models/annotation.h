#pragma once
#include <QDateTime>
#include <QJsonArray>
#include <QList>
#include <QPolygonF>
#include <QString>

/// A note, reply or mark on a paper, as this machine knows it. Rows written
/// here start as pending and become synced once the server has them.
struct Annotation
{
    enum class Sync { Synced, Create, Update, Delete, Rejected };

    QString          clientId;
    int              serverId = -1;
    QString          fileUuid;
    QString          parentClientId;
    int              parentServerId = -1;
    QString          kind = QStringLiteral("note");
    int              page = -1;
    QList<QPolygonF> geometry;   ///< page fractions
    QString          quote;
    QString          color;
    QString          body;
    int              authorId = -1;
    QString          authorName;
    int              version = 0;
    qint64           rev = 0;
    bool             resolved = false;
    bool             anchorCurrent = true;
    bool             ai = false;      ///< written by the AI, left by its author for the group
    QDateTime        createdAt;
    QDateTime        updatedAt;
    Sync             sync = Sync::Create;

    [[nodiscard]] bool isValid() const { return !clientId.isEmpty(); }
    [[nodiscard]] bool isReply() const { return !parentClientId.isEmpty() || parentServerId >= 0; }
    [[nodiscard]] bool isAnchored() const { return page >= 0; }
    [[nodiscard]] bool isPending() const { return sync != Sync::Synced && sync != Sync::Rejected; }

    static QJsonArray       geometryToJson(const QList<QPolygonF>& geometry);
    static QList<QPolygonF> geometryFromJson(const QJsonArray& json);
    static QString          syncName(Sync sync);
    static Sync             syncFromName(const QString& name);
};
