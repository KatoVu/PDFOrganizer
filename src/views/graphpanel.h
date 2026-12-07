#pragma once
#include <QWidget>

#include "api/apitypes.h"

class AnnotationStore;
class ApiClient;
class DatabaseManager;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QPushButton;
class QVBoxLayout;
class ReaderPane;

/// The Graph drawer: the papers this one cites and the papers citing it,
/// placed by year and by how often each is cited, with the group's own
/// papers marked.
class GraphPanel : public QWidget
{
    Q_OBJECT

public:
    GraphPanel(ReaderPane* pane, AnnotationStore* store, ApiClient* api, DatabaseManager* db,
               const QString& fileUuid);

protected:
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum Side { Center, Reference, Citer };

    void load();
    void loadMissing();
    void plot(const ApiGraph& graph);
    void layoutPlot();
    void select(int index);
    void open(const ApiGraphNode& node);
    void setNotice(const QString& text);

    ReaderPane*      m_pane;
    AnnotationStore* m_store;
    ApiClient*       m_api;
    DatabaseManager* m_db;
    QString          m_uuid;
    bool             m_loaded = false;
    bool             m_loading = false;

    struct Plotted
    {
        ApiGraphNode node;
        Side         side;
    };
    QList<Plotted> m_nodes;
    int            m_selected = -1;

    QLabel*         m_notice = nullptr;
    QLabel*         m_summary = nullptr;
    QGraphicsView*  m_view = nullptr;
    QGraphicsScene* m_scene = nullptr;
    QLabel*         m_legend = nullptr;
    QWidget*        m_card = nullptr;
    QLabel*         m_cardTitle = nullptr;
    QLabel*         m_cardMeta = nullptr;
    QPushButton*    m_cardOpen = nullptr;
    QPushButton*    m_cardOnline = nullptr;
    QWidget*        m_missing = nullptr;
    QLabel*         m_missingMeta = nullptr;
    QVBoxLayout*    m_missingList = nullptr;
};
