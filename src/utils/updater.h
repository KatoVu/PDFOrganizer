#pragma once
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>

/**
 * @brief Checks GitHub Releases for a newer stable build and installs it in
 * place: swaps the AppImage on Linux, the unzipped folder on Windows and the
 * .app bundle on macOS. Every download is checked against the release's
 * SHA256SUMS before anything on disk is touched.
 *
 * No widgets here, so tests/updater_test.cpp can drive the whole flow.
 */
class Updater : public QObject
{
    Q_OBJECT

public:
    explicit Updater(QObject* parent = nullptr);

    /// Asks GitHub for the latest stable release. Emits updateAvailable,
    /// upToDate or failed.
    void check();

    QString latestVersion() const { return m_version; }
    QString releaseNotes() const { return m_notes; }
    QUrl releasePage() const { return m_pageUrl; }

    /// True when this install can replace itself: it is a packaged build (not
    /// a dev build run from the build tree) and its folder is writable.
    bool canSelfInstall() const;

    /// Downloads the platform's asset, verifies it and installs it over
    /// installTarget(). Emits progress, then installed or failed.
    void downloadAndInstall();

    /// What gets replaced: $APPIMAGE, the Windows app folder or the .app bundle.
    QString installTarget() const { return m_target; }
    void setInstallTarget(const QString& target) { m_target = target; }

    // ── Pieces, public so the test can check them on their own ──────────────
    static QString defaultInstallTarget();
    /// Newer only when both parse as plain x.y.z; a dev build never updates.
    static bool isNewer(const QString& remoteTag, const QString& localVersion);
    static QString assetSuffix();
    /// The hex digest for fileName in a `sha256sum` listing, or empty.
    static QByteArray checksumFor(const QByteArray& sums, const QString& fileName);
    /// Installs a verified download over target. Returns an error, or empty.
    static QString install(const QString& downloaded, const QString& target);
    static QString installAppImage(const QString& file, const QString& target);
    static QString installZip(const QString& zip, const QString& appDir);
    static QString installDmg(const QString& dmg, const QString& bundle);
    /// Removes what the last update set aside (files still in use back then).
    static void cleanupOldFiles(const QString& target = defaultInstallTarget());

    /// Restart once the event loop has ended (see main.cpp), so the new
    /// instance never shares the database with this one.
    static void requestRelaunch();
    static void relaunchIfRequested();

signals:
    void updateAvailable();
    void upToDate();
    void progress(qint64 received, qint64 total);
    void installed();
    void failed(const QString& message);

private:
    void downloadAsset(const QByteArray& expectedSha);

    QNetworkAccessManager m_nam;
    QString m_target;
    QString m_version;
    QString m_notes;
    QUrl m_pageUrl;
    QString m_assetName;
    QUrl m_assetUrl;
    QUrl m_sumsUrl;
};
