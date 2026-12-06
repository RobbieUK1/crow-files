#!/usr/bin/env bash
# crow-files: install.sh in --dry-run mode (phase 6 step 3). A temporary
# HOME and stand-in commands: nothing real is installed, started or changed.
set -euo pipefail
SRC="$1"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/home" "$T/stubs" "$T/elsewhere"
# Stand-ins for everything the installer may call (dry-run only queries them).
for cmd in pacman sudo systemctl makepkg git rclone omanta-switch omarchy crow-files-bar fusermount3; do
    printf '#!/bin/sh\necho "STUB %s $*" >>"%s/calls"\nexit 0\n' "$cmd" "$T" >"$T/stubs/$cmd"
done
printf '#!/bin/sh\necho nautilus.desktop\n' >"$T/stubs/xdg-mime"
chmod +x "$T/stubs/"*
: >"$T/no-mounts"
# Both shapes: with an optional field (as a real one has) and without.
printf '%s\n' '25 1 0:22 / /proc rw,nosuid - proc proc rw' '383 40 0:83 / /x/GoogleDrive rw,nosuid shared:696 - fuse.rclone gdrive: rw' >"$T/drive-mounted"

fails=0
check() { # name, output, expected text...
    local name=$1 out=$2; shift 2
    for want in "$@"; do
        if ! grep -qF -- "$want" <<<"$out"; then
            echo "FAIL ($name): missing: $want"; fails=$((fails + 1))
        fi
    done
}
refuse() {
    local name=$1 out=$2; shift 2
    for bad in "$@"; do
        if grep -qF -- "$bad" <<<"$out"; then
            echo "FAIL ($name): should not show: $bad"; fails=$((fails + 1))
        fi
    done
}
installer() { HOME="$T/home" PATH="$T/stubs:/usr/bin:/bin" CROW_MOUNTINFO="$1" TERM=dumb bash "$2" "${@:3}" 2>&1; }

# 1. From the checkout, no Drive yet: everything offered.
out=$(installer "$T/no-mounts" "$SRC/install.sh" --dry-run)
check fresh "$out" "Using this copy: $SRC" "would run: makepkg -sif" \
    "would run: systemctl --user enable crow-thumbd.service" \
    "would run: systemctl --user restart crow-thumbd.service" \
    "would run: rclone config create gdrive drive scope=drive" \
    "would write $T/home/.config/systemd/user/crow-files-gdrive.service" \
    "would run: systemctl --user enable --now crow-files-gdrive.service" \
    "would run: omanta-switch omanta" "would run: crow-files-bar install" "Crow Files is installed"

# 2. Drive already connected: found and left alone.
out=$(installer "$T/drive-mounted" "$SRC/install.sh" --dry-run)
check drive "$out" "Found: /x/GoogleDrive"
refuse drive "$out" "rclone config create" "crow-files-gdrive.service"

# 3. Run on its own (the one-line install): it downloads the source.
cp "$SRC/install.sh" "$T/elsewhere/install.sh"
out=$(installer "$T/no-mounts" "$T/elsewhere/install.sh" --dry-run)
check download "$out" "Downloading to $T/home/.local/src/crow-files" \
    "would run: git clone --depth 1 https://github.com/RobbieUK1/crow-files.git $T/home/.local/src/crow-files"

# 3b. Run again later: it updates that copy, dropping the version line the
# last build wrote into the PKGBUILD first (or the pull refuses).
mkdir -p "$T/home/.local/src/crow-files/.git"
out=$(installer "$T/no-mounts" "$T/elsewhere/install.sh" --dry-run)
check update "$out" "Updating $T/home/.local/src/crow-files" \
    "would run: git -C $T/home/.local/src/crow-files checkout -- packaging/PKGBUILD" \
    "would run: git -C $T/home/.local/src/crow-files pull --ff-only"
rm -rf "$T/home/.local"

# 4. Uninstall.
out=$(installer "$T/no-mounts" "$SRC/install.sh" --uninstall --dry-run)
check uninstall "$out" "would run: crow-files-bar remove" \
    "would run: systemctl --user disable --now crow-thumbd.service" "would run: sudo pacman -R --noconfirm crow-files" \
    "would run: systemctl --user disable --now crow-github.service" \
    "settings (~/.config/crow-files), Google Drive folder and ~/GitHub were left"

# 5. A dry run changes nothing and runs nothing but queries.
if [ -n "$(find "$T/home" -mindepth 1 -print -quit)" ]; then
    echo "FAIL: the dry run wrote to HOME:"; find "$T/home"; fails=$((fails + 1))
fi
if grep -v -E '^STUB (pacman -Q|rclone listremotes|systemctl --user is-enabled)' "$T/calls" 2>/dev/null | grep -q .; then
    echo "FAIL: the dry run ran:"; cat "$T/calls"; fails=$((fails + 1))
fi

# 6. Wrong option: refused.
if installer "$T/no-mounts" "$SRC/install.sh" --frobnicate >/dev/null; then
    echo "FAIL: an unknown option was accepted"; fails=$((fails + 1))
fi

[ "$fails" = 0 ] && echo "install.sh: all checks passed"
exit "$fails"
