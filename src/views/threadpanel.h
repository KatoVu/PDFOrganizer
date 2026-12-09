#pragma once
#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QPolygonF>
#include <QWidget>
#include <functional>

#include "models/annotation.h"

class AnnotationStore;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

/// Another paper of the group, as an @mention in a comment names it.
struct PaperRef
{
    QString title;
    QString slug;
    QString path;
};

/// Comments on the open paper with their replies: every thread in the
/// sidebar, or one thread at a time in the card beside a mark.
class ThreadPanel : public QWidget
{
    Q_OBJECT

public:
    enum class Mode { List, Single };

    struct Anchor
    {
        int              page = -1;   ///< -1: the whole paper
        QString          kind = QStringLiteral("note");
        QList<QPolygonF> shapes;
        QString          quote;
    };

    explicit ThreadPanel(AnnotationStore* store, Mode mode = Mode::List, QWidget* parent = nullptr);

    void setRows(const QList<Annotation>& rows);
    /// Show @p id; with @p reply, put the cursor in its reply box.
    void focusThread(const QString& id, bool reply = false);
    void openComposer(const Anchor& anchor);
    bool composing() const;
    /// Whether a thread root is shown under the current filters.
    bool passes(const Annotation& root) const;
    /// Anchored, visible thread roots in reading order.
    QStringList threadOrder() const { return m_order; }
    QString focusedThread() const { return m_focused; }
    /// The papers an @mention can name.
    void setPapers(std::function<QList<PaperRef>()> papers);
    /// Draws the part of a page an area comment is about: page, box as page fractions, width in pixels.
    void setAreaRenderer(std::function<QImage(int, const QRectF&, int)> render) { m_renderArea = std::move(render); }
    /// Height that shows everything without scrolling, for the card beside a mark.
    int contentHeight(int width) const;

signals:
    void threadActivated(const QString& id);
    void composed(const ThreadPanel::Anchor& anchor, const QString& body);
    void replied(const QString& rootId, const QString& body);
    void filtersChanged();
    void paperRequested(const QString& path);
    /// The single-thread card has nothing left to show.
    void closeRequested();
    void contentChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();
    QWidget* buildCard(const Annotation& root, const QList<Annotation>& replies);
    QWidget* buildEntry(const Annotation& entry, bool isRoot, QWidget* parent);
    QPlainTextEdit* editor(const QString& draftKey, const QString& placeholder, QWidget* parent);
    void closeComposer();
    void postComposer();
    void updateAuthorFilter();
    void refreshPapers();
    bool matchesSearch(const Annotation& root) const;

    AnnotationStore*  m_store;
    Mode              m_mode;
    QList<Annotation> m_rows;
    QStringList       m_order;
    QString           m_focused;
    QString           m_editing;
    bool              m_focusReply = false;
    QHash<QString, QString> m_drafts;
    std::function<QList<PaperRef>()> m_paperSource;
    std::function<QImage(int, const QRectF&, int)> m_renderArea;
    QPixmap areaPixmap(int page, const QRectF& box) const;
    QList<PaperRef>         m_papers;
    QHash<QString, QString> m_pathsBySlug;

    QWidget*        m_bar = nullptr;
    QLineEdit*      m_search = nullptr;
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
