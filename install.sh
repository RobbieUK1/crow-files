#!/usr/bin/env bash
# Crow Files installer for Omarchy (Arch Linux).
#
#   bash <(curl -fsSL https://raw.githubusercontent.com/RobbieUK1/crow-files/main/install.sh)
#
# Builds and installs the crow-files package, starts background thumbnails,
# finds (or offers to connect) Google Drive through rclone, and offers to make
# Crow Files the default file manager and to put its widget on the bar.
#
#   install.sh               install or update, asking before each optional part
#   install.sh --yes         the same, answering yes to everything
#   install.sh --uninstall   remove it (your settings, Drive folder and ~/GitHub stay)
#   install.sh --dry-run     show what would be done, change nothing
#
# Safe to run again: each part is skipped when it's already done.
set -euo pipefail

REPO_URL="${CROW_REPO_URL:-https://github.com/RobbieUK1/crow-files.git}"
SRC_DIR="${CROW_SRC_DIR:-$HOME/.local/src/crow-files}"
DRIVE_DIR="${CROW_DRIVE_DIR:-$HOME/GoogleDrive}"
DRIVE_UNIT="crow-files-gdrive.service"

YES=0 DRY=0 MODE=install
for arg in "$@"; do
    case "$arg" in
    --yes | -y) YES=1 ;;
    --dry-run) DRY=1 ;;
    --uninstall) MODE=uninstall ;;
    -h | --help) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "Unknown option: $arg (try --help)" >&2; exit 2 ;;
    esac
done

bold=$(tput bold 2>/dev/null || true) dim=$(tput dim 2>/dev/null || true) off=$(tput sgr0 2>/dev/null || true)
step() { printf '\n%s==> %s%s\n' "$bold" "$*" "$off"; }
say() { printf '    %s\n' "$*"; }
fail() { printf '\n%sCrow Files installer: %s%s\n' "$bold" "$*" "$off" >&2; exit 1; }

# Every change goes through here, so --dry-run shows it instead.
run() {
    if [ "$DRY" = 1 ]; then
        printf '    %swould run:%s %s\n' "$dim" "$off" "$*"
    else
        "$@"
    fi
}

# Questions come from the terminal, even when the script itself arrives on stdin.
ask() {
    local answer
    if [ "$YES" = 1 ]; then return 0; fi
    if [ "$DRY" = 1 ] || ! { : </dev/tty; } 2>/dev/null; then
        say "$1 [Y/n] (no terminal to ask: yes)"
        return 0
    fi
    read -r -p "    $1 [Y/n] " answer </dev/tty || answer=n
    case "$answer" in "" | [Yy]*) return 0 ;; *) return 1 ;; esac
}

have() { command -v "$1" >/dev/null 2>&1; }

[ "$(id -u)" != 0 ] || fail "run this as yourself, not with sudo (it asks for your password when it needs it)."
have pacman || fail "this needs Arch Linux (Omarchy): pacman wasn't found."

# ---- uninstall ----------------------------------------------------------------

if [ "$MODE" = uninstall ]; then
    step "Removing Crow Files"
    if have crow-files-bar; then run crow-files-bar remove || true; fi
    if have omanta-switch && [ "$(xdg-mime query default inode/directory 2>/dev/null)" = omanta.desktop ]; then
        run omanta-switch nautilus || true
    fi
    run systemctl --user disable --now crow-thumbd.service 2>/dev/null || true
    run systemctl --user disable --now crow-github.service 2>/dev/null || true
    if pacman -Q crow-files >/dev/null 2>&1; then run sudo pacman -R --noconfirm crow-files; fi
    say "Done. Your settings (~/.config/crow-files), Google Drive folder and ~/GitHub were left as they were."
    exit 0
fi

# ---- 1. the package -------------------------------------------------------------

started=$(date +%s)
step "1/5  Getting Crow Files"
here=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" 2>/dev/null && pwd || true)
if [ -n "$here" ] && [ -f "$here/packaging/PKGBUILD" ] && [ -d "$here/.git" ]; then
    SRC_DIR="$here"
    say "Using this copy: $SRC_DIR"
else
    have git || run sudo pacman -S --needed --noconfirm git
    if [ -d "$SRC_DIR/.git" ]; then
        say "Updating $SRC_DIR"
        # Each build rewrites the version line in the PKGBUILD; drop that
        # first, or the update refuses to overwrite it.
        run git -C "$SRC_DIR" checkout -- packaging/PKGBUILD
        run git -C "$SRC_DIR" pull --ff-only
    else
        say "Downloading to $SRC_DIR"
        run mkdir -p "$(dirname "$SRC_DIR")"
        run git clone --depth 1 "$REPO_URL" "$SRC_DIR" \
            || fail "couldn't download Crow Files from $REPO_URL."
    fi
fi

step "2/5  Building and installing (a few minutes)"
run sudo pacman -S --needed --noconfirm base-devel
# makepkg -s installs what's needed to build; -i installs the result. With a
# terminal, pacman may ask (to replace another omanta, say); without one, or
# with --yes, it takes its defaults.
if [ "$DRY" = 1 ]; then
    run makepkg -sif "(in $SRC_DIR/packaging)"
