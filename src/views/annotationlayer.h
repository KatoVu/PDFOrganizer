#pragma once
#include <QHash>
#include <QObject>
#include <QPointer>
#include <functional>
#include <optional>

#include "models/annotation.h"
#include "views/threadpanel.h"

class AnnotationStore;
class ApiClient;
class QWidget;
class ReaderPane;
class QFrame;
class QLabel;
struct ApiViewer;

/// Puts one open paper's notes on it: marks on the pages, a card beside a
/// mark for its thread, the Comments sidebar, and who else is reading it.
class AnnotationLayer : public QObject
{
    Q_OBJECT

public:
    AnnotationLayer(ReaderPane* pane, AnnotationStore* store, ApiClient* api, const QString& fileUuid);

    QString      fileUuid() const { return m_uuid; }
    ThreadPanel* panel() const { return m_panel; }
    /// The papers an @mention in a comment can name.
    void setPapers(std::function<QList<PaperRef>()> papers);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    using Placement = std::optional<QPair<int, QList<QPolygonF>>>;

    void refresh();
    void add(Annotation annotation);
    /// Focus a mark; its thread opens beside it unless the sidebar is showing it.
    void activate(const QString& id, bool reveal, bool open);
    void openCard(const QString& id, const ThreadPanel::Anchor& anchor = {});
    void closeCard();
    void placeCard();
    void buildCard();
    bool hasThread(const QString& id) const;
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
    QPointer<QWidget> m_viewport;
    QPointer<QWidget> m_host;
    QFrame*          m_card = nullptr;
    QLabel*          m_cardTitle = nullptr;
    QWidget*         m_cardHeader = nullptr;
    ThreadPanel*     m_cardPanel = nullptr;
    bool             m_cardOpen = false;
    QString          m_cardMark;
    ThreadPanel::Anchor m_cardAnchor;
    /// Dragged by its header: it stays where it was put until it closes.
    bool             m_cardMoved = false;
    QPoint           m_cardGrab;
    QHash<QString, Placement> m_relocated;
    bool m_touched = false;
};
