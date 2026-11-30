#pragma once

// crow-files: one-off repair of thumbnails saved before the fix in
// ThumbnailCache::savePng. Those carry Thumb::URI as a compressed zTXt
// chunk, which GLib's thumbnail check (GNOME Files) doesn't read, so GNOME
// treated them as invalid and made its own (on Drive, by downloading the
// photo). Repairing re-saves them with plain text: the picture is unchanged
// and nothing is read from the original files.
//
// Only thumbnails omanta or Crow Files wrote ("Software" = omanta) are
// touched. Blocking: run it off the main thread.

#include <QString>

namespace crow {

struct CacheRepairResult
{
    int checked = 0;
    int repaired = 0;
    int failed = 0;
};

// `thumbnailRoot` is ~/.cache/thumbnails (normal, large, ... and fail/omanta).
CacheRepairResult repairPngText(const QString &thumbnailRoot);

} // namespace crow
