#pragma once
#include <QHash>
#include <QPolygonF>
#include <QWidget>

#include "models/annotation.h"

class AnnotationStore;
class QComboBox;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

/// The Threads drawer: every comment on the open paper, with its replies.
class ThreadPanel : public QWidget
{
    Q_OBJECT

public:
    struct Anchor
    {
        int              page = -1;   ///< -1: the whole paper
        QString          kind = QStringLiteral("note");
        QList<QPolygonF> shapes;
        QString          quote;
    };

    explicit ThreadPanel(AnnotationStore* store, QWidget* parent = nullptr);

    void setRows(const QList<Annotation>& rows);
    void focusThread(const QString& id);
    void openComposer(const Anchor& anchor);
    /// Whether a thread root is shown under the current filters.
    bool passes(const Annotation& root) const;
    /// Anchored, visible thread roots in reading order.
    QStringList threadOrder() const { return m_order; }
    QString focusedThread() const { return m_focused; }

signals:
    void threadActivated(const QString& id);
    void composed(const ThreadPanel::Anchor& anchor, const QString& body);
    void replied(const QString& rootId, const QString& body);
    void filtersChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();
    QWidget* buildCard(const Annotation& root, const QList<Annotation>& replies);
    QWidget* buildEntry(const Annotation& entry, bool isRoot, QWidget* parent);
    void closeComposer();
    void postComposer();
    void updateAuthorFilter();

    AnnotationStore*  m_store;
    QList<Annotation> m_rows;
    QStringList       m_order;
    QString           m_focused;
    QString           m_editing;
    QHash<QString, QString> m_drafts;

    QComboBox*      m_filter = nullptr;
    QToolButton*    m_resolvedToggle = nullptr;
    QFrame*         m_composer = nullptr;
    QLabel*         m_composerQuote = nullptr;
    QPlainTextEdit* m_composerEdit = nullptr;
    Anchor          m_composerAnchor;
    QScrollArea*    m_scroll = nullptr;
    QWidget*        m_list = nullptr;
    QVBoxLayout*    m_listLayout = nullptr;
    QHash<QString, QWidget*> m_cards;
};
