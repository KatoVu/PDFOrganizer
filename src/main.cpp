#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include "mainwindow.h"
#include "utils/updater.h"
#include "views/readerwindow.h"

namespace {

/// Moves the library, settings, keys and browser sign-in kept under the app's old name, PDFOrganizer.
void moveFromOldName(QApplication& app)
{
    const auto places = [&app] {
        QStringList paths;
        for (const auto kind : {QStandardPaths::AppDataLocation, QStandardPaths::AppLocalDataLocation,
                                QStandardPaths::CacheLocation})
            paths << QStandardPaths::writableLocation(kind);
        paths << QSettings(QSettings::IniFormat, QSettings::UserScope, app.organizationName(), app.applicationName())
                     .fileName();
        return paths;
    };
    const QStringList now = places();
    const QString name = app.applicationName();
    const QString organization = app.organizationName();
    app.setApplicationName(QStringLiteral("PDFOrganizer"));
    app.setOrganizationName(QStringLiteral("PDFOrganizer"));
    const QStringList before = places();
    app.setApplicationName(name);
    app.setOrganizationName(organization);
    for (int i = 0; i < now.size(); ++i) {
        if (before[i] == now[i] || !QFileInfo::exists(before[i]) || QFileInfo::exists(now[i]))
            continue;
        QDir().mkpath(QFileInfo(now[i]).absolutePath());
        QDir().rename(before[i], now[i]);
    }
}

struct Launch
{
    QStringList files;
    bool        reader = false;
};

Launch parse(const QStringList& arguments)
{
    Launch launch;
    for (const QString& arg : arguments) {
        if (arg == QLatin1String("--reader")) {
            launch.reader = true;
            continue;
        }
        const QString path = arg.startsWith(QLatin1String("file:")) ? QUrl(arg).toLocalFile() : arg;
        if (ReaderWindow::isPdf(path))
            launch.files << QFileInfo(path).absoluteFilePath();
    }
    launch.reader = launch.reader || !launch.files.isEmpty();
    return launch;
}

QByteArray encode(const Launch& launch)
{
    return QJsonDocument(QJsonObject{{QStringLiteral("files"), QJsonArray::fromStringList(launch.files)},
                                     {QStringLiteral("reader"), launch.reader}})
        .toJson(QJsonDocument::Compact);
}

Launch decode(const QByteArray& data)
{
    const QJsonObject json = QJsonDocument::fromJson(data).object();
    Launch launch;
    for (const QJsonValue& file : json.value(QStringLiteral("files")).toArray())
        launch.files << file.toString();
    launch.reader = json.value(QStringLiteral("reader")).toBool();
    return launch;
}

void deliver(MainWindow& window, const Launch& launch)
{
    if (launch.reader)
        window.openInReader(launch.files, true);
    else
        window.showLibrary();
}

/// macOS hands files opened from Finder to the running app as events, not arguments.
class FileOpenFilter : public QObject
{
public:
    explicit FileOpenFilter(MainWindow* window) : m_window(window) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::FileOpen) {
            const QString path = static_cast<QFileOpenEvent*>(event)->file();
            if (ReaderWindow::isPdf(path)) {
                m_window->openInReader({path}, true);
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    MainWindow* m_window;
};

}

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName   (QStringLiteral("Scholia"));
    app.setOrganizationName  (QStringLiteral("Scholia"));
    app.setOrganizationDomain(QStringLiteral("scholia.app"));
    app.setApplicationVersion(QStringLiteral(PDFORG_VERSION));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/app.png")));

    // QSettings will automatically use the correct platform storage
    // (registry on Windows, plist on macOS, ~/.config on Linux)
    QSettings::setDefaultFormat(QSettings::IniFormat);
    Updater::cleanupOldFiles();

    const Launch launch = parse(app.arguments().mid(1));

    // One copy per user: a second launch (say, double-clicking another PDF) hands its files to the first.
    const QString key = QStringLiteral("pdforganizer-%1").arg(qHash(QDir::homePath()), 0, 16);
    {
        QLocalSocket running;
        running.connectToServer(key);
        if (running.waitForConnected(500)) {
            running.write(encode(launch));
            running.waitForBytesWritten(1000);
            running.disconnectFromServer();
            return 0;
        }
    }
    moveFromOldName(app);
    QLocalServer::removeServer(key);
    QLocalServer server;
    server.listen(key);

    int rc = 0;
    {
        MainWindow window;
        QObject::connect(&server, &QLocalServer::newConnection, &window, [&server, &window] {
            while (QLocalSocket* socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QLocalSocket::disconnected, &window, [socket, &window] {
                    deliver(window, decode(socket->readAll()));
                    socket->deleteLater();
                });
            }
        });
        FileOpenFilter fileOpen(&window);
        app.installEventFilter(&fileOpen);

        if (launch.reader)
            window.openInReader(launch.files, true);
        else
            window.show();
        rc = app.exec();
    }
    // After the window (and its database) is gone, so two copies never overlap.
    server.close();
    Updater::relaunchIfRequested();
    return rc;
}
