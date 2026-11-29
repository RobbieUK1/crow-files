#pragma once

// crow-files: source 2, Google Drive's own thumbnails (spec: "Google Drive
// via rclone").
//
// Sign-in is borrowed from rclone: the remote's token is read from
// rclone.conf and, if it has expired, refreshed in memory with the remote's
// own client ID. rclone.conf is never written. (The running rclone mount
// keeps the token in the file fresh anyway, so it is re-read first.)
//
// Paths are mapped to Drive files by listing each folder once through the
// Drive API: one request gives every child's ID, timestamps and thumbnail
// link. This replaces the spec's "ask rclone first" idea: an rclone command
// refreshes and rewrites rclone.conf when the token has expired, and would
// still not give the thumbnail links.
//
// All calls block and are meant for crow-thumbd's worker threads. Each
// thread gets its own network access manager and a local event loop.

#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QString>

#include <memory>

namespace crow {

struct DriveFile
{
    QString id;
    QString name;
    QString mimeType;
    QString thumbnailLink;
    bool hasThumbnail = false;
    qint64 size = -1;
    QDateTime modified;
    bool isFolder() const { return mimeType == QLatin1String("application/vnd.google-apps.folder"); }
};

class DriveAccount
{
public:
    enum class Status {
        Ok,
        NotFound,    // no such file on Drive (yet)
        NoAuth,      // no usable sign-in: fall back to reading the file
        RateLimited, // Google asked us to slow down: try again later
        Failed,      // network or server trouble: try again later
    };

    // One account per rclone remote, shared by all threads.
    static std::shared_ptr<DriveAccount> forRemote(const QString &remote);
    // Forget every account (tests; or after rclone.conf changes).
    static void resetAll();

    QString remote() const { return m_remote; }

    // `path` is the path inside the remote ("eBay/Photos/a.jpg").
    Status lookup(const QString &path, DriveFile *out, QString *error);
    // The file's thumbnail with its longer edge at most `size` px.
    Status thumbnail(const DriveFile &file, int size, QImage *out, QString *error);
    // Drop cached listings for the folder holding `path`.
    void invalidateFolderOf(const QString &path);

    // Drive's changes feed: the folders (paths in the remote) whose contents
    // changed since the previous call. Only folders this account has looked
    // up are known by path; others are left to the regular rescan. The
    // first call just records where the feed starts and returns nothing.
    Status changedFolders(QStringList *folders, QString *error);

    struct State
    {
        bool signedIn = false;
        QString lastError;
        qint64 apiCalls = 0;
        qint64 thumbnailsFetched = 0;
    };
    State state() const;

    // Endpoints, overridable for tests (CROW_DRIVE_API, CROW_OAUTH_TOKEN_URL).
    static QString apiBase();
    static QString tokenUrl();

private:
    explicit DriveAccount(const QString &remote);

    struct Listing
    {
        QHash<QString, DriveFile> children; // by name as rclone shows it
        QDateTime fetched;
    };

    QString accessToken(QString *error);
    void loadConfig();
    Status listFolder(const QString &folderId, Listing *out, QString *error);
    Status folderId(const QString &folderPath, QString *id, QString *error);
    Status request(const QString &method, const QUrl &url, const QByteArray &body, bool auth,
                   QByteArray *reply, QString *error);
    Status cachedListing(const QString &folderPath, Listing *out, QString *error);

    const QString m_remote;
    mutable QMutex m_mutex; // token, settings, state
    QString m_clientId, m_clientSecret, m_refreshToken, m_rootId, m_teamDrive;
    QString m_accessToken;
    QDateTime m_expiry;
    QDateTime m_backoffUntil;
    State m_state;

    QMutex m_listMutex; // one listing at a time, so two workers don't list the same folder
    QHash<QString, QString> m_folderIds;  // folder path → Drive ID
    QHash<QString, Listing> m_listings;   // folder path → children
    QString m_changesToken;
    QString m_rootRealId; // "root" is an alias; changes report the real ID
};

} // namespace crow
