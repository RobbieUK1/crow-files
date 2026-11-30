#pragma once

// crow-files: "is this a folder?" without freezing the window (spec: "Never
// freeze"). On local disks it is an ordinary stat. On a Drive or NAS path
// the stat runs on a throwaway thread and is given `waitMs`; a dead mount
// can block a stat for minutes, so after that the answer is Unknown and the
// caller carries on (opening it as a folder: the folder view then reports
// it unreachable without blocking).

#include <QString>

#include <optional>

namespace crow {

enum class PathKind { Folder, File, Missing, Unknown };

PathKind pathKind(const QString &path, int waitMs = 50);

// Network paths: true for Drive and NAS locations (from /proc/self/mountinfo).
bool isNetworkPath(const QString &path);

// Whether two paths are on the same filesystem, answered from the mount
// table when either is on a network location (no I/O); nullopt otherwise,
// for the caller's own check.
std::optional<bool> sameFilesystemQuick(const QString &a, const QString &b);

} // namespace crow
