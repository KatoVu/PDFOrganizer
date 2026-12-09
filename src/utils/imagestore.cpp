#include "imagestore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include "api/apiclient.h"

ImageStore* ImageStore::instance()
{
    static ImageStore* store = new ImageStore;
    return store;
}

QStringList ImageStore::refs(const QString& body)
{
    static const QRegularExpression pattern(QStringLiteral("image:([0-9a-f]{64}\\.(?:png|jpg|gif))"));
    QStringList names;
    for (auto it = pattern.globalMatch(body); it.hasNext();) {
        const QString name = it.next().captured(1);
        if (!names.contains(name))
            names << name;
    }
    return names;
}

QString ImageStore::add(const QString& file, QString* error)
{
    QFile in(file);
    if (in.size() > 10 * 1024 * 1024) {
        *error = tr("%1 is larger than 10 MB.").arg(QFileInfo(file).fileName());
        return {};
    }
    if (!in.open(QIODevice::ReadOnly)) {
        *error = in.errorString();
        return {};
    }
    const QByteArray bytes = in.readAll();
    QString ext;
    if (bytes.startsWith("\x89PNG\r\n\x1a\n"))
        ext = QStringLiteral("png");
    else if (bytes.startsWith("\xff\xd8\xff"))
        ext = QStringLiteral("jpg");
    else if (bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a"))
        ext = QStringLiteral("gif");
    else {
        *error = tr("%1 is not a PNG, JPEG or GIF picture.").arg(QFileInfo(file).fileName());
        return {};
    }
    const QString name =
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) + QLatin1Char('.') + ext;
    QDir().mkpath(dir());
    QFile out(path(name));
    if (!out.exists() && !(out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size())) {
        *error = out.errorString();
        out.remove();
        return {};
    }
    return name;
}

void ImageStore::upload(ApiClient* api, int groupId, const QStringList& names, std::function<void()> done,
                        std::function<void(const ApiError&)> failed)
{
    // Sent every time: the server drops a picture once no comment uses it, and an undone
    // delete brings the comment back. It answers at once for one it already has.
    if (names.isEmpty()) {
        done();
        return;
    }
    const QString name = names.first();
    const QStringList rest = names.mid(1);
    if (!QFile::exists(path(name))) {
        upload(api, groupId, rest, done, failed);
        return;
    }
    api->uploadImage(groupId, path(name), [this, api, groupId, rest, done, failed] {
        upload(api, groupId, rest, done, failed);
    }, failed);
}

void ImageStore::fetch(ApiClient* api, int groupId, const QStringList& names)
{
    for (const QString& name : names) {
        if (QFile::exists(path(name)) || m_fetching.contains(name))
            continue;
        m_fetching.insert(name);
        QDir().mkpath(dir());
        api->downloadImage(groupId, name, path(name), [this, name] {
            m_fetching.remove(name);
            emit ready(name);
        }, [this, name](const ApiError&) { m_fetching.remove(name); });
    }
}
