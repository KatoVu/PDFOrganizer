/**
 * Checks that removing a watched folder is reversible: its files, tags, file
 * identities and group links all come back when the folder is added again.
 *
 *   cmake -S . -B build -DBUILD_DB_TEST=ON
 *   cmake --build build --target database_test && ./build/database_test
 */

#include "database/databasemanager.h"
#include "models/pdfmodel.h"
#include "utils/paperids.h"
#include "utils/searchfilterproxy.h"
#include "api/aiclient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "utils/mentions.h"
#include "utils/imagestore.h"
#include <QDir>
#include <QFile>
#include <QImage>
#include <QStandardPaths>
#include <QTextCursor>
#include <QTextImageFormat>
#include "utils/richtext.h"
#include "utils/shortcuts.h"

#include <QFont>
#include <QGuiApplication>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTextStream>

static int g_failures = 0;
static QTextStream out(stdout);

static void check(bool condition, const QString& what)
{
    out << (condition ? "  ok    " : "  FAIL  ") << what << Qt::endl;
    if (!condition)
        ++g_failures;
}

int main(int argc, char** argv)
{
    // Standard key bindings come from the platform theme, so the shortcut checks need a GUI app.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("PDFOrganizerTest"));
    DatabaseManager db;
    if (!db.open(dir.filePath(QStringLiteral("test.db")))) {
        out << "cannot open database" << Qt::endl;
        return 1;
    }

    const QString root = QStringLiteral("/papers");
    const QString sub  = QStringLiteral("/papers/2024");
    const QString path = QStringLiteral("/papers/2024/a.pdf");

    db.saveFolder(root);
    PdfFile file;
    file.filePath   = path;
    file.folderPath = sub;
    file.fileName   = QStringLiteral("a.pdf");
    file.tags       = {QStringLiteral("ml")};
    db.saveTag(QStringLiteral("ml"));
    db.saveFile(file);
    const QString uuid = db.ensureFileUuid(path);
    db.storeFolderGroup(sub, 7, QStringLiteral("papers/2024"));

    // ── Remove ────────────────────────────────────────────────────────────────
    db.deleteFile(path, /*keepIdentity=*/true);
    db.markFolderRemoved(root);

    check(db.loadFolders().isEmpty(), "a removed folder is no longer watched");
    check(db.loadAllFiles().isEmpty(), "its files are hidden");
    check(db.mappedFolders().isEmpty(), "its groups are not synced");
    check(db.folderForGroup(7).isEmpty(), "its group has no local folder");
    check(db.fileUuid(path) == uuid, "file identity is kept");

    // ── Add it again: the rescan finds the same file with no tags in hand ────
    db.saveFolder(root);
    PdfFile again;
    again.filePath   = path;
    again.folderPath = sub;
    again.fileName   = QStringLiteral("a.pdf");
    again.id         = db.fileId(path);
    again.tags       = db.getFileTags(again.id);
    db.saveFile(again);

    check(db.loadFolders() == QStringList{root}, "the folder is watched again");
    const QList<PdfFile> files = db.loadAllFiles();
    check(files.size() == 1, "its file is back");
    check(!files.isEmpty() && files.first().tags == QStringList{QStringLiteral("ml")},
          "with its tags");
    check(db.folderForGroup(7) == sub, "and its group link");
    check(db.fileUuid(path) == uuid, "and its identity");

    // ── Reader position ───────────────────────────────────────────────────────
    check(db.readingPosition(path).page == 0 && db.readingPosition(path).zoom == 0,
          "a file opens at page 1, fit to width");
    db.saveReadingPosition(path, {12, 1.5});
    check(db.readingPosition(path).page == 12 && db.readingPosition(path).zoom == 1.5,
          "the reader position is kept");
    const QString loose = QStringLiteral("/downloads/loose.pdf");
    check(!db.readingPosition(loose).saved, "a PDF never opened has no saved position");
    db.saveReadingPosition(loose, {3, 0});
    check(db.readingPosition(loose).saved && db.readingPosition(loose).page == 3,
          "a PDF outside the library keeps its position too");
    db.saveBookmark(loose, {7, QStringLiteral("Results")});
    db.saveBookmark(loose, {2, QStringLiteral("Page 3")});
    db.saveBookmark(loose, {7, QStringLiteral("Main results")});
    const QList<DatabaseManager::Bookmark> marks = db.bookmarks(loose);
    check(marks.size() == 2 && marks[0].page == 2 && marks[1].title == QStringLiteral("Main results"),
          "bookmarks come back in page order, and a page is bookmarked once");
    db.removeBookmark(loose, 2);
    check(db.bookmarks(loose).size() == 1, "a bookmark can be removed");

    // ── Annotations ──────────────────────────────────────────────────────────
    Annotation mark;
    mark.clientId = QStringLiteral("local-1");
    mark.fileUuid = uuid;
    mark.kind = QStringLiteral("highlight");
    mark.page = 3;
    mark.geometry = {QPolygonF(QRectF(0.1, 0.2, 0.3, 0.02))};
    mark.quote = QStringLiteral("sparse attention");
    mark.createdAt = mark.updatedAt = QDateTime::currentDateTimeUtc();
    db.saveAnnotation(mark);
    const Annotation loaded = db.annotation(QStringLiteral("local-1"));
    check(loaded.page == 3 && loaded.geometry.size() == 1
              && qAbs(loaded.geometry.first().boundingRect().width() - 0.3) < 1e-9,
          "a mark keeps its page and shape");
    check(loaded.sync == Annotation::Sync::Create, "a new mark waits to be sent");
    check(db.getFilesWithPendingNotes() == QList<int>{db.fileId(path)}, "its file has something to send");

    Annotation reply;
    reply.clientId = QStringLiteral("local-2");
    reply.fileUuid = uuid;
    reply.parentClientId = mark.clientId;
    reply.body = QStringLiteral("why?");
    reply.createdAt = reply.updatedAt = mark.createdAt.addSecs(1);
    db.saveAnnotation(reply);

    Annotation theirs = mark;
    theirs.clientId = QStringLiteral("srv-9");
    theirs.serverId = 9;
    theirs.sync = Annotation::Sync::Synced;
    theirs.createdAt = theirs.updatedAt = mark.createdAt.addSecs(2);
    db.saveAnnotation(theirs);
    check(db.annotationsForFile(uuid).size() == 3, "all of a file's notes come back");
    check(db.annotationIdForServer(9) == QStringLiteral("srv-9"), "a server row is found by its id");

    db.setAnnotationCursor(7, 41, 1234);
    check(db.annotationCursor(7, 41) == 1234, "the sync cursor is kept");

    db.clearRemoteCache();
    check(db.annotation(QStringLiteral("srv-9")).clientId.isEmpty(), "signing out forgets the server's notes");
    check(db.annotation(QStringLiteral("local-1")).isValid(), "but keeps what was never sent");
    check(db.annotationCursor(7, 41) == 0, "and starts the cursor over");

    db.removeAnnotation(QStringLiteral("local-1"));
    check(db.annotationsForFile(uuid).isEmpty(), "removing a thread takes its replies");

    // ── Library text ─────────────────────────────────────────────────────────
    check(db.hasFullTextIndex(), "SQLite has FTS5");
    db.storePageText(QStringLiteral("h1"), {QStringLiteral("Sparse attention for long documents"),
                                            QStringLiteral("We evaluate on arXiv papers. Résumé of results.")});
    db.setTextHash(path, QStringLiteral("h1"), QStringLiteral("10:1"));
    check(db.isTextIndexed(QStringLiteral("h1")), "a file's text is indexed by content");
    check(db.textHash(path).second == QStringLiteral("10:1"), "with the stamp it was read at");
    check(db.pathsMatchingText(QStringLiteral("sparse attention")) == QStringList{path}, "words on a page find the file");
    check(db.pathsMatchingText(QStringLiteral("atten")) == QStringList{path}, "a word prefix finds it");
    check(db.pathsMatchingText(QStringLiteral("resume")) == QStringList{path}, "accents do not matter");
    check(db.pathsMatchingText(QStringLiteral("sparse arxiv")).isEmpty(), "words must share a page");
    check(db.pathsMatchingText(QStringLiteral("\"unbalanced")).isEmpty(), "a stray quote is harmless");
    check(db.pageText(QStringLiteral("h1")).size() == 2
              && db.pageText(QStringLiteral("h1")).at(1).startsWith(QStringLiteral("We evaluate")),
          "a file's indexed text reads back page by page");

    // ── Paper details ────────────────────────────────────────────────────────
    db.setPaperCache(uuid, {{QStringLiteral("title"), QStringLiteral("Attention")}});
    check(db.paperCache(uuid).value(QStringLiteral("title")).toString() == QStringLiteral("Attention"),
          "a paper's details are kept for offline use");
    check(db.paperCache(QStringLiteral("nobody")).isEmpty(), "an unknown file has no details");

    const PaperIds printed = findPaperIds(QStringLiteral(
        "Published in Nature. doi: 10.1038/s41586-021-03819-2. Preprint arXiv:2107.01234v2 [cs.LG]"));
    check(printed.doi == QStringLiteral("10.1038/s41586-021-03819-2"), "a printed DOI is found without its trailing dot");
    check(printed.arxivId == QStringLiteral("2107.01234"), "an arXiv id is found without its version");
    check(findPaperIds(QStringLiteral("DOI: 10.48550/arXiv.1706.03762")).arxivId == QStringLiteral("1706.03762"),
          "an arXiv DOI also gives the arXiv id");
    check(findPaperIds(QStringLiteral("Available at https://doi.org/10.1145/3442188.3445922.")).doi
              == QStringLiteral("10.1145/3442188.3445922"),
          "a DOI printed as a link is found");
    check(findPaperIds(QStringLiteral("Version 10.2 of the tool, see figure 3.")).isEmpty(),
          "numbers that only look a little like ids are ignored");

    // ── AI conversation, local only ──────────────────────────────────────────
    db.addAiLine(uuid, {QStringLiteral("summary"), QStringLiteral("model"), QStringLiteral("Gist."), {}});
    db.addAiLine(uuid, {QStringLiteral("chat"), QStringLiteral("user"), QStringLiteral("Why?"), {}});
    db.addAiLine(uuid, {QStringLiteral("chat"), QStringLiteral("model"), QStringLiteral("Because."), {}});
    check(db.aiLines(uuid).size() == 3 && db.aiLines(uuid).at(1).text == QStringLiteral("Why?"),
          "a conversation is kept in order");
    db.clearAiLines(uuid, QStringLiteral("chat"));
    check(db.aiLines(uuid).size() == 1 && db.aiLines(uuid).first().kind == QStringLiteral("summary"),
          "clearing the questions keeps the summary");

    db.storePageText(QStringLiteral("orphan"), {QStringLiteral("nothing points here")});
    db.pruneText();
    check(!db.isTextIndexed(QStringLiteral("orphan")) && db.isTextIndexed(QStringLiteral("h1")),
          "text no file points at is dropped");

    // ── A file deleted from disk still forgets its identity ──────────────────
    db.deleteFile(path);
    check(db.fileUuid(path).isEmpty(), "a deleted file forgets its identity");

    // ── Notes queued by an older version move into annotations ───────────────
    {
        const QString legacyPath = dir.filePath(QStringLiteral("legacy.db"));
        {
            QSqlDatabase legacy = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("legacy"));
            legacy.setDatabaseName(legacyPath);
            legacy.open();
            QSqlQuery q(legacy);
            q.exec(QStringLiteral("CREATE TABLE pdf_files (id INTEGER PRIMARY KEY AUTOINCREMENT, path TEXT NOT NULL UNIQUE, "
                                  "folder_path TEXT NOT NULL, file_name TEXT NOT NULL, file_size INTEGER NOT NULL DEFAULT 0, "
                                  "last_modified TEXT, last_opened TEXT, page_count INTEGER NOT NULL DEFAULT 0)"));
            q.exec(QStringLiteral("INSERT INTO pdf_files (path, folder_path, file_name) VALUES ('/x/b.pdf', '/x', 'b.pdf')"));
            q.exec(QStringLiteral("CREATE TABLE pending_notes (id INTEGER PRIMARY KEY AUTOINCREMENT, pdf_id INTEGER NOT NULL, body TEXT NOT NULL)"));
            q.exec(QStringLiteral("INSERT INTO pending_notes (pdf_id, body) VALUES (1, 'offline thought')"));
            legacy.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("legacy"));

        DatabaseManager upgraded;
        upgraded.open(legacyPath);
        const QList<Annotation> moved = upgraded.annotationsForFile(upgraded.fileUuid(QStringLiteral("/x/b.pdf")));
        check(moved.size() == 1 && moved.first().body == QStringLiteral("offline thought")
                  && moved.first().sync == Annotation::Sync::Create,
              "a note queued by an older version is kept and still waits to be sent");
    }

    // ── The library list sorts by each column's value and filters by collection ─
    {
        auto paper = [](const QString& name, qint64 size, int daysAgo) {
            PdfFile file;
            file.filePath = QStringLiteral("/lib/") + name;
            file.fileName = name;
            file.folderPath = QStringLiteral("/lib");
            file.fileSizeBytes = size;
            if (daysAgo >= 0)
                file.lastOpened = QDateTime::currentDateTime().addDays(-daysAgo);
            return file;
        };
        PdfModel model;
        model.resetFiles({paper(QStringLiteral("a.pdf"), 900, 40), paper(QStringLiteral("b.pdf"), 20, 1),
                          paper(QStringLiteral("c.pdf"), 300, -1)});
        SearchFilterProxy proxy;
        proxy.setSourceModel(&model);
        proxy.setSortRole(PdfModel::SortRole);
        auto names = [&] {
            QStringList list;
            for (int row = 0; row < proxy.rowCount(); ++row)
                list << proxy.index(row, 0).data(PdfModel::FileNameRole).toString();
            return list;
        };
        proxy.sort(PdfModel::ColLastOpened, Qt::DescendingOrder);
        check(names() == QStringList({"b.pdf", "a.pdf", "c.pdf"}), "papers sort by when they were opened");
        proxy.sort(PdfModel::ColSize, Qt::AscendingOrder);
        check(names() == QStringList({"b.pdf", "c.pdf", "a.pdf"}), "and by size as a number");
        proxy.setCollection(SearchFilterProxy::Collection::Recent);
        check(names() == QStringList({"b.pdf"}), "recently opened means the last 30 days");
        proxy.setCollection(SearchFilterProxy::Collection::Unread);
        check(names() == QStringList({"c.pdf"}), "unread means never opened");
        check(PdfModel::relativeDate({}) == QStringLiteral("—")
                  && PdfModel::relativeDate(QDateTime::currentDateTime().addDays(-1)) == QStringLiteral("Yesterday"),
              "opened dates read as relative days");
    }

    // ── Shortcuts ────────────────────────────────────────────────────────────
    {
        const auto keyOf = [](const char* id) { return Shortcuts::key(QString::fromLatin1(id)); };
        check(keyOf("tool.highlight") == QKeySequence(Qt::Key_H), "highlight starts on H");
        check(Shortcuts::conflicts({}).isEmpty(), "no two default keys clash in one window");
        const QStringList clash = Shortcuts::conflicts({{QStringLiteral("tool.pen"), QKeySequence(Qt::Key_H)}});
        check(clash.contains(QStringLiteral("tool.pen")) && clash.contains(QStringLiteral("tool.highlight")),
              "giving Draw the Highlight key is a clash");
        check(Shortcuts::conflicts({{QStringLiteral("library.list"), QKeySequence(Qt::Key_Slash)}}).isEmpty(),
              "the library and the reader may share a key");
        Shortcuts::apply({{QStringLiteral("tool.pen"), QKeySequence(Qt::Key_D)}});
        check(keyOf("tool.pen") == QKeySequence(Qt::Key_D), "a changed key is kept");
        Shortcuts::apply({{QStringLiteral("tool.pen"), QKeySequence(Qt::Key_P)}});
        check(!QSettings().contains(QStringLiteral("shortcuts/tool.pen")), "a key set back to its default is forgotten");
        Shortcuts::apply({{QStringLiteral("tool.pen"), QKeySequence()}});
        check(keyOf("tool.pen").isEmpty(), "an action can have no key");
    }

    // ── @mentions in comments ──────────────────────────────────────────────
    {
        check(Mentions::slugFor(QStringLiteral("Attention Is All You Need.pdf")) == QLatin1String("Attention-Is-All-You-Need"),
              "a paper's slug is its file name with dashes for spaces");
        check(Mentions::slugFor(QStringLiteral(" BERT: pre-training (2019).PDF")) == QLatin1String("BERT-pre-training-2019"),
              "punctuation in a file name collapses to one dash");
        const QHash<QString, QString> papers{{QStringLiteral("attention-is-all-you-need"), QStringLiteral("/p/a b.pdf")}};
        const RichText::Split mentions = RichText::split(QStringLiteral("See @Attention-Is-All-You-Need. And @nobody, a@b"), papers);
        check(mentions.markdown.contains(QLatin1String("[@Attention-Is-All-You-Need](paper:%2Fp%2Fa%20b.pdf). And")),
              "a known paper becomes a link to its file, and the full stop after it stays text");
        check(mentions.markdown.contains(QLatin1String("@nobody, a@b")), "an unknown name or an e-mail address stays text");
    }

    // ── Markdown and math in comments and answers ──────────────────────────
    {
        const RichText::Split s = RichText::split(QStringLiteral(
            "Cost $5 and $10, but $x^2$ and \\(y\\).\n$$\\sum_i a_i$$\n`$not$` \\$x\\$\n```\n$code$\n```\nend\n\\[z\\]"));
        check(s.math == QStringList({QStringLiteral("x^2"), QStringLiteral("y"), QStringLiteral("\\sum_i a_i"), QStringLiteral("z")}),
              "inline and display math is found, money and code are not");
        check(s.display == QList<bool>({false, false, true, true}), "$$ and \\[ stand on their own lines");
        check(s.markdown.contains(QLatin1String("Cost $5 and $10")) && s.markdown.contains(QLatin1String("`$not$`"))
                  && s.markdown.contains(QLatin1String("\n$code$\n")) && s.markdown.contains(QLatin1String("\\$x\\$")),
              "dollars that are not math stay as written");
        check(s.markdown.contains(QLatin1String(".  \n")), "a single line break is kept");
        check(!RichText::split(QStringLiteral("a\nb"), {}, false).markdown.contains(QLatin1String("  \n")),
              "answers keep Markdown's own line breaks");

        qreal ascent = 0;
        const QImage drawn = RichText::math(QStringLiteral("\\frac{a}{b}"), false, 16, Qt::white, 1, &ascent);
        check(!drawn.isNull() && drawn.height() >= 16 && ascent > 0 && ascent < drawn.height(), "MicroTeX draws a fraction");
        check(RichText::math(QStringLiteral("\\frac{a"), false, 16, Qt::white, 1, &ascent).isNull(), "broken LaTeX draws nothing");

        QTextDocument doc;
        RichText::render(&doc, QStringLiteral("**bold** $x$ and $\\nope{$"), QFont(), Qt::white, 1);
        check(doc.toPlainText().startsWith(QLatin1String("bold ")) && doc.toPlainText().contains(QChar::ObjectReplacementCharacter),
              "Markdown is formatted and a formula becomes an image");

        QStandardPaths::setTestModeEnabled(true);
        const QString name = QString(64, QLatin1Char('a')) + QStringLiteral(".png");
        QDir().mkpath(ImageStore::dir());
        QImage wide(600, 200, QImage::Format_RGB32);
        wide.fill(Qt::red);
        wide.save(ImageStore::path(name));
        QTextDocument pictures;
        RichText::render(&pictures, QStringLiteral("See ![](image:%1) and ![](image:%2.png)").arg(name, QString(64, QLatin1Char('b'))),
                         QFont(), Qt::white, 1);
        QTextCursor at(&pictures);
        at.setPosition(pictures.toPlainText().indexOf(QChar::ObjectReplacementCharacter) + 1);
        const QTextImageFormat shown = at.charFormat().toImageFormat();
        check(shown.isValid() && qRound(shown.width()) == 260 && shown.anchorHref() == QStringLiteral("image:") + name,
              "an attached picture is drawn at most 260 wide and opens on click");
        check(pictures.toPlainText().contains(QLatin1String("[picture, downloading]")),
              "a picture not here yet says so");
        QFile::remove(ImageStore::path(name));
        QStandardPaths::setTestModeEnabled(false);
    }

    // ── Answers from the AI APIs ─────────────────────────────────────────────
    {
        const QString math = QStringLiteral("MRR = \U0001D446 x");
        check(AiClient::wellFormed(math) == math, "a whole math letter is kept");
        const QString cut = math.left(7);
        check(AiClient::wellFormed(cut) == QStringLiteral("MRR = ") + QChar(QChar::ReplacementCharacter),
              "half a math letter, cut at a length limit, is replaced");
    }
    {
        const auto parse = [](AiClient::Provider provider, const char* json, QString* error) {
            return AiClient::apiAnswer(provider, QJsonDocument::fromJson(json).object(), error);
        };
        QString error;
        check(parse(AiClient::Provider::Anthropic,
                    R"({"content":[{"type":"thinking","thinking":""},{"type":"text","text":"A $x^2$"}],"stop_reason":"end_turn"})",
                    &error) == QStringLiteral("A $x^2$") && error.isEmpty(),
              "Claude's text blocks are the answer");
        check(parse(AiClient::Provider::Anthropic, R"({"content":[],"stop_reason":"refusal"})", &error).isEmpty()
                  && !error.isEmpty(),
              "a declined Claude request is an error, not an empty answer");
        error.clear();
        check(parse(AiClient::Provider::OpenAi, R"({"choices":[{"message":{"role":"assistant","content":"B"}}]})", &error)
                  == QStringLiteral("B"),
              "ChatGPT's message is the answer");
        check(parse(AiClient::Provider::GeminiApi,
                    R"({"candidates":[{"content":{"parts":[{"text":"why","thought":true},{"text":"C"}]}}]})", &error)
                  == QStringLiteral("C"),
              "Gemini's parts are the answer, without its thoughts");
        check(parse(AiClient::Provider::GeminiApi, R"({"promptFeedback":{"blockReason":"SAFETY"}})", &error).isEmpty()
                  && error.contains(QLatin1String("SAFETY")),
              "a blocked Gemini question says why");
    }

    // ── What the reader types into Gemini ────────────────────────────────────
    {
        const QList<AiClient::Turn> first{{QStringLiteral("user"), QStringLiteral("Q1")}};
        const QList<AiClient::Turn> later{{QStringLiteral("user"), QStringLiteral("Q1")},
                                          {QStringLiteral("model"), QStringLiteral("A1")},
                                          {QStringLiteral("user"), QStringLiteral("Q2")}};

        const AiClient::Prompt paper = AiClient::chatPrompt(first, QStringLiteral("PAPER"), {}, false);
        check(paper.opening.startsWith(QLatin1String("You help a research group")) && paper.opening.contains(QLatin1String("PAPER"))
                  && paper.opening.endsWith(QLatin1String("Q1")) && paper.openingHasPaper,
              "a new chat opens with the instructions, the paper and the question");
        check(paper.followUp.contains(QLatin1String("PAPER")) && paper.followUpHasPaper
                  && !paper.followUp.contains(QLatin1String("You help")),
              "a chat that has not seen the paper is sent it, without the instructions again");
        const AiClient::Prompt seen = AiClient::chatPrompt(later, QStringLiteral("PAPER"), {}, true);
        check(seen.followUp == QLatin1String("Q2") && !seen.followUpHasPaper,
              "a chat that has the paper is sent only the question");
        check(seen.opening.contains(QLatin1String("Reader: Q1")) && seen.opening.contains(QLatin1String("AI: A1"))
                  && !seen.opening.contains(QLatin1String("Reader: Q2")),
              "a chat opened mid-conversation carries what was said before the question");

        const AiClient::Prompt passage = AiClient::chatPrompt(first, QStringLiteral("PAGE"), QStringLiteral("QUOTE"), false);
        check(passage.followUp.contains(QLatin1String("QUOTE")) && passage.followUp.contains(QLatin1String("PAGE"))
                  && !passage.openingHasPaper && !passage.followUpHasPaper,
              "the first question on a passage sends the passage and its page, not the paper");
        check(AiClient::chatPrompt(later, QStringLiteral("PAGE"), QStringLiteral("QUOTE"), false).followUp
                  == QLatin1String("Q2"),
              "a further question on the same passage is sent alone");

        const AiClient::Prompt note = AiClient::notePrompt(later, {});
        check(note.opening.contains(QLatin1String("Reader: Q2")) && !note.followUp.contains(QLatin1String("Reader:")),
              "a note in a new chat carries the conversation; in the same chat it does not need to");
        check(AiClient::explainPrompt(QStringLiteral("QUOTE"), QStringLiteral("PAGE")).followUp.contains(QLatin1String("QUOTE")),
              "Explain sends the passage either way");
    }

    out << (g_failures ? "FAILED" : "passed") << Qt::endl;
    return g_failures ? 1 : 0;
}