elif [ "$YES" = 0 ] && { : </dev/tty; } 2>/dev/null; then
    ( cd "$SRC_DIR/packaging" && makepkg -sif </dev/tty )
else
    ( cd "$SRC_DIR/packaging" && makepkg -sif --noconfirm </dev/null )
fi

# ---- 2. background thumbnails -------------------------------------------------------

step "3/5  Background thumbnails"
run systemctl --user daemon-reload
run systemctl --user enable crow-thumbd.service
# Restart, not just start: on an update the one already running is the old
# version, and "start" leaves a running service as it is.
run systemctl --user restart crow-thumbd.service
say "Running. Watched folders can be added in Preferences (Ctrl + ,)."
# GitHub projects: switched on in Preferences, never here. On an update, a
# helper that's already on is restarted so it runs the new version.
if systemctl --user is-enabled --quiet crow-github.service 2>/dev/null; then
    run systemctl --user restart crow-github.service
    say "GitHub projects helper restarted on the new version."
fi

# ---- 3. Google Drive ------------------------------------------------------------------

step "4/5  Google Drive"
# mountinfo: the type follows the "-" (optional fields before it vary).
drive_mount=$(awk '{ for (i = 7; i < NF; i++) if ($i == "-") { if ($(i + 1) == "fuse.rclone") { print $5; exit } break } }' "${CROW_MOUNTINFO:-/proc/self/mountinfo}" 2>/dev/null || true)
if [ -n "$drive_mount" ]; then
    say "Found: $drive_mount. Its thumbnails come straight from Google, so pictures show without downloading them."
elif ask "No Google Drive folder found. Connect Google Drive now (you sign in in your browser)?"; then
    have rclone || run sudo pacman -S --needed --noconfirm rclone
    remote=""
    if have rclone; then
        remote=$(rclone listremotes --long 2>/dev/null | awk '$2 == "drive" { sub(":$", "", $1); print $1; exit }')
    fi
    if [ -z "$remote" ]; then
        remote=gdrive
        say "A browser window opens: sign in to Google and allow access."
        run rclone config create "$remote" drive scope=drive
    else
        say "Using your rclone remote \"$remote\"."
    fi
    run mkdir -p "$DRIVE_DIR" "$HOME/.config/systemd/user"
    unit="$HOME/.config/systemd/user/$DRIVE_UNIT"
    if [ -e "$unit" ]; then
        say "$unit already exists; leaving it as it is."
    elif [ "$DRY" = 1 ]; then
        say "would write $unit (rclone mount $remote: $DRIVE_DIR)"
    else
        # The settings Crow Files is tuned for: a full local cache, so a
        # picture opened once opens at once afterwards.
        cat >"$unit" <<EOF
[Unit]
Description=Google Drive folder via rclone (set up by Crow Files)
Wants=network-online.target
After=network-online.target

[Service]
Type=notify
ExecStart=/usr/bin/rclone mount $remote: $DRIVE_DIR --cache-dir=%h/.cache/rclone --vfs-cache-mode=full --vfs-cache-max-size=5G --vfs-cache-max-age=24h --vfs-cache-min-free-space=2G
ExecStop=/usr/bin/fusermount3 -u $DRIVE_DIR
Restart=on-failure
RestartSec=15
TimeoutStartSec=90
TimeoutStopSec=120

[Install]
WantedBy=default.target
EOF
    fi
    run systemctl --user daemon-reload
    run systemctl --user enable --now "$DRIVE_UNIT"
    say "Google Drive is in $DRIVE_DIR."
else
    say "Skipped. Run this installer again any time to connect it."
fi

# ---- 4. default file manager and the bar ----------------------------------------------

step "5/5  Finishing touches"
if have omanta-switch; then
    if [ "$(xdg-mime query default inode/directory 2>/dev/null)" = omanta.desktop ]; then
        say "Crow Files is already your file manager."
    elif ask "Make Crow Files your file manager (folders, downloads, Super+Shift+F)? You can switch back in Preferences."; then
        run omanta-switch omanta
    fi
fi
if have omarchy && have crow-files-bar; then
    if grep -q '"io.github.robbieuk1.crow-thumbnails"' "$HOME/.config/omarchy/shell.json" 2>/dev/null; then
        say "The thumbnails widget is already on the bar."
    elif ask "Put the thumbnails widget on the Omarchy bar? (your bar settings are backed up first)"; then
        run crow-files-bar install || say "The bar widget couldn't be added; Preferences can try again."
    fi
fi

took=$(( $(date +%s) - started ))
step "Crow Files is installed ($((took / 60)) min $((took % 60)) s)"
say "Open it with Super + Shift + F, or from the app launcher."
if pgrep -x omanta >/dev/null 2>&1; then
    say "Crow Files is open: close every window and open it again to use this version."
fi
say "Settings: Ctrl + , in Crow Files. To remove it: install.sh --uninstall"
