#pragma once
#include <QObject>
#include <QPixmap>
#include <QSize>

/**
 * @brief Generates PDF thumbnails asynchronously using Qt::Concurrent.
 *
 * Renders the first page with Qt PDF, or a styled placeholder when the file
 * cannot be read.
 *
 * Usage:
 *   auto* gen = new ThumbnailGenerator(this);
 *   connect(gen, &ThumbnailGenerator::thumbnailReady,
 *           model, &PdfModel::setThumbnail);
 *   gen->requestThumbnail("/path/to/file.pdf");
 */
class ThumbnailGenerator : public QObject
{
    Q_OBJECT

public:
    static constexpr int kDefaultWidth  = 160;
    static constexpr int kDefaultHeight = 240;

    explicit ThumbnailGenerator(QObject* parent = nullptr);

    /// Schedule thumbnail generation for @p filePath on a worker thread.
    void requestThumbnail(const QString& filePath,
                          QSize targetSize = {kDefaultWidth, kDefaultHeight});

    /// Cancel any pending requests for this path (best-effort).
    void cancelThumbnail(const QString& filePath);

signals:
    /// Emitted on the main thread when the thumbnail is ready.
    void thumbnailReady(const QString& filePath, const QPixmap& pixmap);

private:
    /// Synchronous render called on the thread pool.
    static QPixmap renderThumbnail(const QString& filePath, QSize size);
    static QPixmap makePlaceholder(const QString& fileName, QSize size);
};
