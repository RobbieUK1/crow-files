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
};

class LocationDetector
{
public:
    // Reads the live tables: /proc/self/mountinfo and the user's rclone.conf
    // ($RCLONE_CONFIG, else ~/.config/rclone/rclone.conf).
    static LocationDetector fromSystem();

    // For tests: build from given text.
    static LocationDetector fromText(const QByteArray &mountInfo, const QByteArray &rcloneConf);

    static QList<MountEntry> parseMountInfo(const QByteArray &text);
    // remote name → backend type ("drive", "smb", "crypt", ...)
    static QHash<QString, QString> parseRcloneTypes(const QByteArray &text);
    // Every "key = value" in one remote's section (read only; for the Drive
    // source's sign-in). Empty if the remote isn't there.
    static QHash<QString, QString> parseRcloneSection(const QByteArray &text, const QString &remote);

    // Path or URI (smb://, sftp://, nfs://, google-drive://).
    LocationInfo classify(const QString &pathOrUri) const;

    const QList<MountEntry> &mounts() const { return m_mounts; }

private:
    QList<MountEntry> m_mounts; // sorted longest mount point first
    QHash<QString, QString> m_rcloneTypes;
};

} // namespace crow
