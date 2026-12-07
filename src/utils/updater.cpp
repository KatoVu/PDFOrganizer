#include "updater.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QVersionNumber>

#include <cstdio>
#include <memory>

namespace {

const char* kLatestUrl =
    "https://api.github.com/repos/KatoVu/PDFOrganizer/releases/latest";

bool s_relaunch = false;

QVersionNumber plainVersion(QString v)
{
    if (v.startsWith(QLatin1Char('v')))
        v.remove(0, 1);
    qsizetype end = 0;
    const QVersionNumber n = QVersionNumber::fromString(v, &end);
    // "1.3.0-beta" or "dev-abc1234" are not plain releases.
    return end == v.size() ? n : QVersionNumber();
}

QNetworkRequest request(const QUrl& url)
{
    QNetworkRequest req(url);
    // GitHub's API refuses requests without a User-Agent.
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PDFOrganizer-Updater"));
    return req;
}

/// Runs a tool to completion. Returns its error, or empty.
QString run(const QString& program, const QStringList& args)
{
    QProcess p;
    p.start(program, args);
    if (!p.waitForStarted())
        return QStringLiteral("Cannot run %1").arg(program);
    if (!p.waitForFinished(5 * 60 * 1000) || p.exitStatus() != QProcess::NormalExit
        || p.exitCode() != 0) {
        return QStringLiteral("%1 failed: %2")
            .arg(program, QString::fromLocal8Bit(p.readAllStandardError()).trimmed());
    }
    return {};
}

} // namespace

Updater::Updater(QObject* parent)
    : QObject(parent), m_target(defaultInstallTarget())
{
}

void Updater::check()
{
    const QUrl url(qEnvironmentVariable("PDFORG_UPDATE_URL", QString::fromLatin1(kLatestUrl)));
    QNetworkReply* reply = m_nam.get(request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            return;
        }
        const QJsonObject rel = QJsonDocument::fromJson(reply->readAll()).object();
        const QString tag = rel.value(QStringLiteral("tag_name")).toString();
        if (tag.isEmpty()) {
            emit failed(QStringLiteral("GitHub sent an unexpected reply."));
            return;
        }
        m_version = tag.startsWith(QLatin1Char('v')) ? tag.mid(1) : tag;
        m_notes = rel.value(QStringLiteral("body")).toString();
        m_pageUrl = QUrl(rel.value(QStringLiteral("html_url")).toString());
        m_assetName.clear();
        m_assetUrl.clear();
        m_sumsUrl.clear();
        const QJsonArray assets = rel.value(QStringLiteral("assets")).toArray();
        for (const QJsonValue& v : assets) {
            const QJsonObject a = v.toObject();
            const QString name = a.value(QStringLiteral("name")).toString();
            const QUrl url(a.value(QStringLiteral("browser_download_url")).toString());
            if (name == QLatin1String("SHA256SUMS")) {
                m_sumsUrl = url;
            } else if (name.endsWith(assetSuffix())) {
                m_assetName = name;
                m_assetUrl = url;
            }
        }
        if (isNewer(tag, QCoreApplication::applicationVersion()))
            emit updateAvailable();
        else
            emit upToDate();
    });
}

bool Updater::canSelfInstall() const
{
    if (m_target.isEmpty() || !QFileInfo::exists(m_target) || !m_assetUrl.isValid()
        || !m_sumsUrl.isValid())
        return false;
#ifdef Q_OS_WIN
    // New files go into the app folder itself.
    return QFileInfo(m_target).isWritable();
#else
    // The AppImage or .app is replaced by a rename in its parent folder.
    return QFileInfo(QFileInfo(m_target).absolutePath()).isWritable();
#endif
}

void Updater::downloadAndInstall()
{
    if (!canSelfInstall()) {
        emit failed(QStringLiteral("This copy of PDFOrganizer cannot update itself."));
        return;
    }
    QNetworkReply* reply = m_nam.get(request(m_sumsUrl));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            return;
        }
        const QByteArray sha = checksumFor(reply->readAll(), m_assetName);
        if (sha.isEmpty()) {
            emit failed(QStringLiteral("The release has no checksum for %1.").arg(m_assetName));
            return;
        }
        downloadAsset(sha);
    });
}

