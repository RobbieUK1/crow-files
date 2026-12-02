#include "SettingsBackup.h"

#include "Appearance.h"
#include "CrowControl.h"
#include "CrowPaths.h"
#include "LocationsConfig.h"
#include "MenuLayout.h"
#include "SidebarLayout.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>

namespace crow {

namespace {

constexpr const char *kFormat = "crow-files-settings";
constexpr int kVersion = 1;
constexpr qint64 kMaxBundle = 16 * 1024 * 1024;
constexpr qint64 kMaxFile = 4 * 1024 * 1024;

QString omantaFile(const char *env, const QString &rest)
{
    const QString override = qEnvironmentVariable(env);
    return override.isEmpty() ? QDir::homePath() + rest : override;
}

// The fork's own files are checked before anything is written.
bool valid(const QString &name, const QByteArray &text, QString *why)
{
    if (name == QLatin1String("crow-files/settings.toml")) {
        AppearanceValues v;
        return AppearanceValues::parse(text, &v, why);
    }
    if (name == QLatin1String("crow-files/menus.toml")) {
        MenuConfig c;
        return MenuConfig::parse(text, &c, why);
    }
    if (name == QLatin1String("crow-files/sidebar.toml")) {
        SidebarConfig c;
        return SidebarConfig::parse(text, &c, why);
    }
    if (name == QLatin1String("crow-files/locations.toml")) {
        LocationsConfig c;
        return LocationsConfig::parse(text, &c, why);
    }
    return true;
}

} // namespace

SettingsBackup &SettingsBackup::instance()
{
    static SettingsBackup *backup = [] {
        // Each path as its own store finds it, test overrides included.
        const QHash<QString, QString> files {
            { QStringLiteral("crow-files/settings.toml"), Appearance::instance().path() },
            { QStringLiteral("crow-files/menus.toml"), MenuLayout::instance().path() },
            { QStringLiteral("crow-files/sidebar.toml"), SidebarLayout::instance().path() },
            { QStringLiteral("crow-files/locations.toml"), CrowControl::instance().locationsPath() },
            { QStringLiteral("omanta/settings"), omantaFile("OMANTA_SETTINGS_FILE", QStringLiteral("/.config/omanta/settings")) },
            { QStringLiteral("omanta/starred"), omantaFile("OMANTA_STARRED_FILE", QStringLiteral("/.config/omanta/starred")) },
            { QStringLiteral("omanta/servers"), omantaFile("OMANTA_SERVERS_FILE", QStringLiteral("/.config/omanta/servers")) },
            { QStringLiteral("gtk-3.0/bookmarks"), omantaFile("OMANTA_BOOKMARKS_FILE", QStringLiteral("/.config/gtk-3.0/bookmarks")) },
        };
        return new SettingsBackup(files);
    }();
    return *backup;
}

SettingsBackup::SettingsBackup(const QHash<QString, QString> &files, QObject *parent)
    : QObject(parent)
    , m_files(files)
{
}

void SettingsBackup::setBusy(bool busy)
{
    if (busy == m_busy)
        return;
    m_busy = busy;
    Q_EMIT busyChanged();
}

QByteArray SettingsBackup::makeExport(const QHash<QString, QString> &files, QString *error)
{
    QJsonObject contents;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        QFile file(it.value());
        if (!file.exists())
            continue; // never made: nothing to keep
        if (!file.open(QIODevice::ReadOnly)) {
            *error = QStringLiteral("Couldn't read %1.").arg(it.value());
            return {};
        }
        contents.insert(it.key(), QString::fromUtf8(file.read(kMaxFile)));
    }
    QJsonObject root;
    root.insert(QStringLiteral("format"), QString::fromLatin1(kFormat));
    root.insert(QStringLiteral("version"), kVersion);
    root.insert(QStringLiteral("created"), QDateTime::currentDateTime().toString(Qt::ISODate));
    root.insert(QStringLiteral("files"), contents);
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QStringList SettingsBackup::applyImport(const QByteArray &bundle, const QHash<QString, QString> &files, QString *error)
{
    QJsonParseError parseError;
    const QJsonObject root = QJsonDocument::fromJson(bundle, &parseError).object();
    if (parseError.error != QJsonParseError::NoError || root.value(QStringLiteral("format")).toString() != QLatin1String(kFormat)) {
        *error = QStringLiteral("That isn't a Crow Files settings file.");
        return {};
    }
    if (root.value(QStringLiteral("version")).toInt() > kVersion) {
        *error = QStringLiteral("That file comes from a newer Crow Files; update this one first.");
        return {};
    }
    const QJsonObject contents = root.value(QStringLiteral("files")).toObject();
    // Everything is checked before anything is written.
    QHash<QString, QByteArray> incoming;
    for (auto it = contents.constBegin(); it != contents.constEnd(); ++it) {
        if (!files.contains(it.key()))
            continue; // from a later version: left out
        const QByteArray text = it.value().toString().toUtf8();
        QString why;
        if (!valid(it.key(), text, &why)) {
            *error = QStringLiteral("%1 in that file has a mistake (%2); nothing was changed.")
                         .arg(QFileInfo(it.key()).fileName(), why);
            return {};
        }
        incoming.insert(it.key(), text);
    }
    if (incoming.isEmpty()) {
        *error = QStringLiteral("That file has no settings in it.");
        return {};
    }
    QStringList written;
    for (auto it = incoming.cbegin(); it != incoming.cend(); ++it) {
        const QString path = files.value(it.key());
        QFile current(path);
        if (current.open(QIODevice::ReadOnly)) {
            const QByteArray before = current.readAll();
            current.close();
            if (before == it.value())
                continue; // already so
            QFile::remove(path + QStringLiteral(".before-import"));
            if (!QFile::copy(path, path + QStringLiteral(".before-import"))) {
                *error = QStringLiteral("Couldn't keep a copy of %1, so it wasn't replaced.").arg(path);
                return written;
            }
        }
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(it.value()) != it.value().size() || !out.commit()) {
            *error = QStringLiteral("Couldn't write %1: %2").arg(path, out.errorString());
            return written;
        }
        written << it.key();
    }
    written.sort();
    return written;
}

