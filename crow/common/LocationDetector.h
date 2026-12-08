#pragma once

// crow-files: shared by the app and crow-thumbd.
//
// Decides what kind of storage a path lives on, because that decides how
// carefully it must be treated: a local disk can be decoded freely, a NAS
// share or a Google Drive mount must never be read in full on the UI thread
// and gets its own thumbnail policy (spec: "Per-location policies").
//
// Everything is computed from two text inputs, /proc/self/mountinfo and
// rclone.conf, so the tests can feed in made-up tables and never look at the
// real machine. Only the remote names and their "type =" lines are read from
// rclone.conf; tokens in it are ignored here and never written.

#include <QHash>
#include <QList>
#include <memory>
#include <QString>

namespace crow {

enum class LocationKind {
    Local,
    Nas,   // any network share: SMB/CIFS, NFS, SFTP, non-Drive rclone remotes
    Drive, // Google Drive, through an rclone mount
};

QString kindName(LocationKind kind); // "local", "nas", "drive"

struct MountEntry
{
    QString mountPoint;
    QString fsType; // e.g. "ext4", "fuse.rclone", "cifs"
    QString source; // e.g. "/dev/sda1", "gdrive:", "//nas/photos"
};

struct LocationInfo
{
    LocationKind kind = LocationKind::Local;
    QString mountPoint;  // the mount the path is under ("" for URIs)
    QString remote;      // rclone remote name, or the server for network shares
    QString remotePath;  // for rclone: the path inside the remote the mount starts at
    QString description; // human-readable, for status output
    QString path;        // what was classified: the path with shortcuts on local disks followed
};

class LocationDetector
{
public:
    // Reads the live tables: /proc/self/mountinfo and the user's rclone.conf
    // ($RCLONE_CONFIG, else ~/.config/rclone/rclone.conf).
    static LocationDetector fromSystem();

    // For tests: build from given text.
    // `fstab`: what an automount (autofs) point will become once opened, so
    // a network drive not opened since login still counts as one.
    static LocationDetector fromText(const QByteArray &mountInfo, const QByteArray &rcloneConf,
                                     const QByteArray &fstab = {});

    static QList<MountEntry> parseMountInfo(const QByteArray &text);
    // remote name → backend type ("drive", "smb", "crypt", ...)
    static QHash<QString, QString> parseRcloneTypes(const QByteArray &text);
    // Every "key = value" in one remote's section (read only; for the Drive
    // source's sign-in). Empty if the remote isn't there.
    static QHash<QString, QString> parseRcloneSection(const QByteArray &text, const QString &remote);

    // Path or URI (smb://, sftp://, nfs://, google-drive://).
    LocationInfo classify(const QString &pathOrUri) const;

    const QList<MountEntry> &mounts() const { return m_mounts; }

    // The path with symlinks followed, but only on local disks: a shortcut
    // like ~/NAS/Plex -> /run/user/1000/gvfs/smb-share:... is followed, and
    // nothing inside a network mount is ever looked at (lstat/readlink on
    // local disks only). Detectors from fromSystem() do this in classify();
    // ones from fromText() (tests) leave paths as given unless told to.
    QString followLocalLinks(const QString &path) const;
    void setFollowLinks(bool follow) { m_followLinks = follow; }

private:
    bool onNetworkMount(const QString &path) const;

    QList<MountEntry> m_mounts; // sorted longest mount point first
    QHash<QString, QString> m_rcloneTypes;
    bool m_followLinks = false;
    struct LinkCache;
    std::shared_ptr<LinkCache> m_linkCache; // shared by copies; made in fromText()
};

} // namespace crow
