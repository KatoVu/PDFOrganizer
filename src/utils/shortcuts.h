#pragma once
#include <QHash>
#include <QKeySequence>
#include <QObject>
#include <functional>

class QAction;
class QShortcut;
class QWidget;

/// Every key the user can rebind: its default, what it is now, and the
/// tooltips and shortcuts that follow it when Settings changes it.
class Shortcuts : public QObject
{
    Q_OBJECT

public:
    struct Entry
    {
        QString      id;
        QString      section;
        QString      label;
        QKeySequence fallback;
    };

    static Shortcuts* instance();
    static const QList<Entry>& entries();
    static QKeySequence key(const QString& id);
    static QKeySequence defaultKey(const QString& id);
    static QString      label(const QString& id);
    /// Store a whole mapping at once. Keys equal to their default are forgotten.
    static void apply(const QHash<QString, QKeySequence>& keys);
    /// Ids in @p keys that share a key with another id of the same window.
    static QStringList conflicts(const QHash<QString, QKeySequence>& keys);

    static QString tipText(const QString& label, const QKeySequence& key);
    /// Give @p widget a tooltip naming its key, kept current.
    static void tip(QWidget* widget, const QString& label, const QString& id);
    /// Give @p action its key and a tooltip naming it, kept current.
    static void attach(QAction* action, const QString& id, const QString& label = {});
    static QShortcut* bind(QWidget* owner, const QString& id, std::function<void()> handler,
                           Qt::ShortcutContext context = Qt::WidgetWithChildrenShortcut);

signals:
    void changed();
};
