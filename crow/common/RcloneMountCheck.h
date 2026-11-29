#pragma once

// crow-files: "Mount health check" (spec: Google Drive via rclone). Looks at
// how a running rclone mount was started and warns about settings that make
// browsing and thumbnails slow, with the flag to use instead.

#include <QString>
#include <QStringList>

namespace crow {

struct MountAdvice
{
    bool found = false;     // the rclone process for this mount was found
    QStringList warnings;   // plain-language problems, each with a fix
};

// From an rclone command line (argv). Pure, for tests.
MountAdvice adviseRcloneMount(const QStringList &argv);
// Finds the running "rclone mount ... MOUNTPOINT" in /proc and advises on it.
MountAdvice checkRcloneMount(const QString &mountPoint);

// "5m", "1h30m", "90s", "2h" → seconds; -1 if not understood.
qint64 parseRcloneDuration(const QString &text);

} // namespace crow
