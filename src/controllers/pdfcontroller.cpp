#include "pdfcontroller.h"
#include "models/pdfmodel.h"
#include "database/databasemanager.h"
#include "controllers/folderwatcher.h"
#include "utils/pdfopener.h"
#include "utils/thumbnailgenerator.h"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>

PdfController::PdfController(PdfModel*        pdfModel,
                             DatabaseManager*  db,
                             FolderWatcher*    watcher,
                             QObject*          parent)
    : QObject(parent)
    , m_model(pdfModel)
    , m_db(db)
    , m_watcher(watcher)
    , m_thumbGen(new ThumbnailGenerator(this))
{
    connect(m_watcher, &FolderWatcher::fileDiscovered,
            this, &PdfController::onFileDiscovered);
    connect(m_watcher, &FolderWatcher::fileRemoved,
            this, &PdfController::onFileRemoved);
    connect(m_thumbGen, &ThumbnailGenerator::thumbnailReady,
            this, &PdfController::onThumbnailReady);
}

void PdfController::initialize()
{
    // Load all previously-known files from the database into the model.
    const QList<PdfFile> persisted = m_db->loadAllFiles();
    m_model->resetFiles(persisted);

    // Kick off folder scans for every saved root folder.
    const QStringList roots = m_db->loadFolders();
    for (const QString& root : roots)
        m_watcher->addRootFolder(root);
}

// ── Actions ───────────────────────────────────────────────────────────────────

void PdfController::openPdf(const QString& filePath)
{
    const bool launched = PdfOpener::open(filePath);
    if (!launched) {
        emit errorOccurred(
            tr("Could not open '%1'.\nMake sure a PDF viewer is installed.")
                .arg(filePath));
        return;
    }
    recordOpened(filePath);
}

void PdfController::recordOpened(const QString& filePath)
{
    const QDateTime now = QDateTime::currentDateTime();

    // Update database
    m_db->updateLastOpened(filePath, now);

    // Update model in-memory so the UI reflects the change immediately
    PdfFile f = m_model->fileByPath(filePath);
    if (f.isValid()) {
        f.lastOpened = now;
        m_model->updateFile(f);
    }

    emit pdfOpened(filePath, now);
}

QString PdfController::renameFile(const QString& oldPath, QString newName, QString* error)
{
    newName = newName.trimmed();
    if (newName.isEmpty() || newName.contains(u'/') || newName.contains(u'\\')) {
        *error = tr("Enter a file name without slashes.");
        return {};
    }
    if (!newName.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
        newName += QStringLiteral(".pdf");

    const QFileInfo oldInfo(oldPath);
    const QString newPath = oldInfo.dir().filePath(newName);
    if (newPath == oldPath) return oldPath;

    const QFileInfo newInfo(newPath);
    // A case-only rename on a case-insensitive disk "exists" as the same file.
    if (newInfo.exists() && newInfo.canonicalFilePath() != oldInfo.canonicalFilePath()) {
        *error = tr("A file named \"%1\" already exists in this folder.").arg(newName);
        return {};
    }
    QFile file(oldPath);
    if (!file.rename(newPath)) {
        *error = tr("Could not rename the file: %1").arg(file.errorString());
        return {};
    }
    if (!m_db->renameFilePath(oldPath, newPath)) {
        QFile::rename(newPath, oldPath);   // keep disk and DB in agreement
        *error = tr("Could not update the library database.");
        return {};
    }

    PdfFile f = m_model->fileByPath(oldPath);
    m_model->removeFile(oldPath);
    m_thumbnailRequested.remove(oldPath);
    if (f.isValid()) {
        f.filePath = newPath;
        f.fileName = newName;
        m_model->addFile(f);
        requestThumbnail(newPath);
    }
    return newPath;
}

void PdfController::requestThumbnail(const QString& filePath)
{
    if (m_thumbnailRequested.contains(filePath)) return;
    m_thumbnailRequested.insert(filePath);
    m_thumbGen->requestThumbnail(filePath);
}

void PdfController::requestVisibleThumbnails()
{
    const QList<PdfFile> files = m_model->allFiles();
    for (const PdfFile& f : files)
        requestThumbnail(f.filePath);
}

// ── Slots ─────────────────────────────────────────────────────────────────────

void PdfController::onFileDiscovered(const PdfFile& incoming)
{
    // Merge with any existing DB record so we preserve lastOpened / tags.
    PdfFile existing = m_model->fileByPath(incoming.filePath);

    if (existing.isValid()) {
        // Already known – update disk-sourced fields if the file changed.
        if (existing.lastModified != incoming.lastModified ||
            existing.fileSizeBytes != incoming.fileSizeBytes)
        {
            existing.lastModified  = incoming.lastModified;
            existing.fileSizeBytes = incoming.fileSizeBytes;
            m_db->saveFile(existing);
            m_model->updateFile(existing);
        }
    } else {
        // Brand new file: persist and add to model.
        // New to the model, but maybe not to the database: a file in a folder
        // that was removed and added back keeps its row, and with it its tags.
        PdfFile f = incoming;
        f.id      = m_db->fileId(f.filePath);
        f.tags    = m_db->getFileTags(f.id);
        m_db->saveFile(f);                       // sets f.id
        m_model->addFile(f);
    }
}

void PdfController::onFileRemoved(const QString& filePath)
{
    m_db->deleteFile(filePath);
    m_model->removeFile(filePath);
    m_thumbnailRequested.remove(filePath);
}

void PdfController::onThumbnailReady(const QString& filePath, const QPixmap& pix)
{
    m_model->setThumbnail(filePath, pix);
}
