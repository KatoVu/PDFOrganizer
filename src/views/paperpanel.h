#pragma once
#include <QWidget>

#include "api/apitypes.h"

class AnnotationStore;
class ApiClient;
class DatabaseManager;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;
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
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void load();
    void lookUp();
    void display(const ApiPaper& paper);
    void notFound();
    void refreshState();
    void editDetails();
    void copyBibTeX(QPushButton* copied);
    void cite();
    void buildCiteCard();
    void closeCite();
    void flash(QPushButton* button, const QString& text);
    void refreshSummary();
    void addToSummary();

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
    QVBoxLayout* m_summary = nullptr;
    QLabel*      m_summaryEmpty = nullptr;
    QPlainTextEdit* m_summaryEdit = nullptr;
    QPushButton* m_summaryAdd = nullptr;
    QPushButton* m_copyReference = nullptr;
    QPushButton* m_copyBibTeX = nullptr;
    QPushButton* m_edit = nullptr;
    QPushButton* m_lookUp = nullptr;
    QFrame*      m_cite = nullptr;
    QLabel*      m_citeText = nullptr;
    QLabel*      m_citeHint = nullptr;
    QPushButton* m_citeDetails = nullptr;
    QPushButton* m_citeBibTeX = nullptr;
};
