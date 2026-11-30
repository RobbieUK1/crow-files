#pragma once

// crow-files: thumbnails for Drive and NAS folders come from crow-thumbd,
// never from decoding the file in the window (spec: "Hand off, don't
// decode").
//
// For a file on a network location the app:
//   1. reads the shared cache, checked against the version the listing
//      reported, so nothing on the slow mount is touched;
//   2. otherwise asks crow-thumbd to do it first (Prioritise, over D-Bus)
//      and waits for its Ready signal, showing the file's icon meanwhile;
//   3. gives up (shows the icon) on Unavailable, when the service isn't
//      running, or after two minutes.
// Local files are untouched: omanta's own thumbnailer handles them.

#include "ThumbnailProvider.h"

#include <QImage>
#include <QString>

class QQuickImageResponse;

namespace crow {

// Hooks the above into omanta's ThumbnailProvider. Call once, from the main
// thread, after the QGuiApplication exists.
void installThumbnailHandoff();

// The handoff's answer for one request, or nullptr for "not mine" (a local
// file, or a URI): omanta's own path then takes it.
QQuickImageResponse *handoffResponse(const QString &path, const ThumbnailCache::Version &expected, int size);

// A cached thumbnail of this version of the file, at `bucket` or larger
// (scaled down), read without touching the file itself. Null if none.
QImage readCachedThumbnail(const QString &path, const ThumbnailCache::Version &expected, int bucket);

} // namespace crow