void Updater::downloadAsset(const QByteArray& expectedSha)
{
    auto file = std::make_shared<QTemporaryFile>(QDir::tempPath()
                                                 + QStringLiteral("/pdforganizer-update-XXXXXX"));
    if (!file->open()) {
        emit failed(QStringLiteral("Cannot create a temporary file for the download."));
        return;
    }
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto writeFailed = std::make_shared<bool>(false);

    QNetworkReply* reply = m_nam.get(request(m_assetUrl));
    connect(reply, &QNetworkReply::readyRead, this, [reply, file, hash, writeFailed]() {
        const QByteArray chunk = reply->readAll();
        hash->addData(chunk);
        if (file->write(chunk) != chunk.size())
            *writeFailed = true;
    });
    connect(reply, &QNetworkReply::downloadProgress, this, &Updater::progress);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, file, hash, writeFailed, expectedSha]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            return;
        }
        const QByteArray rest = reply->readAll();
        hash->addData(rest);
        if (file->write(rest) != rest.size() || *writeFailed || !file->flush()) {
            emit failed(QStringLiteral("Cannot save the download (is the disk full?)."));
            return;
        }
        if (hash->result().toHex() != expectedSha) {
            emit failed(QStringLiteral("The download is damaged: its checksum does not match."));
            return;
        }
        file->close();
        const QString error = install(file->fileName(), m_target);
        if (error.isEmpty())
            emit installed();
        else
            emit failed(error);
    });
}

QString Updater::defaultInstallTarget()
{
#if defined(Q_OS_WIN)
    // Only a folder windeployqt filled is a release install, not a build tree.
    const QString dir = QCoreApplication::applicationDirPath();
    return QFile::exists(dir + QStringLiteral("/Qt6Core.dll")) ? dir : QString();
#elif defined(Q_OS_MACOS)
    const QString bundle =
        QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/../..")).absolutePath();
    return QFileInfo::exists(bundle + QStringLiteral("/Contents/Frameworks/QtCore.framework"))
        ? bundle : QString();
#else
    // Set by the AppImage runtime; empty when run from a build tree.
    return qEnvironmentVariable("APPIMAGE");
#endif
}

bool Updater::isNewer(const QString& remoteTag, const QString& localVersion)
{
    const QVersionNumber remote = plainVersion(remoteTag);
    const QVersionNumber local = plainVersion(localVersion);
    return !remote.isNull() && !local.isNull() && remote > local;
}

QString Updater::assetSuffix()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("-windows-x64.zip");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("-macos-universal.dmg");
#else
    return QStringLiteral("-linux-x86_64.AppImage");
#endif
}

QByteArray Updater::checksumFor(const QByteArray& sums, const QString& fileName)
{
    for (const QByteArray& line : sums.split('\n')) {
        const QList<QByteArray> parts = line.simplified().split(' ');
        if (parts.size() != 2)
            continue;
        QByteArray name = parts[1];
        if (name.startsWith('*')) // sha256sum's binary-mode marker
            name.remove(0, 1);
        if (QString::fromUtf8(name) == fileName && parts[0].size() == 64)
            return parts[0].toLower();
    }
    return {};
}

QString Updater::install(const QString& downloaded, const QString& target)
{
#if defined(Q_OS_WIN)
    return installZip(downloaded, target);
#elif defined(Q_OS_MACOS)
    return installDmg(downloaded, target);
#else
    return installAppImage(downloaded, target);
#endif
}

QString Updater::installAppImage(const QString& file, const QString& target)
{
    const QString fresh = target + QStringLiteral(".new");
    QFile::remove(fresh);
    if (!QFile::copy(file, fresh))
        return QStringLiteral("Cannot write next to %1").arg(target);
    QFile::setPermissions(fresh, QFile::permissions(target) | QFile::ReadOwner
                                     | QFile::WriteOwner | QFile::ExeOwner
                                     | QFile::ExeGroup | QFile::ExeOther);
    // POSIX rename swaps the file atomically, even while the old one runs.
    if (std::rename(QFile::encodeName(fresh).constData(),
                    QFile::encodeName(target).constData()) != 0) {
        QFile::remove(fresh);
        return QStringLiteral("Cannot replace %1").arg(target);
    }
    return {};
}

