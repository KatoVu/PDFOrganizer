#pragma once
#include <QWidget>

#include "api/apitypes.h"

class AnnotationStore;
class ApiClient;
class DatabaseManager;
class QLabel;
class QPushButton;
class ReaderPane;

/// The Paper drawer: what the open file is, as the group knows it, and ways
/// to cite it.
class PaperPanel : public QWidget
{
    Q_OBJECT

public:
    PaperPanel(ReaderPane* pane, AnnotationStore* store, ApiClient* api, DatabaseManager* db,
               const QString& fileUuid);

    /// "Surname et al., 2017" for this paper, or the file's title.
    QString shortCitation() const;
    /// A one-line reference: authors (year). Title. Venue. DOI.
    QString reference() const;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void load();
    void lookUp();
    void display(const ApiPaper& paper);
    void notFound();
    void refreshState();
    void editDetails();
    void copyBibTeX();
    void cite();
    void flash(QPushButton* button, const QString& text);

    ReaderPane*      m_pane;
    AnnotationStore* m_store;
    ApiClient*       m_api;
    DatabaseManager* m_db;
    QString          m_uuid;
    ApiPaper         m_paper;
    bool             m_loaded = false;
    bool             m_busy = false;
    QString          m_status;

    QLabel*      m_notice = nullptr;
    QLabel*      m_title = nullptr;
    QLabel*      m_authors = nullptr;
    QLabel*      m_where = nullptr;
    QLabel*      m_links = nullptr;
    QLabel*      m_abstractHeading = nullptr;
    QLabel*      m_abstract = nullptr;
    QLabel*      m_source = nullptr;
    QPushButton* m_copyReference = nullptr;
    QPushButton* m_copyBibTeX = nullptr;
    QPushButton* m_edit = nullptr;
    QPushButton* m_lookUp = nullptr;
};
