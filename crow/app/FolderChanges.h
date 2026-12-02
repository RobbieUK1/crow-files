#pragma once

// crow-files: a finished file operation tells the open Drive and NAS folders
// it touched, so they show the result at once.
//
// omanta relies on GIO's folder monitors to see its own operations land.
// Those never fire for Drive and NAS folders (the fork polls them every
// 10 s instead), so a move on the NAS (one rename, done in a blink) took
// up to 10 s, plus a slow listing, to show in either folder: it looked as
// if nothing had happened, or as if the files were being carried across.

#include "FileOperationTypes.h"

#include <QObject>
#include <QStringList>

namespace crow {

class FolderChanges : public QObject
{
    Q_OBJECT

public:
    static FolderChanges &instance();

    // Every path an operation touched, either side, files and folders.
    static QStringList touchedPaths(const FileOperationRequest &request, const FileOperationResult &result);

    // Announces the paths as written and with local shortcuts followed
    // (~/NAS/Plex/… and /run/user/…/gvfs/… are the same folder).
    void announce(const QStringList &paths);

Q_SIGNALS:
    void touched(const QStringList &paths);
};

} // namespace crow
