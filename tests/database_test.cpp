/**
 * Checks that removing a watched folder is reversible: its files, tags, file
 * identities and group links all come back when the folder is added again.
 *
 *   cmake -S . -B build -DBUILD_DB_TEST=ON
 *   cmake --build build --target database_test && ./build/database_test
 */

#include "database/databasemanager.h"

#include <QCoreApplication>
#include <QTemporaryDir>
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
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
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

    // ── A file deleted from disk still forgets its identity ──────────────────
    db.deleteFile(path);
    check(db.fileUuid(path).isEmpty(), "a deleted file forgets its identity");

    out << (g_failures ? "FAILED" : "passed") << Qt::endl;
    return g_failures ? 1 : 0;
}
