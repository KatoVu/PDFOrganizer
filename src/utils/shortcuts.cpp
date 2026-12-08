#include "shortcuts.h"

#include <QAction>
#include <QSettings>
#include <QShortcut>
#include <QWidget>

namespace {

const QString kGroup = QStringLiteral("shortcuts/");

QKeySequence standard(QKeySequence::StandardKey key, const QString& fallback)
{
    const QKeySequence sequence(key);
    return sequence.isEmpty() ? QKeySequence(fallback) : sequence;
}

QString scope(const QString& id)
{
    return id.section(QLatin1Char('.'), 0, 0) == QLatin1String("library") ? QStringLiteral("library")
                                                                         : QStringLiteral("reader");
}

}

Shortcuts* Shortcuts::instance()
{
    static auto* shortcuts = new Shortcuts;
    return shortcuts;
}

const QList<Shortcuts::Entry>& Shortcuts::entries()
{
    static const QList<Entry> list = [] {
        const QString library = tr("Library");
        const QString reading = tr("Reading");
        const QString tools = tr("Tools");
        const QString marks = tr("Marks and comments");
        return QList<Entry>{
            {QStringLiteral("library.openPdf"), library, tr("Open a PDF"), QKeySequence(QStringLiteral("Ctrl+Shift+P"))},
            {QStringLiteral("library.addFolder"), library, tr("Add a folder"), QKeySequence(QStringLiteral("Ctrl+O"))},
            {QStringLiteral("library.join"), library, tr("Join with a share code"), QKeySequence(QStringLiteral("Ctrl+Shift+O"))},
            {QStringLiteral("library.find"), library, tr("Search the library"), standard(QKeySequence::Find, QStringLiteral("Ctrl+F"))},
            {QStringLiteral("library.list"), library, tr("List view"), QKeySequence(QStringLiteral("Ctrl+1"))},
            {QStringLiteral("library.grid"), library, tr("Covers view"), QKeySequence(QStringLiteral("Ctrl+2"))},
            {QStringLiteral("library.sidebar"), library, tr("Show or hide the sidebar"), QKeySequence(QStringLiteral("F9"))},
            {QStringLiteral("library.details"), library, tr("Show or hide details"), QKeySequence(QStringLiteral("Ctrl+I"))},
            {QStringLiteral("library.settings"), library, tr("Settings"), standard(QKeySequence::Preferences, QStringLiteral("Ctrl+,"))},

            {QStringLiteral("reader.open"), reading, tr("Open a PDF"), standard(QKeySequence::Open, QStringLiteral("Ctrl+O"))},
            {QStringLiteral("reader.closeTab"), reading, tr("Close the paper"), QKeySequence(QStringLiteral("Ctrl+W"))},
            {QStringLiteral("reader.find"), reading, tr("Find in paper"), QKeySequence(Qt::Key_Slash)},
            {QStringLiteral("reader.zoomIn"), reading, tr("Zoom in"), standard(QKeySequence::ZoomIn, QStringLiteral("Ctrl++"))},
            {QStringLiteral("reader.zoomOut"), reading, tr("Zoom out"), standard(QKeySequence::ZoomOut, QStringLiteral("Ctrl+-"))},
            {QStringLiteral("reader.fitWidth"), reading, tr("Fit to width"), QKeySequence(Qt::CTRL | Qt::Key_0)},
            {QStringLiteral("reader.outline"), reading, tr("Contents and pages"), QKeySequence(Qt::Key_BracketLeft)},
            {QStringLiteral("reader.comments"), reading, tr("Comments"), QKeySequence(Qt::Key_BracketRight)},
            {QStringLiteral("reader.ask"), reading, tr("Ask AI"), QKeySequence(Qt::Key_A)},
            {QStringLiteral("reader.paper"), reading, tr("Paper details"), QKeySequence(Qt::Key_I)},
            {QStringLiteral("reader.citations"), reading, tr("Citations"), QKeySequence(Qt::Key_G)},
            {QStringLiteral("reader.bookmark"), reading, tr("Bookmark this page"), QKeySequence(QStringLiteral("Ctrl+B"))},
            {QStringLiteral("reader.focus"), reading, tr("Focus mode"), QKeySequence(Qt::Key_F)},
            {QStringLiteral("reader.fullScreen"), reading, tr("Full screen"), standard(QKeySequence::FullScreen, QStringLiteral("F11"))},
            {QStringLiteral("reader.help"), reading, tr("Keyboard shortcuts"), QKeySequence(Qt::Key_Question)},

            {QStringLiteral("tool.select"), tools, tr("Select text"), QKeySequence(Qt::Key_V)},
            {QStringLiteral("tool.highlight"), tools, tr("Highlight"), QKeySequence(Qt::Key_H)},
            {QStringLiteral("tool.underline"), tools, tr("Underline"), QKeySequence(Qt::Key_U)},
            {QStringLiteral("tool.note"), tools, tr("Pin a note"), QKeySequence(Qt::Key_N)},
            {QStringLiteral("tool.area"), tools, tr("Comment on an area"), QKeySequence(Qt::Key_R)},
            {QStringLiteral("tool.pen"), tools, tr("Draw"), QKeySequence(Qt::Key_P)},
            {QStringLiteral("tool.eraser"), tools, tr("Erase"), QKeySequence(Qt::Key_E)},
            {QStringLiteral("color.1"), tools, tr("Mark in yellow"), QKeySequence(Qt::Key_1)},
            {QStringLiteral("color.2"), tools, tr("Mark in red"), QKeySequence(Qt::Key_2)},
            {QStringLiteral("color.3"), tools, tr("Mark in green"), QKeySequence(Qt::Key_3)},
            {QStringLiteral("color.4"), tools, tr("Mark in blue"), QKeySequence(Qt::Key_4)},
            {QStringLiteral("color.5"), tools, tr("Mark in purple"), QKeySequence(Qt::Key_5)},

            {QStringLiteral("mark.comment"), marks, tr("Comment on the selection"), QKeySequence(Qt::Key_C)},
            {QStringLiteral("mark.next"), marks, tr("Next comment"), QKeySequence(Qt::Key_J)},
            {QStringLiteral("mark.previous"), marks, tr("Previous comment"), QKeySequence(Qt::Key_K)},
            {QStringLiteral("mark.delete"), marks, tr("Delete the selected mark"), QKeySequence(QKeySequence::Delete)},
            {QStringLiteral("edit.undo"), marks, tr("Undo"), standard(QKeySequence::Undo, QStringLiteral("Ctrl+Z"))},
            {QStringLiteral("edit.redo"), marks, tr("Redo"), QKeySequence(QStringLiteral("Ctrl+Shift+Z"))},
        };
    }();
    return list;
}

