#!/usr/bin/env sh
# crow-files: crow-thumbd as a real process on a private session bus:
# starts, makes a thumbnail, answers --status/--pause/--resume, stops on
# SIGTERM. Run under dbus-run-session (see crow/CMakeLists.txt).
set -eu
THUMBD="$1"
T="$(mktemp -d)"
trap 'kill "$PID" "$WATCH" 2>/dev/null || true; rm -rf "$T"' EXIT
WATCH=
export XDG_CACHE_HOME="$T/cache" XDG_CONFIG_HOME="$T/config" XDG_DATA_HOME="$T/data"
mkdir -p "$T/pics" "$XDG_CONFIG_HOME/crow-files"
# Keep GIO to plain local files: no gvfs daemons on the private bus.
export GIO_USE_VFS=local GIO_USE_VOLUME_MONITOR=unix
# A 2x2 red PNG.
python3 -I -c '
import struct, sys, zlib
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
raw = b"".join(b"\x00" + b"\xff\x00\x00" * 2 for _ in range(2))
sys.stdout.buffer.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 2, 8, 2, 0, 0, 0))
    + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
' > "$T/pics/red.png"
printf '[[watch]]\npath = "%s"\nprecache = true\n' "$T/pics" > "$XDG_CONFIG_HOME/crow-files/locations.toml"

"$THUMBD" 2>"$T/log" &
PID=$!

i=0
until "$THUMBD" --status-json >"$T/status" 2>/dev/null && grep -q '"made":1' "$T/status"; do
    i=$((i + 1)); [ $i -lt 100 ] || { echo "never made the thumbnail"; cat "$T/status" "$T/log"; exit 1; }
    sleep 0.1
done
ls "$XDG_CACHE_HOME/thumbnails/normal/"*.png >/dev/null
ls "$XDG_CACHE_HOME/thumbnails/large/"*.png >/dev/null

"$THUMBD" --status | grep -q 'Crow Files thumbnails: idle'
"$THUMBD" --pause | grep -q Paused
"$THUMBD" --status-json | grep -q '"state":"paused"'
"$THUMBD" --resume | grep -q Resumed
"$THUMBD" --status-json | grep -q '"paused":false'

# The top-bar stream: a line now, and one each time the state changes.
"$THUMBD" --watch-json > "$T/watch" &
WATCH=$!
i=0
until grep -q '"state":"idle"' "$T/watch"; do
    i=$((i + 1)); [ $i -lt 50 ] || { echo "no idle line from --watch-json"; cat "$T/watch"; exit 1; }
    sleep 0.1
done
"$THUMBD" --pause >/dev/null
i=0
until grep -q '"state":"paused"' "$T/watch"; do
    i=$((i + 1)); [ $i -lt 50 ] || { echo "no paused line from --watch-json"; cat "$T/watch"; exit 1; }
    sleep 0.1
done
"$THUMBD" --resume >/dev/null

# A second copy notices and leaves.
"$THUMBD" 2>&1 | grep -q 'already running'

kill -TERM "$PID"
i=0
while kill -0 "$PID" 2>/dev/null; do
    i=$((i + 1)); [ $i -lt 50 ] || { echo "did not stop on SIGTERM"; exit 1; }
    sleep 0.1
done
# The stream says so when the service goes away.
i=0
until tail -1 "$T/watch" | grep -q '"state":"stopped"'; do
    i=$((i + 1)); [ $i -lt 50 ] || { echo "no stopped line from --watch-json"; tail -2 "$T/watch"; exit 1; }
    sleep 0.1
done
kill "$WATCH"
test -s "$XDG_DATA_HOME/crow-files/index.sqlite"
echo "crow-thumbd CLI: ok"
