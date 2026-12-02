#pragma once

// crow-files: ~/.config/crow-files/locations.toml (spec: "Per-location
// policies", "Configuration files"). Thumbnail policies per kind of storage,
// the watched folders, and the pause-all switch.

#include "LocationDetector.h"

#include <QList>
#include <QString>

#include <array>
#include <optional>

namespace crow {

struct LocationPolicy
{
    int parallelJobs = 1;
    qint64 maxDecodeBytes = 0; // 0 = no limit on a full decode
    bool precacheWatched = false; // crawl watched folders in the background
    int pollMinutes = 0;          // rescan watched folders this often (0 = never)
};

struct WatchedFolder
{
    QString path;                 // absolute, ~ expanded
    bool recursive = true;
    bool paused = false;
    std::optional<bool> precache; // overrides the location's precacheWatched
    bool lowPriority = false;     // "whole location" crawl, at the lowest rate
};

struct LocationsConfig
{
    bool paused = false;
    QList<int> sizes { 128, 256 }; // cache sizes made in the background
    std::array<LocationPolicy, 3> policies; // indexed by LocationKind
    QList<WatchedFolder> watches;

    const LocationPolicy &policy(LocationKind kind) const { return policies[size_t(kind)]; }
    bool crawls(const WatchedFolder &watch, LocationKind kind) const
    {
        return !watch.paused && watch.precache.value_or(policy(kind).precacheWatched);
    }

    static LocationsConfig defaults();

    // Parses TOML. On failure returns false and sets *error to a message
    // starting "line N:" where the line is known; *out is left untouched.
    static bool parse(const QByteArray &text, LocationsConfig *out, QString *error);

    // The commented file written on first run, so there is something to edit.
    static QByteArray templateText();
};

} // namespace crow
