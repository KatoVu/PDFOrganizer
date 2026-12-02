#include "pdfopener.h"
#include <QFileInfo>
#include <QProcess>
#include <QDesktopServices>
#include <QUrl>
#include <QStandardPaths>
#include <QDebug>
#include <QDir>

bool PdfOpener::open(const QString& filePath)
{
    if (!QFileInfo::exists(filePath)) {
        qWarning() << "PdfOpener: file not found:" << filePath;
        return false;
    }

    // Prefer Okular on Linux; fall through to system default everywhere else.
#if defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD)
    if (isOkularAvailable())
        return openWithOkular(filePath);
#endif

    return openWithDefault(filePath);
}

bool PdfOpener::openWithOkular(const QString& filePath)
{
    // QProcess::startDetached does not block the calling thread.
    const bool ok = QProcess::startDetached(
        QStringLiteral("okular"),
        QStringList{filePath}
    );

    if (!ok)
        qWarning() << "PdfOpener: failed to launch okular for" << filePath;
    return ok;
}

bool PdfOpener::openWithDefault(const QString& filePath)
{
    const QUrl url = QUrl::fromLocalFile(filePath);
    const bool ok  = QDesktopServices::openUrl(url);
    if (!ok)
        qWarning() << "PdfOpener: QDesktopServices::openUrl failed for" << filePath;
    return ok;
}

bool PdfOpener::reveal(const QString& path)
{
    const QFileInfo info(path);
#if defined(Q_OS_WIN)
    if (QProcess::startDetached(QStringLiteral("explorer"),
            {QStringLiteral("/select,") + QDir::toNativeSeparators(info.absoluteFilePath())}))
        return true;
#elif defined(Q_OS_MACOS)
    if (QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), info.absoluteFilePath()}))
        return true;
#else
    // freedesktop FileManager1 is what Dolphin, Nautilus, Nemo and Thunar speak.
    // execute() so a missing service falls through to opening the folder.
    if (!QStandardPaths::findExecutable(QStringLiteral("dbus-send")).isEmpty() &&
        QProcess::execute(QStringLiteral("dbus-send"), {
            QStringLiteral("--session"), QStringLiteral("--print-reply"),
            QStringLiteral("--dest=org.freedesktop.FileManager1"),
            QStringLiteral("/org/freedesktop/FileManager1"),
            QStringLiteral("org.freedesktop.FileManager1.ShowItems"),
            QStringLiteral("array:string:") + QUrl::fromLocalFile(info.absoluteFilePath()).toString(),
            QStringLiteral("string:")}) == 0)
        return true;
#endif
    return QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? info.absoluteFilePath()
                                                                      : info.absolutePath()));
}

bool PdfOpener::isOkularAvailable()
{
    // QStandardPaths::findExecutable searches the system PATH.
    return !QStandardPaths::findExecutable(QStringLiteral("okular")).isEmpty();
}
