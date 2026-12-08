#pragma once
#include <QHash>
#include <QObject>
#include <optional>

#include "models/annotation.h"

class AnnotationStore;
class ApiClient;
class QWidget;
class ReaderPane;
class ThreadPanel;
struct ApiViewer;

/// Puts one open paper's notes on it: marks on the pages, the Threads
/// drawer, and who else in the group is reading it.
class AnnotationLayer : public QObject
{
    Q_OBJECT

public:
    AnnotationLayer(ReaderPane* pane, AnnotationStore* store, ApiClient* api, const QString& fileUuid);

    QString      fileUuid() const { return m_uuid; }
    ThreadPanel* panel() const { return m_panel; }

private:
    using Placement = std::optional<QPair<int, QList<QPolygonF>>>;

    void refresh();
    void add(Annotation annotation);
    void activate(const QString& id, bool reveal);
    void step(int delta);
    void commentOnSelection();
    void removeMark(const QString& id);
    void showMarkMenu(const QString& id, QPoint globalPos);
    void undo(bool redo);
    void updateStatus();
    void showViewers(int groupId, int fileId, const QList<ApiViewer>& viewers);
    Placement relocate(const Annotation& stale);

    ReaderPane*      m_pane;
    AnnotationStore* m_store;
    ApiClient*       m_api;
    QString          m_uuid;
    ThreadPanel*     m_panel;
    QWidget*         m_avatars;
    QHash<QString, Placement> m_relocated;
    bool m_touched = false;
};
