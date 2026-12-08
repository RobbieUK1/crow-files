#pragma once

// crow-files: the window's side of permanent network drives (spec: "Network
// drives", phase 8 step 2). Everything goes through the crow-netdrive
// command in its own process (it asks for the admin password itself, through
// pkexec): the window never waits on a server or reads /etc.

#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

namespace crow {

class NetworkDrives : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    // [{ id, name, kind, source, mountPoint, connected, drive: { kind, name,
    // server, path, user, domain, port, identityFile } }]: the drives added here.
    Q_PROPERTY(QVariantList drives READ drives NOTIFY changed)
    // Network mounts in /etc/fstab set up by hand (shown, not managed).
    Q_PROPERTY(QVariantList others READ others NOTIFY changed)
    // SSH private keys (with a .pub beside them) for SFTP.
    Q_PROPERTY(QStringList sshKeys READ sshKeys NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    static NetworkDrives &instance();
    explicit NetworkDrives(QObject *parent = nullptr);

    bool available() const;
    QVariantList drives() const { return m_drives; }
    QVariantList others() const { return m_others; }
    QStringList sshKeys() const { return m_keys; }
    bool busy() const { return m_job != nullptr; }

    // CROW_NETDRIVE_BIN, the one built beside this app, or crow-netdrive on PATH.
    static QString program();

    // Reads the list again (in the background); `changed` when it's in.
    Q_INVOKABLE void refresh();
    // The id of the drive whose folder `path` is ("" when none).
    Q_INVOKABLE QString driveAt(const QString &path) const;
    // Asks an SMB server for its shares; answers with `sharesFound`.
    Q_INVOKABLE void findShares(const QString &server, const QString &user, const QString &password);
    // Adds a drive ({ kind, name, server, path, user, domain, port,
    // identityFile }); answers with `finished("add", …)`.
    Q_INVOKABLE void add(const QVariantMap &drive, const QString &password);
    // Changes one in place (an empty password keeps the saved one); answers
    // with `finished("edit", …)`.
    Q_INVOKABLE void edit(const QString &id, const QVariantMap &drive, const QString &password);
    // Removes one; answers with `finished("remove", …)`.
    Q_INVOKABLE void remove(const QString &id);
    // Any view can ask for the Add Network Drive dialog (or, with an id, the
    // same dialog to change that drive); the window opens it.
    Q_INVOKABLE void requestAdd() { Q_EMIT addRequested(); }
    Q_INVOKABLE void requestEdit(const QString &id) { Q_EMIT editRequested(id); }

Q_SIGNALS:
    void changed();
    void addRequested();
    void editRequested(const QString &id);
    void busyChanged();
    void sharesFound(const QStringList &shares, const QString &error);
    // ok, or why not (in plain words); the drive's folder when added.
    void finished(const QString &action, bool ok, const QString &error, const QString &mountPoint, bool cancelled);

private:
    QProcess *start(const QStringList &args, const QByteArray &input);
    // add, edit and remove: one at a time, answered with `finished`.
    void runJob(const QString &action, const QStringList &args, const QByteArray &input);

    QVariantList m_drives;
    QVariantList m_others;
    QStringList m_keys;
    QPointer<QProcess> m_list;
    QPointer<QProcess> m_shares;
    QProcess *m_job = nullptr;
};

} // namespace crow