// CROW_BACKUP_DIR: tests and the sandbox export to, and look in, their own
// folder, never the real Documents.
static QString backupDirOverride()
{
    return qEnvironmentVariable("CROW_BACKUP_DIR");
}

QString SettingsBackup::suggestedExportPath() const
{
    QString dir = backupDirOverride();
    if (!dir.isEmpty())
        QDir().mkpath(dir);
    else
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty() || !QFileInfo(dir).isDir())
        dir = QDir::homePath();
    return dir + QStringLiteral("/Crow Files settings %1.json").arg(QDate::currentDate().toString(Qt::ISODate));
}

void SettingsBackup::exportTo(const QString &where)
{
    if (m_busy)
        return;
    setBusy(true);
    const QString path = expandHome(where.trimmed());
    const QHash<QString, QString> files = m_files;
    QPointer<SettingsBackup> self(this);
    QThreadPool::globalInstance()->start([self, path, files] {
        QString error;
        bool ok = false;
        const QByteArray bundle = makeExport(files, &error);
        if (error.isEmpty()) {
            QSaveFile out(path);
            ok = out.open(QIODevice::WriteOnly) && out.write(bundle) == bundle.size() && out.commit();
            if (!ok)
                error = QStringLiteral("Couldn't save %1: %2").arg(path, out.errorString());
        }
        const QString message = ok ? QStringLiteral("Saved to %1").arg(path) : error;
        QMetaObject::invokeMethod(qApp, [self, ok, message] {
            if (!self)
                return;
            self->setBusy(false);
            Q_EMIT self->finished(ok, message);
        });
    });
}

void SettingsBackup::findLatest()
{
    const QStringList dirs = !backupDirOverride().isEmpty()
        ? QStringList { backupDirOverride() }
        : QStringList { QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
                        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
                        QDir::homePath() };
    QPointer<SettingsBackup> self(this);
    QThreadPool::globalInstance()->start([self, dirs] {
        QFileInfo best;
        for (const QString &dir : dirs) {
            if (dir.isEmpty())
                continue;
            const QFileInfoList found = QDir(dir).entryInfoList({ QStringLiteral("Crow Files settings*.json") }, QDir::Files);
            for (const QFileInfo &f : found)
                if (!best.exists() || f.lastModified() > best.lastModified())
                    best = f;
        }
        const QString path = best.exists() ? best.absoluteFilePath() : QString();
        QMetaObject::invokeMethod(qApp, [self, path] {
            if (self)
                Q_EMIT self->found(path);
        });
    });
}

void SettingsBackup::importFrom(const QString &where)
{
    if (m_busy)
        return;
    setBusy(true);
    const QString path = expandHome(where.trimmed());
    const QHash<QString, QString> files = m_files;
    QPointer<SettingsBackup> self(this);
    QThreadPool::globalInstance()->start([self, path, files] {
        QString error;
        QStringList written;
        QFile in(path);
        if (!in.open(QIODevice::ReadOnly))
            error = QStringLiteral("Couldn't open %1.").arg(path);
        else if (in.size() > kMaxBundle)
            error = QStringLiteral("That file is too big to be a Crow Files settings file.");
        else
            written = applyImport(in.readAll(), files, &error);
        const bool ok = error.isEmpty();
        const QString message = !ok ? error
            : written.isEmpty() ? QStringLiteral("Your settings already match that file; nothing changed.")
                                : QStringLiteral("Imported %1 settings files. The ones replaced were kept with “.before-import” added to their names.")
                                      .arg(written.size());
        QMetaObject::invokeMethod(qApp, [self, ok, message] {
            if (!self)
                return;
            self->setBusy(false);
            Q_EMIT self->finished(ok, message);
        });
    });
}

} // namespace crow
