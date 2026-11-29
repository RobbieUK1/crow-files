#pragma once

// crow-files: where the fork keeps its own files (spec: "Configuration files").
// Honours XDG_CONFIG_HOME / XDG_DATA_HOME / XDG_CACHE_HOME, which is also how
// the tests point everything at a temp directory.

#include <QDir>
#include <QStandardPaths>
#include <QString>

namespace crow {

inline QString configDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/crow-files");
}

inline QString dataDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
           + QStringLiteral("/crow-files");
}

inline QString locationsConfigPath() { return configDir() + QStringLiteral("/locations.toml"); }
inline QString indexPath() { return dataDir() + QStringLiteral("/index.sqlite"); }

// "~/x" → "/home/me/x"; anything else is cleaned and returned as is.
inline QString expandHome(const QString &path)
{
    if (path == QLatin1String("~"))
        return QDir::homePath();
    if (path.startsWith(QLatin1String("~/")))
        return QDir::cleanPath(QDir::homePath() + path.mid(1));
    return QDir::cleanPath(path);
}

// D-Bus names for crow-thumbd.
inline constexpr const char *kThumbdService = "io.github.RobbieUK1.CrowFiles.Thumbd";
inline constexpr const char *kThumbdPath = "/io/github/RobbieUK1/CrowFiles/Thumbd";
inline constexpr const char *kThumbdInterface = "io.github.RobbieUK1.CrowFiles.Thumbd";

} // namespace crow
