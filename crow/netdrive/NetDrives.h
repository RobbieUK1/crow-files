#pragma once

// crow-files: permanent network drives (spec: "Network drives", phase 8).
//
// A drive is a block of /etc/fstab that Crow Files manages, between
//   # >>> crow-files network drive ID
//   # <<< crow-files network drive ID
// plus its sign-in (an SMB credentials file, a WebDAV secrets block) and its
// folder /mnt/network/ID. This file only turns drives into text and back,
// and checks what may go into that text: no I/O, so the root helper
// (helper.cpp), the owner's command (main.cpp) and the tests share it.

#include <QJsonObject>
#include <QList>
#include <QString>

namespace crow::netdrive {

enum class Kind { Smb, Nfs, Sftp, WebDav };

QString kindName(Kind kind);                  // "smb", "nfs", "sftp", "webdav"
bool kindFromName(const QString &name, Kind *kind);
QString fsType(Kind kind);                    // cifs, nfs, fuse.sshfs, davfs
QString package(Kind kind);                   // cifs-utils, nfs-utils, sshfs, davfs2
QString mountProgram(Kind kind);              // mount.cifs, mount.nfs, sshfs, mount.davfs

struct Drive
{
    QString id;            // [a-z0-9_]{1,40}; its folder is /mnt/network/ID
    Kind kind = Kind::Smb;
    QString name;          // shown in the sidebar
    QString server;        // host name or address; WebDAV: the whole https:// address
    QString path;          // SMB: the share; NFS: the export (/…); SFTP: the folder (may be empty)
    QString user;          // SMB, SFTP, WebDAV
    QString domain;        // SMB, optional
    int port = 0;          // SFTP, optional
    QString identityFile;  // SFTP: the owner's private key (~/.ssh/…)
};

// A drive as JSON ({kind, name, server, path, user, domain, port,
// identityFile}; the id when it has one) and back. *ok is false for an
// unknown kind.
QJsonObject toJson(const Drive &drive);
Drive driveFromJson(const QJsonObject &json, bool *ok);

// Checks everything that goes into fstab and the sign-in files. Returns ""
// when fine, or what's wrong in plain words.
QString problemWith(const Drive &drive);
QString problemWithPassword(Kind kind, const QString &password);

// An id from the name, unlike any in `taken`: "NAS Photos" -> "nas_photos".
QString makeId(const QString &name, const QStringList &taken);

// fstab's escaping: space \040, tab \011, backslash \134.
QString fstabEscape(const QString &text);
QString fstabUnescape(const QString &text);

QString source(const Drive &drive);   // //server/share, server:/export, user@host:path, https://…

struct Owner
{
    uint uid = 0;
    uint gid = 0;
    QString home;
};

// The drive's whole fstab line (one line, no newline).
QString fstabLine(const Drive &drive, const QString &mountPoint, const Owner &owner,
                  const QString &credentialsFile);

// The block for /etc/fstab (with a name and kind comment, so it can be read back).
QString fstabBlock(const Drive &drive, const QString &mountPoint, const Owner &owner,
                   const QString &credentialsFile);

// SMB's credentials file text.
QString smbCredentials(const Drive &drive, const QString &password);
// The davfs2 secrets block for one drive.
QString davfsSecretsBlock(const Drive &drive, const QString &mountPoint, const QString &password);

// The password kept in an SMB credentials file, and in a drive's davfs2
// secrets block ("" when there's none).
QString smbPassword(const QString &credentials);
QString davfsPassword(const QString &secrets, const QString &id);

// The managed drives in an fstab (or secrets) text.
struct Listed
{
    QString id;
    QString name;
    Kind kind = Kind::Smb;
    QString source;      // unescaped
    QString mountPoint;  // unescaped
    Drive drive;         // what the block says, to edit it (no password;
                         // user and domain only in blocks that note them)
};
QList<Listed> listDrives(const QString &fstab);

// Network mounts in fstab that aren't Crow Files' own (the owner's, by hand).
QList<Listed> otherNetworkMounts(const QString &fstab);

// `text` with the block for `id` added at the end / taken out. Adding
// refuses (returns false, *error) when the id or the folder is already in
// the file anywhere; removing reports whether the block was there.
bool withBlock(const QString &text, const QString &id, const QString &block, const QString &mountPoint,
               QString *out, QString *error);
QString withoutBlock(const QString &text, const QString &id, bool *found = nullptr);

QString blockBegin(const QString &id);
QString blockEnd(const QString &id);

// systemd's unit name for a mount folder: /mnt/network/nas_photos ->
// mnt-network-nas_photos (then ".mount" / ".automount").
QString unitName(const QString &mountPoint);

} // namespace crow::netdrive