QKeySequence Shortcuts::defaultKey(const QString& id)
{
    for (const Entry& entry : entries()) {
        if (entry.id == id)
            return entry.fallback;
    }
    return {};
}

QString Shortcuts::label(const QString& id)
{
    for (const Entry& entry : entries()) {
        if (entry.id == id)
            return entry.label;
    }
    return id;
}

QKeySequence Shortcuts::key(const QString& id)
{
    const QSettings settings;
    if (settings.contains(kGroup + id))
        return QKeySequence(settings.value(kGroup + id).toString(), QKeySequence::PortableText);
    return defaultKey(id);
}

void Shortcuts::apply(const QHash<QString, QKeySequence>& keys)
{
    QSettings settings;
    for (auto it = keys.cbegin(); it != keys.cend(); ++it) {
        if (it.value() == defaultKey(it.key()))
            settings.remove(kGroup + it.key());
        else
            settings.setValue(kGroup + it.key(), it.value().toString(QKeySequence::PortableText));
    }
    emit instance()->changed();
}

QStringList Shortcuts::conflicts(const QHash<QString, QKeySequence>& keys)
{
    QHash<QString, QStringList> byKey;
    for (const Entry& entry : entries()) {
        const QKeySequence sequence = keys.value(entry.id, key(entry.id));
        if (!sequence.isEmpty())
            byKey[scope(entry.id) + sequence.toString(QKeySequence::PortableText)] << entry.id;
    }
    QStringList clashing;
    for (const QStringList& ids : std::as_const(byKey)) {
        if (ids.size() > 1)
            clashing << ids;
    }
    return clashing;
}

QString Shortcuts::tipText(const QString& label, const QKeySequence& key)
{
    if (key.isEmpty())
        return label;
    return QStringLiteral("<p style='white-space:pre'>%1&nbsp;&nbsp;&nbsp;<span style='color:#8f939b'>%2</span></p>")
        .arg(label.toHtmlEscaped(), key.toString(QKeySequence::NativeText).toHtmlEscaped());
}

void Shortcuts::tip(QWidget* widget, const QString& label, const QString& id)
{
    const auto update = [widget, label, id] { widget->setToolTip(tipText(label, key(id))); };
    update();
    connect(instance(), &Shortcuts::changed, widget, update);
}

void Shortcuts::attach(QAction* action, const QString& id, const QString& label)
{
    const QString name = label.isEmpty() ? action->text().remove(QLatin1Char('&')).remove(QChar(0x2026)) : label;
    const auto update = [action, name, id] {
        action->setShortcut(key(id));
        action->setToolTip(tipText(name, key(id)));
    };
    update();
    connect(instance(), &Shortcuts::changed, action, update);
}

QShortcut* Shortcuts::bind(QWidget* owner, const QString& id, std::function<void()> handler,
                           Qt::ShortcutContext context)
{
    auto* shortcut = new QShortcut(key(id), owner);
    shortcut->setContext(context);
    connect(shortcut, &QShortcut::activated, owner, std::move(handler));
    connect(instance(), &Shortcuts::changed, shortcut, [shortcut, id] { shortcut->setKey(key(id)); });
    return shortcut;
}
