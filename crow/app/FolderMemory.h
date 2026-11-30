#pragma once

// crow-files: what a Drive or NAS folder last contained (spec: "Offline
// handling": an offline location shows as unavailable and its cached
// thumbnails stay visible).
//
// After a network folder lists in full, its rows (names, sizes, dates, types;
// never file contents) are saved under ~/.cache/crow-files/listings/, one
// small file per folder, readable only by the user. When the folder can't be
// reached later, the window shows those rows instead of an empty view, and
// the thumbnail hand-off finds their cached thumbnails by path and date as
// usual. Saving and reading run off the window's thread (local disk only).

#include "FileEntry.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

namespace crow {

struct RememberedFolder
{
    bool found = false;
    QDateTime savedAt;
    QList<FileEntry> entries;
};

// Save in the background (latest call per folder wins).
void rememberFolder(const QString &folder, const QList<FileEntry> &entries);

// Read in the background; `done` runs on the main thread, unless `context`
// (a main-thread object) is gone by then.
void recallFolder(const QString &folder, QObject *context, std::function<void(const RememberedFolder &)> done);

// For tests: wait for saves in progress, and where the files go.
void waitForFolderMemory();
QString folderMemoryDir();

} // namespace crow