QString Updater::installZip(const QString& zip, const QString& appDir)
{
    // Unpack inside the app folder so every move below stays on one volume.
    QTemporaryDir stage(appDir + QStringLiteral("/.update-XXXXXX"));
    if (!stage.isValid())
        return QStringLiteral("Cannot write to %1").arg(appDir);
#ifdef Q_OS_WIN
    // Windows' own bsdtar reads zip; a Git-for-Windows tar earlier on PATH does not.
    const QString tar = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"))
                      + QStringLiteral("\\System32\\tar.exe");
#else
    const QString tar = QStringLiteral("bsdtar");
#endif
    QString error = run(tar, {QStringLiteral("-xf"), zip, QStringLiteral("-C"), stage.path()});
    if (!error.isEmpty())
        return error;

    // A running exe or DLL cannot be overwritten on Windows, but it can be
    // renamed: set each old file aside as *.old, cleanupOldFiles removes it later.
    QStringList replaced, added;
    const QDir stageDir(stage.path());
    QStringList files;
    QDirIterator it(stage.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext())
        files << it.next();
    for (const QString& src : files) {
        const QString dst = appDir + QLatin1Char('/') + stageDir.relativeFilePath(src);
        QDir().mkpath(QFileInfo(dst).absolutePath());
        if (QFileInfo::exists(dst)) {
            QFile::remove(dst + QStringLiteral(".old"));
            if (!QFile::rename(dst, dst + QStringLiteral(".old"))) {
                error = QStringLiteral("Cannot set aside %1").arg(dst);
                break;
            }
            replaced << dst;
        } else {
            added << dst;
        }
        if (!QFile::rename(src, dst)) {
            error = QStringLiteral("Cannot move in %1").arg(dst);
            break;
        }
    }
    if (replaced.isEmpty() && added.isEmpty() && error.isEmpty())
        error = QStringLiteral("The update archive is empty.");
    if (!error.isEmpty()) {
        // Put the old install back so the app still starts.
        for (const QString& dst : added)
            QFile::remove(dst);
        for (const QString& dst : replaced) {
            QFile::remove(dst);
            QFile::rename(dst + QStringLiteral(".old"), dst);
        }
    }
    return error;
}

QString Updater::installDmg(const QString& dmg, const QString& bundle)
{
    QTemporaryDir mount;
    if (!mount.isValid())
        return QStringLiteral("Cannot create a mount point.");
    QString error = run(QStringLiteral("hdiutil"),
                        {QStringLiteral("attach"), dmg, QStringLiteral("-nobrowse"),
                         QStringLiteral("-readonly"), QStringLiteral("-noautoopen"),
                         QStringLiteral("-mountpoint"), mount.path()});
    if (!error.isEmpty())
        return error;

    const QString fresh = bundle + QStringLiteral(".new");
    QDir(fresh).removeRecursively();
    const QStringList apps =
        QDir(mount.path()).entryList({QStringLiteral("*.app")}, QDir::Dirs);
    error = apps.isEmpty()
        ? QStringLiteral("The disk image holds no app.")
        : run(QStringLiteral("ditto"), {mount.path() + QLatin1Char('/') + apps.first(), fresh});
    run(QStringLiteral("hdiutil"),
        {QStringLiteral("detach"), mount.path(), QStringLiteral("-force")});
    if (!error.isEmpty()) {
        QDir(fresh).removeRecursively();
        return error;
    }

    // A running bundle can be renamed; the process keeps its open files.
    const QString old = bundle + QStringLiteral(".old");
    QDir(old).removeRecursively();
    if (!QDir().rename(bundle, old)) {
        QDir(fresh).removeRecursively();
        return QStringLiteral("Cannot set aside %1").arg(bundle);
    }
    if (!QDir().rename(fresh, bundle)) {
        QDir().rename(old, bundle);
        QDir(fresh).removeRecursively();
        return QStringLiteral("Cannot move in %1").arg(bundle);
    }
    // Best effort: the app downloaded this itself, so it is rarely flagged.
    QProcess::execute(QStringLiteral("xattr"),
                      {QStringLiteral("-dr"), QStringLiteral("com.apple.quarantine"), bundle});
    return {};
}

void Updater::cleanupOldFiles(const QString& target)
{
    if (target.isEmpty())
        return;
    // Windows: files set aside inside the app folder.
    if (QFileInfo(target).isDir()) {
        QDirIterator it(target, {QStringLiteral("*.old")}, QDir::Files | QDir::Hidden,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            QFile::remove(it.next());
    }
    // macOS: the whole previous bundle.
    QDir(target + QStringLiteral(".old")).removeRecursively();
}

void Updater::requestRelaunch()
{
    s_relaunch = true;
}

void Updater::relaunchIfRequested()
{
    if (!s_relaunch)
        return;
#if defined(Q_OS_WIN)
    // Same path as before; the file there is now the new exe.
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
#elif defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-n"), defaultInstallTarget()});
#else
    QProcess::startDetached(defaultInstallTarget(), {});
#endif
}
