#include "annotation.h"

QJsonArray Annotation::geometryToJson(const QList<QPolygonF>& geometry)
{
    QJsonArray shapes;
    for (const QPolygonF& polygon : geometry) {
        QJsonArray points;
        for (const QPointF& point : polygon)
            points.append(QJsonArray{point.x(), point.y()});
        shapes.append(points);
    }
    return shapes;
}

QList<QPolygonF> Annotation::geometryFromJson(const QJsonArray& json)
{
    QList<QPolygonF> geometry;
    for (const QJsonValue& shape : json) {
        QPolygonF polygon;
        for (const QJsonValue& point : shape.toArray()) {
            const QJsonArray xy = point.toArray();
            if (xy.size() == 2)
                polygon << QPointF(xy[0].toDouble(), xy[1].toDouble());
        }
        if (!polygon.isEmpty())
            geometry << polygon;
    }
    return geometry;
}

QString Annotation::syncName(Sync sync)
{
    switch (sync) {
    case Sync::Synced: return QStringLiteral("synced");
    case Sync::Create: return QStringLiteral("create");
    case Sync::Update: return QStringLiteral("update");
    case Sync::Delete: return QStringLiteral("delete");
    case Sync::Rejected: return QStringLiteral("rejected");
    }
    return QStringLiteral("synced");
}

Annotation::Sync Annotation::syncFromName(const QString& name)
{
    if (name == QLatin1String("create")) return Sync::Create;
    if (name == QLatin1String("update")) return Sync::Update;
    if (name == QLatin1String("delete")) return Sync::Delete;
    if (name == QLatin1String("rejected")) return Sync::Rejected;
    return Sync::Synced;
}
