#pragma once

// crow-files: all of Crow Files' settings as one file (spec: "All Crow Files
// settings can be exported and imported as one file"; phase 6 step 2).
//
// The file is JSON: { "format": "crow-files-settings", "version": 1,
// "created": ISO date, "files": { "<name>": "<the file's text>" } }, so it
// can be read, and each setting file stays exactly as written (comments
// included). Names: crow-files/settings.toml, menus.toml, sidebar.toml,
// locations.toml; omanta/settings, starred, servers; gtk-3.0/bookmarks.
//
// Import checks everything first (the fork's TOML files are parsed) and
// changes nothing when any part is wrong. Each file it replaces is kept as
// "<file>.before-import". Every store watches its file, so the import takes
// effect at once. Reading and writing happen off the UI thread: the chosen
// file may be on Google Drive or the NAS.

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantMap>

namespace crow {

class SettingsBackup : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    static SettingsBackup &instance();
    // name → where that file lives here.
    explicit SettingsBackup(const QHash<QString, QString> &files, QObject *parent = nullptr);

    bool busy() const { return m_busy; }

    // Where an export goes by default: ~/Documents/Crow Files settings
    // YYYY-MM-DD.json (or the home folder without a Documents folder).
    Q_INVOKABLE QString suggestedExportPath() const;
    // Starts; `finished` says how it went.
    Q_INVOKABLE void exportTo(const QString &path);
    // The newest export in Documents or Downloads, through `found` ("" = none).
    Q_INVOKABLE void findLatest();
    Q_INVOKABLE void importFrom(const QString &path);

    // The work itself, for tests (and the worker thread).
    static QByteArray makeExport(const QHash<QString, QString> &files, QString *error);
    // On success returns the names written, else sets *error and writes nothing.
    static QStringList applyImport(const QByteArray &bundle, const QHash<QString, QString> &files, QString *error);

Q_SIGNALS:
    void finished(bool ok, const QString &message);
    void found(const QString &path);
    void busyChanged();

private:
    void setBusy(bool busy);

    QHash<QString, QString> m_files;
    bool m_busy = false;
};

} // namespace crow
