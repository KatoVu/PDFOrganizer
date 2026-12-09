#include "textindexer.h"

#include "database/databasemanager.h"
#include "models/pdfmodel.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QTimer>
#include <QtConcurrent>

namespace {

QString stampOf(const QFileInfo& info)
{
    return QStringLiteral("%1:%2").arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
}

QString hashOf(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&file) ? QString::fromLatin1(hash.result().toHex()) : QString();
}

}

QStringList TextIndexer::readPages(const QString& path)
{
    QPdfDocument doc;
    if (doc.load(path) != QPdfDocument::Error::None)
        return {};
    QStringList pages;
    for (int page = 0; page < doc.pageCount(); ++page)
        pages << doc.getAllText(page).text();
    return pages;
}

TextIndexer::TextIndexer(DatabaseManager* db, PdfModel* model, QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_model(model)
    , m_delay(new QTimer(this))
{
    m_delay->setSingleShot(true);
    m_delay->setInterval(4000);
    connect(m_delay, &QTimer::timeout, this, &TextIndexer::startPass);
}

void TextIndexer::schedule()
{
    m_delay->start();
}

void TextIndexer::startPass()
{
    if (m_running) {
        m_again = true;
        return;
    }
    m_queue.clear();
    for (const PdfFile& file : m_model->allFiles()) {
        const QFileInfo info(file.filePath);
        if (info.exists() && m_db->textHash(file.filePath).second != stampOf(info))
            m_queue << file.filePath;
    }
    if (m_queue.isEmpty()) {
        m_db->pruneText();
        return;
    }
    m_running = true;
    next();
}

void TextIndexer::next()
{
    if (m_queue.isEmpty()) {
        m_running = false;
        m_db->pruneText();
        if (std::exchange(m_again, false))
            schedule();
        return;
    }
    const QString path = m_queue.takeFirst();
    const QString stamp = stampOf(QFileInfo(path));
    QtConcurrent::run(hashOf, path).then(this, [this, path, stamp](const QString& hash) {
        if (hash.isEmpty()) {
            next();
            return;
        }
        if (m_db->isTextIndexed(hash)) {
            m_db->setTextHash(path, hash, stamp);
            emit indexed(path);
            next();
            return;
        }
        QtConcurrent::run(&TextIndexer::readPages, path).then(this, [this, path, hash, stamp](const QStringList& pages) {
            // Stamped even when unreadable, so it is tried again only once it changes.
            const bool stored = !pages.isEmpty() && m_db->storePageText(hash, pages);
            m_db->setTextHash(path, hash, stamp);
            if (stored)
                emit indexed(path);
            next();
        });
    });
}
