/**
 * Checks the updater end to end on this platform: a local HTTP server plays
 * GitHub (release JSON, asset, SHA256SUMS), and a fake install in a temp folder
 * gets replaced by the platform's real install step (AppImage swap, zip over a
 * folder with a running exe, dmg over a bundle). A bad checksum must leave the
 * install untouched.
 *
 *   cmake -S . -B build -DBUILD_UPDATER_TEST=ON
 *   cmake --build build --target updater_test && ./build/updater_test
 */

#include "utils/updater.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

#include <functional>

static int g_failures = 0;
static QTextStream out(stdout);

static void check(bool condition, const QString& what)
{
    out << (condition ? "  ok    " : "  FAIL  ") << what << Qt::endl;
    if (!condition)
        ++g_failures;
}

static QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

static bool writeFile(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

[[maybe_unused]] static bool runTool(const QString& program, const QStringList& args)
{
    QProcess p;
    p.setProcessChannelMode(QProcess::ForwardedChannels);
    p.start(program, args);
    return p.waitForFinished(120000) && p.exitStatus() == QProcess::NormalExit
        && p.exitCode() == 0;
}

/// Serves fixed bodies by path; enough HTTP for QNetworkAccessManager.
class FakeGitHub : public QTcpServer
{
public:
    QHash<QByteArray, QByteArray> routes;

    FakeGitHub()
    {
        connect(this, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, s, [this, s]() {
                    if (!s->peek(65536).contains("\r\n\r\n"))
                        return;
                    const QByteArray path = s->readLine().split(' ').value(1);
                    s->readAll();
                    const bool found = routes.contains(path);
                    const QByteArray body = routes.value(path, "not found");
                    s->write((found ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n")
                             + QByteArray("Content-Length: ") + QByteArray::number(body.size())
                             + "\r\nConnection: close\r\n\r\n" + body);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }

    QByteArray url(const QByteArray& path) const
    {
        return "http://127.0.0.1:" + QByteArray::number(serverPort()) + path;
    }
};

/// Runs start() and waits for the updater's next outcome signal.
static QString outcome(Updater& u, const std::function<void()>& start)
{
    QEventLoop loop;
    QString result = QStringLiteral("timeout");
    QObject ctx;
    auto finish = [&](const QString& r) { result = r; loop.quit(); };
    QObject::connect(&u, &Updater::updateAvailable, &ctx, [&]() { finish("available"); });
    QObject::connect(&u, &Updater::upToDate, &ctx, [&]() { finish("uptodate"); });
    QObject::connect(&u, &Updater::installed, &ctx, [&]() { finish("installed"); });
    QObject::connect(&u, &Updater::failed, &ctx,
                     [&](const QString& m) { finish("failed: " + m); });
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    start();
    loop.exec();
    return result;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationVersion(QStringLiteral("1.2.0"));

    out << "versions and checksums" << Qt::endl;
    check(Updater::isNewer("v1.10.0", "1.2.0"), "1.10.0 is newer than 1.2.0");
    check(Updater::isNewer("v2.0", "1.9.9"), "2.0 is newer than 1.9.9");
    check(!Updater::isNewer("v1.2.0", "1.2.0"), "same version is not newer");
    check(!Updater::isNewer("v1.1.9", "1.2.0"), "older is not newer");
    check(!Updater::isNewer("v1.3.0-beta", "1.2.0"), "a prerelease tag is ignored");
    check(!Updater::isNewer("v9.0.0", "dev-abc1234"), "a dev build never updates");
    const QByteArray sums = QByteArray(64, 'a') + "  PDFOrganizer-v1.3.0-windows-x64.zip\n"
                          + QByteArray(64, 'B') + " *PDFOrganizer-v1.3.0-linux-x86_64.AppImage\n";
    check(Updater::checksumFor(sums, "PDFOrganizer-v1.3.0-windows-x64.zip") == QByteArray(64, 'a'),
          "checksum found by name");
    check(Updater::checksumFor(sums, "PDFOrganizer-v1.3.0-linux-x86_64.AppImage")
              == QByteArray(64, 'b'),
          "binary-mode marker stripped, hex lowercased");
    check(Updater::checksumFor(sums, "missing.dmg").isEmpty(), "missing name gives nothing");

    // ── A fake install and a fake new release, per platform ────────────────
    QTemporaryDir tmp;
    const QString root = tmp.path();
    QString target;
    QByteArray asset;
    std::function<void()> verifyInstalled;
    QProcess running; // Windows: the old exe keeps running through the update

#if defined(Q_OS_WIN)
    out << "install over a Windows app folder" << Qt::endl;
    target = root + "/install";
    const QString sys = qEnvironmentVariable("SystemRoot") + "\\System32\\";
    // A real exe with no Qt dependency stands in for the running app.
    QDir().mkpath(target);
    check(QFile::copy(sys + "PING.EXE", target + "/PDFOrganizer.exe"), "fake app installed");
    writeFile(target + "/platforms/qwindows.dll", "old dll");
    running.start(target + "/PDFOrganizer.exe", {"-n", "60", "127.0.0.1"});
    check(running.waitForStarted(), "old exe is running");
    writeFile(root + "/stage/PDFOrganizer.exe", "new exe");
    writeFile(root + "/stage/platforms/qwindows.dll", "new dll");
    writeFile(root + "/stage/added.txt", "added");
    check(runTool(sys + "tar.exe", {"-a", "-cf", root + "/asset.zip", "-C", root + "/stage", "."}),
          "zip built");
    asset = readFile(root + "/asset.zip");
    verifyInstalled = [&]() {
        check(readFile(target + "/PDFOrganizer.exe") == "new exe", "running exe replaced");
        check(readFile(target + "/platforms/qwindows.dll") == "new dll", "subfolder file replaced");
        check(readFile(target + "/added.txt") == "added", "new file added");
        check(QFile::exists(target + "/PDFOrganizer.exe.old"), "old exe set aside");
        running.kill();
        running.waitForFinished();
        Updater::cleanupOldFiles(target);
        check(!QFile::exists(target + "/PDFOrganizer.exe.old")
                  && !QFile::exists(target + "/platforms/qwindows.dll.old"),
              "cleanup removes set-aside files");
    };
#elif defined(Q_OS_MACOS)
    out << "install over a macOS bundle" << Qt::endl;
    target = root + "/Applications/PDFOrganizer.app";
    writeFile(target + "/Contents/MacOS/PDFOrganizer", "old app");
    writeFile(root + "/stage/PDFOrganizer.app/Contents/MacOS/PDFOrganizer", "new app");
    // Built the way release.yml builds the real one.
    check(runTool("hdiutil", {"create", "-volname", "PDFOrganizer", "-srcfolder",
                              root + "/stage/PDFOrganizer.app", "-ov", "-format", "UDZO",
                              root + "/asset.dmg"}),
          "dmg built");
    asset = readFile(root + "/asset.dmg");
    verifyInstalled = [&]() {
        check(readFile(target + "/Contents/MacOS/PDFOrganizer") == "new app", "bundle replaced");
        check(QFileInfo::exists(target + ".old"), "old bundle set aside");
        Updater::cleanupOldFiles(target);
        check(!QFileInfo::exists(target + ".old"), "cleanup removes the old bundle");
    };
#else
    out << "install over a Linux AppImage" << Qt::endl;
    target = root + "/PDFOrganizer.AppImage";
    writeFile(target, "old appimage");
    QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner);
    asset = "#!/bin/sh\necho new\n";
    verifyInstalled = [&]() {
        check(readFile(target) == asset, "AppImage replaced");
        check(QFileInfo(target).isExecutable(), "AppImage is executable");
        check(!QFile::exists(target + ".new"), "no temp file left");
    };
#endif

    // ── Serve it ───────────────────────────────────────────────────────────
    FakeGitHub server;
    check(server.listen(QHostAddress::LocalHost), "fake GitHub listening");
    const QString assetName = "PDFOrganizer-v1.3.0" + Updater::assetSuffix();
    QJsonArray assets;
    assets.append(QJsonObject{{"name", assetName},
                              {"browser_download_url", QString(server.url("/asset"))}});
    assets.append(QJsonObject{{"name", "SHA256SUMS"},
                              {"browser_download_url", QString(server.url("/sums"))}});
    server.routes["/latest"] = QJsonDocument(QJsonObject{
        {"tag_name", "v1.3.0"}, {"body", "notes"},
        {"html_url", "https://example.invalid/release"}, {"assets", assets}}).toJson();
    server.routes["/asset"] = asset;
    const QByteArray goodSums =
        QCryptographicHash::hash(asset, QCryptographicHash::Sha256).toHex() + "  "
        + assetName.toUtf8() + "\n";
    qputenv("PDFORG_UPDATE_URL", server.url("/latest"));
    const QByteArray before = readFile(target.endsWith(".app")
                                           ? target + "/Contents/MacOS/PDFOrganizer"
                                           : (QFileInfo(target).isDir()
                                                  ? target + "/platforms/qwindows.dll"
                                                  : target));

    out << "check and install" << Qt::endl;
    Updater u;
    u.setInstallTarget(target);
    check(outcome(u, [&]() { u.check(); }) == "available", "1.3.0 offered over 1.2.0");
    check(u.latestVersion() == "1.3.0" && u.releaseNotes() == "notes", "release read");
    check(u.canSelfInstall(), "fake install can self-install");

    server.routes["/sums"] = QByteArray(64, '0') + "  " + assetName.toUtf8() + "\n";
    const QString bad = outcome(u, [&]() { u.downloadAndInstall(); });
    check(bad.contains("checksum"), "bad checksum refused (" + bad + ")");
    check(readFile(target.endsWith(".app")
                       ? target + "/Contents/MacOS/PDFOrganizer"
                       : (QFileInfo(target).isDir() ? target + "/platforms/qwindows.dll"
                                                    : target))
              == before,
          "install untouched after a bad checksum");

    server.routes["/sums"] = goodSums;
    const QString good = outcome(u, [&]() { u.downloadAndInstall(); });
    check(good == "installed", "good download installed (" + good + ")");
    verifyInstalled();

    QCoreApplication::setApplicationVersion(QStringLiteral("1.3.0"));
    check(outcome(u, [&]() { u.check(); }) == "uptodate", "1.3.0 is up to date");

    out << (g_failures ? QString("%1 failure(s)").arg(g_failures) : QString("all passed"))
        << Qt::endl;
    return g_failures ? 1 : 0;
}
