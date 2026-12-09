#pragma once
#include <QObject>
#include <QStringList>

class DatabaseManager;
class PdfModel;
class QTimer;

/**
 * @brief Keeps the library's page text indexed for search, one file at a time
 * on a worker thread. Files are keyed by content hash, so a copy or a moved
 * file is not read twice and an edited one is read again.
 */
class TextIndexer : public QObject
{
    Q_OBJECT

public:
    TextIndexer(DatabaseManager* db, PdfModel* model, QObject* parent = nullptr);

    /// Look for new or changed files shortly; calls close together collapse.
    void schedule();

    /// Each page's text, read on the calling thread; empty if it will not open.
    static QStringList readPages(const QString& path);

signals:
    /// Text for @p path became searchable.
    void indexed(const QString& path);

private:
    void startPass();
    void next();

    DatabaseManager* m_db;
    PdfModel*        m_model;
    QTimer*          m_delay;
    QStringList      m_queue;
    bool             m_running = false;
    bool             m_again = false;
};
