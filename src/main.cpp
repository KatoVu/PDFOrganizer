#include <QApplication>
#include <QIcon>
#include <QSettings>
#include "mainwindow.h"
#include "utils/updater.h"

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName   (QStringLiteral("PDFOrganizer"));
    app.setOrganizationName  (QStringLiteral("PDFOrganizer"));
    app.setOrganizationDomain(QStringLiteral("pdforganizer.app"));
    app.setApplicationVersion(QStringLiteral(PDFORG_VERSION));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/app.png")));

    // QSettings will automatically use the correct platform storage
    // (registry on Windows, plist on macOS, ~/.config on Linux)
    QSettings::setDefaultFormat(QSettings::IniFormat);
    Updater::cleanupOldFiles();

    int rc = 0;
    {
        MainWindow window;
        window.show();
        rc = app.exec();
    }
    // After the window (and its database) is gone, so two copies never overlap.
    Updater::relaunchIfRequested();
    return rc;
}
