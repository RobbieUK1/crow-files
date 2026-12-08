# Crow Files — Spec (fork of omanta)

Nov 29, 2026 · Robert Brewster · v2: rewritten as a fork of [omanta](https://github.com/28allday/omanta)

## Overview and goals

Crow Files (working title) is a personal fork of **omanta**, a Qt file manager built for Omarchy as a drop-in replacement for Nautilus. omanta already provides the file manager itself: views, tabs, file operations with undo, Omarchy theme following, SMB/SFTP, custom actions and a file chooser. This fork adds the things only I need.

The fork exists to deliver five things no current option combines:

1. **Reliable thumbnails on slow storage.** Google Drive mounted through rclone and NAS shares (SMB/NFS) get thumbnails automatically, cached in the background, without blocking browsing. *Not in omanta: this is the main new work.*
2. **Fully editable context menus.** Every item, built-in or custom, can be added, removed, reordered, renamed, re-iconed, grouped and made conditional, from a built-in editor. *omanta has custom TOML actions that can be switched off; the rest is new.*
3. **Fully editable sidebar.** Sections, entries, order, icons and visibility are all under my control. *omanta can reorder bookmarks; the rest is new.*
4. **Real control over size.** Ctrl + / Ctrl − scales icons **and text** together in every window, and the sidebar can be resized. *omanta scales icons only (list and grid separately); text scaling is new. (Per-area fine-tuning was dropped on 2026-12-01.)*
5. **Theme following.** Match the active Omarchy theme and change live. *Already done in omanta; keep it working and add an OLED mode (true-black backgrounds). (Fallback themes and overrides were dropped on 2026-12-01.)*

The target user is one power user on Omarchy (Hyprland, Wayland) with a UGREEN NAS and a Google Drive rclone mount full of product photos. The owner has no coding experience: all code is written by AI agents, and the owner tests each step on the real machine.

## Fork principles

- **Change as little of omanta as possible.** Put new work in new files. Where an omanta file has to change, keep the edit small (a hook or a call into new code) so upstream updates merge cleanly.
- **Keep a list of touched upstream files** in `FORK.md`, with one line per file saying why it was changed. Update it in the same commit as the change.
- **Merge upstream regularly**, about once a month or when omanta ships a release, from a remote named `upstream`. omanta's own test suite must still pass after every merge.
- **Keep the MIT licence and omanta's copyright notice.** Add Crow Files' own copyright line beside it.
- **Don't send changes upstream** unless the owner asks. This fork is personal.

Principles carried over from v1:

- **The UI never waits on the network.** No folder listing, thumbnail or metadata read on a mount may block the main thread.
- **Never lose data.** Deletes go to trash by default, and every file operation can be undone or safely cancelled. omanta already does this; keep it that way.
- **Standards where they exist.** Freedesktop thumbnail cache, trash, MIME and `.desktop` handling.
- **Custom actions are configuration, not plugins.** No plugin system.

Not in v1: a plugin API, Windows or macOS builds, X11-specific features, a previewer beyond thumbnails and omanta's existing Sushi preview. (omanta's portal file chooser comes with the fork and stays.)

## Tech stack

The fork uses omanta's stack. This replaces v1's Rust/GTK4 plan.

| Layer | Choice | Notes |
| --- | --- | --- |
| Language | C++ (omanta's standard) | Same toolchain for the app and the thumbnail service |
| UI | Qt 6 Quick / QML | omanta's UI; new screens follow its patterns and `Colors.qml` tokens |
| File I/O | GIO / GVfs | Already used by omanta: async ops, trash, mounts, SMB/SFTP |
| Build | CMake + Ninja via `./bin/build`, tests via `./bin/test` (ctest) | omanta's scripts |
| Thumbnail service | New executable in the same repo (`crow-thumbd`), Qt Core + GIO, no UI | Reuses omanta's `ThumbnailCache` code |
| Embedded previews | exiv2 (EXIF thumbnails, RAW previews) | Partial reads only |
| Video / PDF | Existing freedesktop `.thumbnailer` programs (ffmpegthumbnailer, etc.) | omanta already runs these |
| Google API | `QNetworkAccessManager` + Qt OAuth (or plain HTTPS) | Drive thumbnail links |
| Token storage | libsecret (Secret Service keyring) | Never in plain config |
| Index | SQLite via Qt SQL | Queue state, failures, scan times |
| New config files | TOML via toml++ (header-only) | omanta's own mini-parser stays for its action files |
| Packaging | omanta's `packaging/` PKGBUILD, renamed for the fork | Installs in place of omanta |

The agent should confirm current versions of any new library before adding it.

## What omanta already provides (keep working)

These are not rebuilt. Each phase must leave them working, checked by omanta's tests plus the manual checklist:

- List and grid views, tabs, split view, tree view, breadcrumbs, type-ahead, search
- Copy, move, rename, batch rename, trash, delete, with undo/redo, a progress popover and a conflict dialog
- Drag and drop, system clipboard shared with other file managers
- Places sidebar with devices, network shares and bookmarks
- Omarchy theme following, read live from the current theme's `colors.toml`
- Custom actions from `~/.config/omanta/actions/*.toml`
- Freedesktop thumbnail cache (all four sizes, with `Thumb::MTime` checking)
- `org.freedesktop.FileManager1`, the Omarchy toggle-menu switch, the portal file chooser

## Architecture

```
 Crow Files windows (omanta fork)  <── Config files ──>  Theme and zoom
     │  ▲
     │  └── reads ── Thumbnail cache (~/.cache/thumbnails, 4 sizes)
     │                       ▲
     └─ visible files first ─┤ writes          (D-Bus)
                    crow-thumbd  <──  Location detector
                    (priority queue,   (local, NAS or rclone Drive)
                     cheapest source first)
                             │
             ┌───────────────┼────────────────────┐
         Local disk      NAS shares         Google Drive (rclone)
```

`crow-thumbd` is a separate background process that starts with the session and keeps caching when no window is open. Windows ask it, over D-Bus, to prioritise the files they're showing, and they read results from the shared cache. On local disk the app can keep making thumbnails itself, as omanta does now. On Drive and NAS folders it must hand the work to the service and never full-decode files itself.

The location detector (local / NAS / Drive) is shared code used by both the app and the service.

## Thumbnail service (`crow-thumbd`)

**Priority queue**, highest first:

1. Files currently visible in any window.
2. The rest of each open folder.
3. Watched folders, crawled in the background on a schedule.
4. Optionally, whole locations (for example the entire Drive), at the lowest rate.

**Sources, cheapest first.** Try each in order and stop at the first that works:

1. An existing cache entry with matching modification time.
2. The Google Drive server-side thumbnail (Drive files only).
3. An embedded preview from a partial read: EXIF thumbnails in JPEG/HEIC, embedded RAW previews, audio cover art.
4. A full decode: images, PDFs (first page), videos (a frame about 10% in), using omanta's existing render code and `.thumbnailer` programs.

**Cache.** Write to `~/.cache/thumbnails` in the format omanta already writes, so omanta's code, GNOME Files and other apps all reuse it. Failures use omanta's fail-marker scheme. A SQLite index at `~/.local/share/crow-files/index.sqlite` records queue state, failures (retried with backoff) and when each folder was last scanned.

**Per-location policies**, editable in Preferences:

| Setting | Local disk | NAS (SMB/NFS) | Google Drive (rclone) |
| --- | --- | --- | --- |
| Change detection | inotify | Polling | Polling or Drive changes API |
| Default poll interval | n/a | 5 min | 10 min |
| Parallel jobs | 8 | 3 | 2 |
| Max file size for full decode | none | 200 MB | 50 MB |
| Background pre-cache | off | on for watched folders | on for watched folders |

These defaults are starting values to tune. Watched folders can be set per folder or globally, with a pause-all switch.

### Google Drive via rclone

- **Detection.** Read `/proc/self/mountinfo` for `fuse.rclone` mounts and match each one to its remote in `rclone.conf`.
- **File IDs.** Map a local path to a Drive file ID. First try rclone itself (`rclone lsjson` includes an `ID` field for Drive remotes, as does rclone's remote-control API if the mount runs with `--rc`). Only build a custom path-to-ID lookup if that fails.
  - *Decision (phase 1 step 4, 2026-11-29):* use the custom lookup instead. Running an `rclone` command refreshes an expired token and **rewrites `rclone.conf`**, which breaks "never write to rclone.conf"; the remote-control API needs `--rc`, which the mount doesn't use; and neither gives the thumbnail link. Listing each folder once through the Drive API gives every child's ID, modified time and `thumbnailLink` in one request, and is cached for 10 minutes.
- **Server-side thumbnails.** Request the file's `thumbnailLink` from the Drive API. Never download the full file. Fall back to sources 3 and 4 if the API is unavailable.
- **Change detection.** Use the Drive changes feed when signed in, otherwise poll.
- **Mount health check.** Warn if the mount's settings will make browsing slow (no `--vfs-cache-mode`, a very short `--dir-cache-time`) and show suggested flags.

**Sign-in:**

- **Default: reuse rclone's sign-in.** My remote has its own client ID, so read the token from `rclone.conf` and refresh it in memory with the same client. Never write to `rclone.conf`.
- **Fallback: the app's own sign-in.** This needs a Google Cloud project with the Drive API and a "Desktop app" OAuth client. It stays unverified (personal use), with the consent screen in Production, not Testing, because Testing expires refresh tokens after 7 days.
- **Token storage** in the system keyring, never in plain config.
- These Google rules were written from memory. Check Google's current OAuth documentation before setting this up.

### NAS shares (SMB/NFS)

- Detect GVfs SMB mounts and kernel CIFS/NFS mounts, and apply the NAS policy.
- Use polling for change detection, since inotify is unreliable on network filesystems.
- If the NAS goes offline, mark its folders unavailable and keep showing cached thumbnails instead of hanging.

### Top bar module (Omarchy)

- A Waybar `custom` module running `crow-files-status --waybar`, which streams one JSON status line per change.
- **Icon states:** idle, scanning, paused, and a warning state when a location is offline.
- **Tooltip:** files queued, progress, last full scan per watched location, errors.
- **Left click** pauses or resumes. **Right click** opens a menu: Scan now, pause per location, Open Crow Files, Thumbnail settings.
- **Install:** the installer offers to add the module to `~/.config/waybar/config.jsonc` and `style.css`, backing up both files first. The uninstaller removes it cleanly.
- *Decision (phase 1 step 6, 2026-11-29):* this machine's top bar is Omarchy's own shell (Quickshell), not Waybar, so the module is an Omarchy bar-widget plugin (`io.github.robbieuk1.crow-thumbnails`, in `crow/omarchy-plugin/`). It reads `crow-thumbd --watch-json` (one JSON status line per change; `{"state":"stopped"}` while the service is down). `crow-files-bar install` links it into `~/.config/omarchy/plugins/` and places it with `omarchy bar put`; `crow-files-bar remove` takes it off again. Both back up `~/.config/omarchy/shell.json` first. "Pause per location" is not in the menu yet: per-folder pausing is `paused = true` on a `[[watch]]` in `locations.toml`.

## Changes to the browser for slow storage

- **Hand off, don't decode.** In Drive and NAS folders, omanta's in-app thumbnailer must not read whole files. It asks `crow-thumbd` and shows a placeholder until the thumbnail appears.
- **Never freeze.** Confirm with the slow-storage simulation that listing and scrolling a slow mount never blocks the window for more than 100 ms. Fix any omanta code path that does.
  - *Found and fixed (phase 2 step 2, 2026-11-30):* on a frozen mount the window blocked in `QDir::cdUp()` (every "go up"), in `Platform.isNavigable`/`isDir`/`exists` (every folder open), in the inotify watch set up for an open folder, and in the "is it a folder?" check when opening a window. Network paths now get a stat bounded at 50 ms, parents are worked out from the path text, and an open Drive/NAS folder is polled every 10 s instead of watched. `tests/crow/tst_nofreeze.cpp` checks each against a frozen mount; `CROW_STALL_LOG` measures a real session.
  - *Found and fixed (2026-11-30):* listing a Drive folder of PNGs took minutes: asked for a file's full type or its icon, GIO opens and reads the start of any file whose name doesn't settle the type (`.png`: image/png or image/apng?), a download per file on Drive. Drive/NAS listings now ask for the name-based type only and build icons from it (`tst_nofreeze::listingReadsNoFiles`). Search (`SearchModel`) still asks for the full type.
  - Still synchronous: "Open with" looks up the file's type on click (`Platform::contentTypeOf`). One-off and user-initiated; left for later.
- **Offline handling.** An offline NAS or a dead Drive mount shows as unavailable, and its cached thumbnails stay visible.
  - *Built (phase 2 step 3, 2026-11-30):* after a Drive/NAS folder lists in full, its rows (names, sizes, dates, types; never contents) are kept in `~/.cache/crow-files/listings/` (user-only, newest 3000 folders). A listing quiet for 1.5 s shows those rows while it waits; a "couldn't get there" error, or a location that doesn't answer a check within 4 s, makes the folder unavailable: the remembered rows stay (thumbnails come from the cache by path and date), the status bar says so and when they were seen, and the folder reloads by itself once it answers. A location known to be offline isn't listed at all (no more stuck threads). An open folder whose location goes away keeps its rows and says so. A merely slow folder is never given up on. Checks: `tst_nofreeze` (`offlineFolderShowsWhatWasThere`, `frozenLocationShowsOfflineAndRecovers`).
- **Network-safe copies.** Check whether omanta's copies to Drive and NAS write to a temporary name and then rename. If not, add that, plus retry on brief disconnects and a slow-transfer warning.
  - *Checked and built (phase 2 step 4, 2026-11-30):* omanta already copies each file into a hidden `.omanta-copy-…` folder beside its destination and renames it into place only when complete. Added: a file copy to or from Drive/NAS that fails for want of a connection is retried after 2, 5, 15 and 30 s (the progress line says so; Cancel stays instant); temporary folders a failed attempt couldn't remove, including ones created on the far side whose reply was lost, are removed once a retry gets through; Drive/NAS copies and moves under 100 kB/s over 10 s, or with no progress for 20 s, say so on the progress line. Checks: `tests/crow/tst_netcopy.cpp`.
  - Drive's rclone mount uses `--vfs-cache-mode=full`: a copy *to* Drive finishes when written to rclone's local cache, and rclone uploads it afterwards (retrying itself). So "copied" there doesn't yet mean "uploaded". Showing pending uploads would need rclone's remote control enabled: later, with the sidebar indicators.
  - If a copy finally fails while the far end is still down, a temporary folder can be left there (as before).
  - *Found and fixed (2026-12-02):* moves between NAS folders seemed to carry the files through the computer, and a single file seemed not to move at all. The NAS did each move as one rename in a fraction of a second (measured: 60 MB moved in 0.15 s, no network traffic), but omanta relies on folder monitors to see its own operations land, and Drive/NAS folders are polled every 10 s instead, so the result took 10 s or more to show. A finished operation now tells the open Drive/NAS folders it touched (`crow/app/FolderChanges`), which look again at once. Check: `tst_nofreeze::movesShowAtOnceInOpenFolders`.
  - *Then (2026-12-02):* groups were still slowish. Moves went through the `~/NAS` shortcut, so GIO used GVfs's FUSE folder: a 40-file move took 3.3 s. Sent to the share's own path (`crow::directFile`) it takes 1.5 s, close to the NAS's own floor (about 30 ms a rename; sending several at once barely helps, 1.0 s). Pasting a batch onto a Drive/NAS folder checks for clashes with one listing instead of one network check per name (40 files: 20 ms instead of 260 ms, during which the window doesn't answer). Moves between the two shares are a copy and delete through the computer, as in GNOME Files.
- **Sidebar indicators.** Reachability for NAS and Drive entries, and cache progress for watched folders.
  - *Built (phase 2 step 5, 2026-11-30):* each sidebar entry on Drive/NAS shows a faint "•" once its location has answered a check, "offline" (in the error colour) when it doesn't, and a watched folder shows "42%" while crow-thumbd makes its thumbnails ("…" while scanning). Hovering says more (reason, "13,748 of 13,868 ready"). Locations shown are checked every 30 s on a throwaway thread (the window's shared LocationHealth); progress comes from crow-thumbd's status signal, and the service is never started just for this.
  - *Found and fixed:* NAS bookmarks are shortcuts (`~/NAS/Plex` -> `/run/user/1000/gvfs/smb-share:…`). Locations were told apart by path text, so everything under `~/NAS` was treated as local and none of the slow-storage handling applied there. `LocationDetector` now follows shortcuts on local disks (never looking inside a network mount, not even at its top folder).

## Sizing and zoom

omanta already resizes icons with Ctrl +/−/0, keeps separate list and grid sizes, and remembers them after a restart. The fork extends this:

- **Text and icons scale together** in every window, including dialogs, Preferences, the file chooser and the new editors.
- **Steps:** 50% to 300% in 10% steps, shown briefly as an on-screen percentage. Ctrl + scroll also zooms.
- **One zoom level for all windows**, applied live and remembered.
- **Sharp at every size:** thumbnails switch cache size (128 → 256 → 512 → 1024 px) as zoom grows. Check what omanta does now and fill any gaps.
- *Dropped (2026-12-01, owner's decision):* per-area fine-tuning (text and icon sizes for the grid, list, sidebar, toolbar, menus and dialogs), row density and the interface font choice. The zoom and the separate grid/list icon size cover what's needed.
- **Implementation:** the zoom factor is exposed to QML as size tokens, alongside `Colors.qml`. Every QML file the fork touches must take its sizes from these tokens. omanta's existing fixed sizes are converted file by file, and each converted file is noted in `FORK.md`.
- *Built (phase 3 step 1, 2026-12-01):* one zoom level for every window (the file manager, its dialogs, Preferences and the file chooser), 50%–300% in steps of 10, kept in `~/.config/crow-files/settings.toml` (`[appearance] zoom = 100`; hand edits apply at once, a mistake keeps the last good value and shows a notice with the line number). Ctrl + / Ctrl − / Ctrl 0 and Ctrl + scroll change it, with the percentage shown briefly. Every fixed size in omanta's QML is now a size token (`qml/Sizes.qml`), and dialogs shrink to fit a small window. **Decision:** Ctrl +/− used to change only the icon size; they now zoom everything. The icon size for the grid and the list stays separate (View options −/+, "Smaller/Larger icons") and is multiplied by the zoom. Thumbnails stay sharp because the size asked of the cache grows with the zoom (omanta already picks 128/256/512/1024 from the size asked). Checks: `tests/crow/tst_appearance.cpp`, and `tst_qmlviews` (Ctrl +/−/0 scale text, icons and rows).
- *Added at the owner's request (2026-12-01):* the sidebar's width is adjustable: drag its right edge (in the file manager and the file chooser); double-click the edge for the usual width. It's remembered as `sidebar_width` in settings.toml, at 100% zoom (120–600), so zooming still scales it, and never takes more than 60% of the window. Checks: `tst_appearance`, `tst_qmlviews` (drag, zoom, double-click).
- *Phase 3 plan (revised 2026-12-01):* step 1 zoom everywhere (above), plus the resizable sidebar; step 2 OLED mode (see Theming). Nothing else.

## Theming

omanta already follows the Omarchy theme live (from the current theme's `colors.toml`) and falls back to light/dark. This answers v1's open question about which files hold the palette. The fork adds one thing:

- **OLED mode:** a switch (Preferences → Appearance, and `oled = true` in settings.toml) that keeps the Omarchy theme's colours (text, accent, selection, borders) but makes the backgrounds — the window, the toolbar, the sidebar and dialogs — true black. It applies live, and theme changes keep working underneath it. The background-opacity preference still applies.
  - *Built (phase 3 step 2, 2026-12-01):* Preferences → Appearance → "OLED Black Backgrounds", or `oled = true` in settings.toml. Only dark themes are blackened (a light theme's dark text would vanish on black); the caption says so when a light theme is active. Note: the owner's current theme already has a `#000000` background, so the switch shows a difference only with themes whose background isn't black (checked with Tokyo Night and Catppuccin). Checks: `tst_appearance`, `tst_qmlviews`.
- *Dropped (2026-12-01, owner's decision):* built-in Crow themes, a theme chooser, per-colour overrides and contrast safety.

## Context menus

omanta loads custom actions from `~/.config/omanta/actions/*.toml`, with MIME/extension filters, `requires`, terminal and per-action options, and lets each one be switched off. The fork adds a full menu layer on top, in a new `menus.toml`:

- **Every item is editable**, built-in ones included: show or hide, reorder, rename, change icon, move into or out of submenus, add separators.
- **More conditions:** path pattern, location type (local, NAS, Drive), number of items selected, and file vs folder, alongside omanta's MIME, extension and `requires`.
- **Separate menus** for files, folders, empty space, sidebar entries and tabs.
- **Placeholders** `%f` (files), `%d` (folder), `%n` (names); options to run in a terminal, confirm first, and refresh afterwards.
- **Existing omanta action files keep working** and appear in the editor like any other item.
- **The editor** shows a live preview for a sample selection, with drag-to-reorder and reset-to-default per item.

Example:

```toml
[[menu.file.items]]
id = "print-label"
label = "Print shipping label"
icon = "printer-symbolic"
command = "labeltrim --print %f"
when = { mime = ["application/pdf"], selection = "one" }
```

- *Phase 4 plan:* step 1 menus.toml with the file, folder and empty-space menus (below); step 2 the sidebar and tab menus; step 3 the editor (live preview, drag to reorder, reset per item).
- *Built (phase 4 step 1, 2026-12-01):* `~/.config/crow-files/menus.toml` (a commented example is written on first run). `[menu.file]`, `[menu.folder]` (only folders selected) and `[menu.empty]` each start from omanta's menu. **Decision — two ways to write a menu:** `layout = "changes"` (the default) changes built-in items where they are (`hidden`, `label`, `icon`, `when`) or moves them (`before`/`after`) and adds new entries; `layout = "full"` lists the whole menu, and built-in items it leaves out are added at the end (so nothing vanishes unnoticed; `hidden = true` removes one). Entries: `builtin`, `separator`, `submenu` (with `items`, up to three deep; built-ins listed inside move there), `command` (with `label`, `terminal`, `confirm`, `refresh`, `each`), `action` (one of omanta's action files) and `actions = true` (where the rest of them go). Conditions (`when`): `mime`, `extension`, `path` (globs, `~` and `**`), `location` (local/nas/drive), `selection` (none/one/many/any, a number, `>=2`…), `kind` (file/folder), `requires`. **Decision — filtered selections:** as with omanta's actions, a command shows when at least one selected item matches its conditions, `selection` counts the matching items, and the command runs on the matching items only. Placeholders: `%f` the files, `%n` their names, `%d` the folder, `%%` a percent sign; the command is split like a shell would (quotes and backslashes), with no shell features unless it runs `sh -c`. Types come from the listing (nothing reads the files). omanta's items keep their own logic; hidden ones are set aside, not destroyed, so removing a line brings the original back. A mistake keeps the last good menus and shows which line. Checks: `tests/crow/tst_menulayout.cpp`, `tst_qmlviews` (`crowMenusRearrangeTheContextMenu`).
- *Built (phase 4 step 2, 2026-12-01):* `[menu.sidebar]` (omanta's row menu: `open-in-new-tab`, `reorder-bookmarks`, `remove-bookmark`, `empty-trash`) and `[menu.tab]`, the right-click menu on a tab. **Decision — the tab menu is the fork's own** (omanta has none): `new-tab` (opens where the tab is), `reload`, `copy-location`, `close-other-tabs`, `close-tabs-to-right`, `close-tab`; it acts on the tab clicked. In both menus the one "selected" item is the entry's or tab's folder, so `%f` and `%d` are that folder. New condition `section` (places/bookmarks/devices/network) limits an item to part of the sidebar. omanta's action files stay in the file, folder and empty menus only. The picker's sidebar still has no menu. Checks: `tst_menulayout` (`sidebarAndTabMenus`), `tst_qmlviews` (`crowMenusArrangeTheSidebarAndTabMenus`).
- *Built (phase 4 step 3, 2026-12-01):* the editor, from the main menu → "Edit Menus…". One tab per menu; each row can be shown or hidden, dragged by its handle (dropping under a submenu's name or among its items puts it inside; "Out" takes it out), moved with Move Up/Down, edited (name, icon, conditions; for commands also the command and its options) and reset (built-in items and action files: name, icon, conditions, shown, and their place in omanta's order). Add Command / Submenu / Separator; Reset This Menu. omanta's action files are listed one by one, plus a row marking where action files added later go. The preview runs the real layout code on the draft for sample selections (including "What's selected now") and shows, under each command, exactly what it would run on that sample. **Decision — the editor saves a menu as `layout = "full"`**, and every other menu as it was; the file is rewritten (hand comments are lost), so the previous file is kept as `menus.toml.bak`, and the new text is parsed back before it's written. Nothing is written until Save; Escape or Cancel with changes asks first. Checks: `tst_menulayout` (`editorListsEveryItem`, `editorSavesAndReadsBack`, `editorPreview`), `tst_qmlviews` (`crowMenuEditorHidesMovesAndRestores`, the phase's "Done when" end to end). Phase 4's tests and sanitizer run pass.

## Sidebar

omanta's sidebar has Places, Devices, Bookmarks and Network sections, with bookmarks shared with GTK and drag-to-reorder. The fork adds, in a new `sidebar.toml`:

- **Sections** can be renamed, reordered, collapsed or hidden, and new ones added (for example Cloud, Watched folders).
- **Entries** can be pinned, renamed, re-iconed, reordered, hidden or moved between sections. Automatic entries (mounts, drives) can be hidden permanently.
- **Custom entries:** a folder, a saved search, or a filtered view (for example "Drive photos changed this week").
- **Indicators:** reachability and cache progress (see slow storage above).
- **Sizing:** width, text size and icon size set separately, on top of zoom. (Width: built early, in phase 3 — drag the edge. Separate text and icon sizes are open again here, since phase 3's fine-tuning was dropped.)
- GTK bookmarks keep syncing, so bookmarks still work in other apps.
- *Built (phase 5 step 1, 2026-12-02):* `~/.config/crow-files/sidebar.toml` (a commented example is written on first run). `[[section]]` lists sections in order (built-in: `places`, `bookmarks`, `devices`; others are new), each with `name` and `hidden`; built-ins left out follow in omanta's order. `[[entry]]` with `match` changes an entry (by id `home`/`recent`/`starred`/`network`/`trash`, by folder, or by name): `name`, `icon`, `section`, `hidden`, `pinned`; with `path` it adds a folder. **Decision — headers:** omanta's hairlines stay unless a section has a `name` (or `headers = true`); a header folds its section when clicked, and the folded sections are remembered in `~/.local/share/crow-files/sidebar-folded`, not in sidebar.toml. **Decision — order:** pinned entries come first in their section, in the file's order; the rest keep omanta's order, then the owner's own folders. **Decision — omanta's model is untouched:** `crow::SidebarModel` sits between PlacesModel and the view; rows keep their PlacesModel row for mounting, ejecting and bookmark reordering, and a source move stays a move (so a held bookmark keeps its delegate). Moved bookmarks still write to the GTK file. Hand edits reload live; a mistake keeps the last good sidebar and says which line. Checks: `tests/crow/tst_sidebarlayout.cpp`, `tst_qmlviews` (`crowSidebarFollowsSidebarToml`).
- *Built (phase 5 step 2, 2026-12-02):* saved searches and filtered views are one kind of entry: `[[entry]]` with `search` (the folder), a `name`, and at least one of `text` (part of the name), `type` (omanta's search types: pictures, documents…) and `changed` (today, yesterday, week, month, year); `subfolders` defaults to true. **Decision — it is omanta's own search:** clicking opens the folder and starts an ordinary search with those filters set (the search bar shows it, and it can be changed or closed as usual), so no second results view exists. A filter-only search uses the query `*`, which omanta's SearchModel now reads as any name. **Decision — subfolders:** a saved search sets the tab's recursion itself (Preferences says "local only" by default, which would skip Drive); closing the search returns to Preferences. The search bar gained a ✕ (omanta's closes only by Escape in the field or the ⌕ button), and a saved search puts the keyboard in the field, as Ctrl+F does. **Decision (owner, 2026-12-02) — wrong dates:** with a date filter on (any search, not only saved ones), a file dated after today is treated as having a wrong date (a camera with its clock unset) and never matches; with no date filter it still shows. **Decision — no downloads:** on Drive/NAS the search walk asks GIO for name-based types only (`NetworkFolder::listingAttributes()`), as folder listings already do; this also fixes ordinary searches there reading every file. The sidebar draws its own glyphs, so a magnifying-glass glyph was added for saved searches; the example file lists the icon names that show. Checks: `tst_sidebarlayout` (`savedSearches`), `tst_qmlviews` (`crowSidebarFollowsSidebarToml`: pictures changed this week, in subfolders too), `tst_nofreeze` (`searchReadsNoFiles`).
- *Built (phase 5 step 3, 2026-12-02):* the editor, from the main menu → "Edit Sidebar…" (`qml/CrowSidebarEditor.qml`). One list: each section as a row (shown or hidden, renamed — a name gives it a heading —, moved up or down, reset, or removed if it's the owner's own), with its entries under it (shown or hidden, edited — name, icon, section; for folders the path; for saved searches the folder, name text, type, date and subfolders —, moved, reset). Add Section / Add Folder / Add Saved Search, a "Heading on every section" switch, Reset Everything. Entries that match nothing right now (a drive not plugged in) are listed as "not connected now" so they aren't lost. **Decision — the list is the real layout:** after every change the draft is laid out by the same code as the sidebar (`SidebarLayout::arrange`), so the editor needs no separate preview. **Decision — moving pins:** moving an entry pins it and every entry above it in its section, plus any already pinned there, in the order shown (pinned entries keep the file's order). **Decision — saving:** the whole file is rewritten (hand comments are lost; the previous file is kept as `sidebar.toml.bak`), and the text is parsed back before it's written. Nothing is written until Save; Escape or Cancel with changes asks first. Separate text and icon sizes for the sidebar are not built: left for the owner to decide (phase 3's fine-tuning was cut). Checks: `tst_sidebarlayout` (`roundTrip`, `editorArrangement`, `editorSaves`), `tst_qmlviews` (`crowSidebarEditorDoneWhen`, the phase's "Done when" end to end).
- *Owner, 2026-12-08:* "I can create a heading, but I cannot put anything underneath it" (the only way was Edit → Section). **Every row now drags** (press and move anywhere on it; a ⠿ shows it can, an accent line shows where it will land, the list scrolls at its edges): an entry goes into the section whose heading is nearest above the drop, at that place (pinned there by the same rule as moving), and a heading takes its whole section. ▲ ▼ now carry an entry over into the next or previous section. **Separator lines** (owner request): `[[entry]] separator = true` (with `section`, `pinned`, `hidden`), drawn in the sidebar as the same hairline as between unnamed sections; Add Separator Line puts one under the chosen row. Checks: `tst_sidebarlayout` (`separators`), `tst_qmlviews` (`crowSidebarEditorDoneWhen`: a mouse drag under a new heading, a separator seen in the real sidebar, a heading dropped at the top).

## GitHub projects (phase 7)

*Added 2026-12-05 at the owner's request.* The owner has 100+ GitHub projects in GitHub's single flat list and wants to keep them in folders. GitHub has no folders for projects, so **the folder tree on the computer is the master copy**: the owner files projects by dragging folders in Crow Files, and GitHub reflects the structure in the ways it can show it. Only coding projects; GitHub is not used as storage for anything else.

- **One home:** `~/GitHub` (setting `root` in `~/.config/crow-files/github.toml`). Inside it, three kinds of folder:
  - a **project**: a folder with `.git` whose `origin` is one of the owner's GitHub projects (a downloaded copy);
  - a **stand-in**: a folder holding only a hidden `.crow-github` file naming the project (`repo = "owner/name"`), for a project that isn't downloaded. It can be filed like any folder and downloaded when wanted;
  - a **group**: any other folder. Groups nest.
- **Special top-level groups:** `Unsorted` (new projects arrive here; gives no topic) and `Archived` (at any level, e.g. `Linux/Archived`: projects in it are archived on GitHub; taking one out un-archives it; gives no topic; was a top-level `Archive` until 2026-12-06). Names set in `github.toml`.
- **What GitHub shows (decision, owner 2026-12-05: topics plus an index page; no organisations):**
  - **Topics.** Each group a project sits in gives it one topic, its folder name made into a GitHub topic (lowercase, spaces and symbols become `-`, at most 50 characters). Moving the project changes them. **Decision — the owner's own topics are never touched:** the helper records which topics it added and only ever removes those; a topic already on a project is the owner's, even if a folder gives the same one. Two groups with the same name give the same topic (the index page is the exact view).
  - **The index page.** A private project (default `GitHub-Index`, created on first use with the owner's OK) whose README is the whole folder tree, with a link to each project, its description, and private/public/archived marks. Each group heading links to GitHub's list of the owner's projects filtered to its topic. Kept up to date by the helper; nothing else is written to it.
  - **Archived** as above. **Decision — topics in Archived are frozen:** GitHub makes archived projects read-only, so moving one into Archived leaves its topics as they were (they show where it used to live); taking it out un-archives it first, then files it.
- **Hard rules:**
  - The helper never deletes, renames or transfers anything on GitHub, and never changes a project's files, history or settings beyond its topics and archived flag (and the index page's README). *Since 2026-12-06* the owner can rename a project and make it public or private from its right-click menu; each only after a question the owner confirms, never by the background service.
  - Projects owned by someone else (for example a clone of omanta) are left alone and listed as "not yours".
  - Problems change nothing for the project concerned and are listed: the same project in two places, a stand-in inside a project folder, a folder name that gives no topic, more than 20 topics.
  - Anything that writes to GitHub runs only when the owner has switched it on; automated tests use a stand-in `gh` and never reach GitHub.
- **Sign-in:** the GitHub CLI (`gh`) and its keyring sign-in. The helper runs `gh` and never stores a token.
- **Pieces:** `crow-github` (Qt Core, no UI) in `crow/github/`, both a command (`status`, `fill`, `plan`, `index`) and, from step 2, a background service. Crow Files gets a GitHub sidebar section, a cloud mark on stand-ins, and right-click items (step 3).
- **Existing copies:** downloaded projects elsewhere in the home folder are moved into `~/GitHub` one at a time, with the owner checking each, because some (build folders, tools that remember a path) need follow-up (step 4).

## Network drives (phase 8)

*Added 2026-12-08 at the owner's request ("please add dialogue to add smb and other network drives").* omanta can connect to `smb://`, `sftp://`… from the Network view, but those are desktop (GVfs) connections: they are gone after every restart, and only file managers see them (the owner's NAS showed "offline" after a restart for this reason, 2026-12-08). **Decision (owner, 2026-12-08): drives added in Crow Files are permanent system mounts**, like the owner's hand-made NAS mounts: a line in `/etc/fstab` with `x-systemd.automount`, so they connect when first used, come back after restarts, and every app and script sees them. **Types (owner): SMB, NFS, SFTP and WebDAV.**

- **Pieces:** `crow-netdrive` (a command, run as the owner: lists drives, lists an SMB server's shares, checks a connection before anything is written, and asks for an admin password through polkit to run) `crow-netdrive-helper` (`/usr/lib/crow-files/`, the only part that runs as root, through `pkexec`). Its requests come as JSON on stdin (passwords never on a command line). In Crow Files: an **Add Network Drive…** dialog (main menu, the Network view, Preferences), **Remove Network Drive…** on the drive's sidebar entry, and a list in Preferences.
- **What the helper writes, and only this:**
  - in `/etc/fstab`, one block per drive between `# >>> crow-files network drive ID` and `# <<< crow-files network drive ID`. Lines outside its own blocks (the owner's own, such as the Plex and Personal mounts) are never changed; a copy of the file is kept as `/etc/fstab.crow-files.bak` before each change;
  - the drive's sign-in: SMB in `/etc/crow-files/netdrives/ID.cred` (root only, 0600); WebDAV in a marked block of `/etc/davfs2/secrets`; SFTP stores none (it uses the owner's SSH key); NFS has none;
  - the folder `/mnt/network/ID`;
  - the system package a type needs when it's missing (`nfs-utils`, `sshfs`, `davfs2`; SMB's `cifs-utils` is already there), with `pacman -S --needed`.
- **Connect first, then keep:** after writing, the helper starts the mount. If it doesn't connect, everything it wrote is removed again and the reason is shown. Before asking for the admin password, `crow-netdrive` checks what it can as the owner: SMB sign-in and share (`smbclient`), WebDAV sign-in (`curl PROPFIND`), SFTP key login (`ssh -o BatchMode=yes`; the host must be known, i.e. connected to once).
- **Mount options:** all `_netdev,nofail,x-systemd.automount,x-systemd.mount-timeout=30`, owned by the owner (`uid`/`gid`). SMB `credentials=`, `iocharset=utf8`, file/dir modes 0664/0775; NFS `soft,timeo=100` (a dead server can't hang a program forever); SFTP `allow_other`, the owner's key and `known_hosts`, `StrictHostKeyChecking=yes`, `reconnect`, keep-alives; WebDAV file/dir modes.
- **Validation:** names, servers, shares, paths and user names are checked against narrow patterns before anything is written (no line breaks, no fstab separators); spaces in shares and paths are written as `\040`. The helper checks again itself and trusts only `PKEXEC_UID` for whose drive it is.
- **Sidebar:** an added drive gets a bookmark with its name; network folders are already handled as NAS (status mark, no blocking).
- **Tests** never touch `/etc` or real mounts: the helper, when *not* root, takes `CROW_NETDRIVE_ROOT` (a temp folder standing in for `/`) and stand-in `systemctl`, `pacman` and mount programs.
- Steps: 1. the helper and `crow-netdrive` (add, remove, list, shares, checks), with tests; 2. the dialog, sidebar and Preferences; 3. the owner adds a drive. Done when the owner has added and removed a drive from Crow Files, and it came back after a restart.
- *Progress (2026-12-08):* steps 1 and 2 done. The window runs `crow-netdrive` in its own process (`crow::NetworkDrives`); the dialog has a label beside every box, Find Shares for SMB, an SSH key list for SFTP, and a name filled in from the share or folder until typed in. Removing asks first (sidebar) or takes a second click (Preferences), and moves the tab out of the drive's folder first. Waiting on step 3.
- *Owner testing (2026-12-08):* (1) the added drives showed "offline" although mounted. The helper runs with `umask 077`, so `/mnt/network` was made `drwx------`: root could connect, but the owner couldn't even look inside (EACCES on every drive). The helper now makes it 0755 and mends a private one on every request. (2) The owner asked to change a drive without removing it: **Change Network Drive…** (sidebar right-click, Change… in Preferences) opens the dialog filled in from the fstab block, type fixed. The helper's `edit` keeps the id and folder, keeps the saved password when none is typed (SMB from the `.cred` file, WebDAV from the secrets block), stops the mount (refused while in use), writes, and reconnects; if it doesn't connect, fstab and the sign-in are put back and the old mount restarted. New blocks note `# user:` and `# domain:` so the dialog can fill them in; older blocks leave the user name empty. `crow-netdrive edit ID` checks a newly typed sign-in first; with no password there's no check before the admin password, the reconnect is the check.

## File chooser fixes (2026-12-08)

- **The chooser was missing all session (owner: "the file picker…").** At login xdg-desktop-portal starts `omanta --portal` and waits 25 s for its D-Bus name. Omarchy now sets `QT_QPA_PLATFORMTHEME=qtengine` (since 2026-12-04); that plug-in reads the portal's settings (`ReadAll`) and waits for the answer while `QGuiApplication` is made, so each waited on the other, the portal gave up ("Failed to create file chooser proxy … Timeout was reached") and the session had no file chooser; apps fell back to their own dialogs. Measured on a private bus with a portal that doesn't answer: 24.9 s with qtengine, 0.2 s with Qt's own themes. **Fix:** for `--portal` only, `crow/app/PortalTheme` loads Qt's generic theme instead and applies qtengine's icon theme and font from `~/.config/qtengine/config.json` itself (the colours are Crow Files' own anyway); the windows of the file manager keep qtengine. After the fix: 0.2 s with qtengine set.
- **Preview panel off by default (owner: "defaults to a split screen which makes it difficult to use").** The chooser showed places, files and a preview side by side. The preview is now off unless switched on with the panel button; the choice is remembered (`picker_preview` in settings.toml). Checks: `tst_appearance` (`parsing`).

## Version numbers

Decided 2026-12-06 (the owner asked for a number in About). Crow Files has its own version, separate from omanta's: **MAJOR.PHASE**, set as `CROW_VERSION` in `crow/CMakeLists.txt`. It is 0.7 while phase 7 is built; the second number moves up when a phase starts, and 1.0 is for when the owner calls Crow Files finished. Each build also carries a build number (commits so far, always rising) and the commit. About shows "Version 0.7", "build 96 · abc1234" and "Based on omanta 0.1.33"; the package's version is `0.7.r96.abc1234`; `crow-thumbd --version` says 0.7. omanta's own number (the top-level `CMakeLists.txt`, `Qt.application.version`) stays as it is, for upstream merges.

## Configuration files

| File | Holds | Owner |
| --- | --- | --- |
| `~/.config/omanta/settings` | omanta's existing settings, including icon sizes | omanta (unchanged format) |
| `~/.config/omanta/actions/*.toml` | Custom actions | omanta (unchanged format) |
| `~/.config/crow-files/settings.toml` | Zoom, sidebar width, OLED mode | Fork |
| `~/.config/crow-files/menus.toml` | Menu layout, built-in item changes, extra conditions | Fork |
| `~/.config/crow-files/sidebar.toml` | Sections, entries, order, icons, hidden items, custom entries | Fork |
| `~/.local/share/crow-files/sidebar-folded` | Which sidebar sections are folded | Fork (not user-edited) |
| `~/.config/crow-files/locations.toml` | Thumbnail policies, watched folders, poll intervals | Fork |
| `~/.local/share/crow-files/index.sqlite` | Thumbnail queue and scan state | Fork (not user-edited) |
| `~/.config/crow-files/github.toml` | GitHub projects: home folder, Unsorted/Archived names, index project | Fork |
| `~/.local/share/crow-files/github-state.json` | Which topics the helper added to each project | Fork (not user-edited) |

Rules:

- An invalid file never crashes the app. It shows a notice with the line number and keeps the last good settings.
- Hand edits reload live, and the built-in editors write to the same files.
- All Crow Files settings can be exported and imported as one file.
- Every default can be restored per item, per file or all at once.

## Testing

Automated tests only touch generated fixtures in a temp directory, never real files, the real Drive or the real NAS. New tests sit alongside omanta's in `tests/` and run with `./bin/test`.

- **omanta's suite must keep passing** after every change and every upstream merge.
- **Unit tests:** config parsing, menu conditions, location detection, Drive ID mapping, zoom maths, thumbnail queue ordering.
- **Fixtures:** images with and without EXIF previews, RAW samples, PDFs, videos, broken files, and a 50,000-file folder.
- **Slow-storage simulation:** a throttled test FUSE mount that adds latency and random failures, to prove the UI never blocks. Build this early, in phase 1.
- **Manual checklist per release:** the real rclone Drive mount, the real UGREEN NAS share, an Omarchy theme switch, zoom from 50% to 300% in every window, and switching between Crow Files and Nautilus with `omanta-switch`.

Performance targets: a 50,000-file local folder lists in under 1 second; scrolling stays smooth while thumbnails load; a slow mount never freezes the window for more than 100 ms.

## Build phases

Each phase ends in something usable. Don't start a phase until the previous one's checks pass. The estimates are full-time-equivalent and include the extra testing rounds needed with a non-coding owner.

0. **Fork setup** (about 1 week)
   - Create a **private** repo `RobbieUK1/crow-files` from a clone of omanta, with omanta as the `upstream` remote. A GitHub "Fork" button copy of a public repo can't be made private, so don't use it.
   - Build, run the tests, install it on the Omarchy machine, and switch to it with `omanta-switch`.
   - Change only the user-visible name (window title, desktop entry, package name). Keep internal names, so upstream merges stay easy.
   - Add `CLAUDE.md`, `FORK.md` and this spec.
   - Done when: the fork builds, all omanta tests pass, and it runs as the daily file manager.
1. **Thumbnail service** (about 3–6 weeks)
   - `crow-thumbd`, the priority queue, all four sources, rclone detection and sign-in reuse, NAS polling, the SQLite index, the Waybar module, and the slow-storage simulation.
   - Done when: thumbnails for a watched Drive photo folder appear in both Crow Files and GNOME Files without opening any image by hand, and a full Drive crawl runs without errors.
2. **Slow-storage browsing** (about 2–3 weeks)
   - Hand-off to the service, offline handling, the freeze check, network-safe copies, sidebar indicators.
   - Done when: browsing the Drive mount and NAS never freezes, and an unplugged NAS shows as offline with thumbnails still visible.
   - *Passed 2026-12-01:* the owner unplugged the real NAS with r61 installed; it showed as offline, its folders kept their thumbnails, and nothing froze.
3. **Zoom and OLED mode** (scope cut 2026-12-01)
   - Text-and-icon zoom everywhere, size tokens, the resizable sidebar, and an OLED switch (true-black backgrounds over the Omarchy theme).
   - Done when: every window looks right from 50% to 300%, OLED mode turns on and off live, and Omarchy theme switching still restyles live with OLED mode on or off.
   - *Passed 2026-12-01:* the owner installed r65 and confirmed zoom, the resizable sidebar and OLED mode.
4. **Context menus** (about 3–4 weeks)
   - `menus.toml`, built-in item control, the new conditions, the extra menus, the editor.
   - Done when: every built-in item can be hidden, moved and restored, and a custom action runs correctly on a filtered selection.
   - *Passed 2026-12-02:* the owner installed r69 and confirmed the right-click menus (hover fixed), the editor, and adding a custom command ("Open Terminal Here").
5. **Sidebar** (about 2–3 weeks)
   - `sidebar.toml`, section and entry editing, custom entries, sizing.
   - Done when: every section and entry can be renamed, moved, hidden and restored, and a filtered-view entry works.
   - *Passed 2026-12-02:* the owner installed r73 and confirmed the sidebar editor, saved searches (with the future-date rule) and Reset Everything. Separate sidebar text and icon sizes were offered and not taken up; not built.
6. **Polish and release** (about 1–2 weeks)
   - Preferences pages for all of the above, export/import, installer with the Waybar option, README.
   - Done when: a fresh Omarchy install goes from installer to working app with Drive thumbnails in under 5 minutes.
   - *Built (phase 6 step 1, 2026-12-02):* Preferences → "Crow Files" and "Background Thumbnails", at the end of omanta's Preferences (`qml/CrowPreferences.qml`, `crow/app/CrowControl`). Zoom (a slider, applied on release, and Reset), the sidebar's width (Reset), buttons for the menu and sidebar editors, the thumbnail service's status (asked every 3 s while Preferences is open, never waited on) with Check Now, a pause switch, the watched folders (each with its picture count, Pause/Resume and Remove) and "Watch a Folder", and "Show on the Omarchy Bar" (runs `crow-files-bar install/remove`, which backs up the bar settings). **Decision — locations.toml is edited in place:** only the lines involved change (a `[[watch]]` block added at the end or removed, its `paused` line set; the top-level `paused`), so the owner's comments survive, and the result is parsed before it's written. The per-location policies (parallel jobs, sizes…) stay in the file: they are tuning, not everyday settings. `LocationsConfig` moved to `crow/common` so the app can check the file. Tests and the sandbox use their own locations file (`CROW_LOCATIONS_FILE`) and never touch the bar. Checks: `tst_crowcontrol`, `tst_qmlviews` (`crowPreferencesSection`). **Owner, 2026-12-02:** path boxes start with `~/` (the ~ key is hard to find on some keyboards).
   - *Built (phase 6 step 2, 2026-12-02):* Preferences → Crow Files → All Settings → Export / Import… (`crow/app/SettingsBackup`). **Decision — one readable file:** `Crow Files settings YYYY-MM-DD.json` in Documents, holding each settings file's text as it is (comments included): the fork's settings, menus, sidebar and locations files, omanta's settings, starred and servers files, and the GTK bookmarks. **Decision — no file picker:** omanta has none of its own and the system one can be Crow Files itself, so Import offers the newest export found in Documents or Downloads, in a box that can be changed. **Decision — all or nothing:** the fork's files are parsed first and a mistake in any refuses the whole import; each file replaced is kept as `<file>.before-import`; files the export doesn't hold are left alone. Every store watches its file, so an import takes effect without a restart. Reading and writing run off the UI thread. Tests and the sandbox use their own folder (`CROW_BACKUP_DIR`). Checks: `tst_settingsbackup`, `tst_qmlviews` (`crowPreferencesSection`).
   - **Owner, 2026-12-02 — README:** a single-line installer at the very top, impossible to miss.
   - *Built (phase 6 step 3, 2026-12-02):* `install.sh` and the README. The one line is `bash <(curl -fsSL …/install.sh)` (not `curl | bash`, so questions can be answered). It uses the copy it's run from, or downloads to `~/.local/src/crow-files`; builds and installs the package with makepkg; enables `crow-thumbd`; finds an rclone Drive mount, or offers to connect one (`rclone config create` signs in through the browser; a `crow-files-gdrive.service` user unit mounts it at `~/GoogleDrive` with the owner's tested flags); offers `omanta-switch omanta` and the bar widget. Each part is skipped when already done, so it doubles as the updater; `--yes`, `--dry-run` and `--uninstall` (settings and Drive stay). **Decision — the bar, not Waybar:** Omarchy's bar is now its own shell, so the installer offers the existing `crow-files-bar` widget instead of editing Waybar's files. **Known limits:** the one line works once the repository is public (until then, run `install.sh` from a checkout). A Drive connected with rclone's shared client relies on the mount to keep its sign-in fresh, so some thumbnails may be made by reading the picture; the README recommends rclone's own-client-ID guide, as the owner's setup has. Checks: `tests/crow/test_install.sh` (`tst_install`).
   - *Owner's run (2026-12-02):* the installer went through on the owner's machine in about 30 s (the build reused earlier compiled pieces). Two updater bugs found and fixed: the thumbnail service was only started, so a running one stayed on the old version (it is now restarted; the installer also says to reopen Crow Files if it's open); and in a downloaded copy the version line each build writes into the PKGBUILD would have stopped the next update's `git pull` (it is dropped first).

7. **GitHub projects** (added 2026-12-05; see "GitHub projects")
   - Step 1: `crow-github status / fill / plan / index`: reads `~/GitHub` and the owner's project list, makes stand-ins for projects not yet in the tree (in `Unsorted`, archived ones in `Archive`), and shows what would change on GitHub and the index page's text. Changes nothing on GitHub.
   - *Built (phase 7 step 1, 2026-12-05):* `crow/github/GithubProjects` and the `crow-github` command (installed with the package; `github-cli` is an optional dependency). The project list comes from `gh api user` and `gh repo list`, read in one go (106 projects in about 3 s). `fill` also makes `Unsorted` and `Archive`, so there is somewhere to drag to, and never writes into an existing folder. Hidden folders, and shortcuts to other folders, are skipped; folders inside a project are the project's business, except a stand-in dropped in by mistake, which is reported. Tests and hands-on runs use `CROW_GITHUB_FILE`, `CROW_GITHUB_STATE` and a stand-in `gh` (`CROW_GH`). Checks: `tst_github`.
   - Step 2: applying it: topics, archive and the index page, then as a background service that follows moves within a minute.
   - *Built (phase 7 step 2, 2026-12-06):* `crow-github apply [PROJECT]` and `crow-github watch`, run by the `crow-github` user service. The service is installed but **not enabled**: switching it on is the owner's "yes" to writing to GitHub. Writes go through `gh api` (topics: one `PUT …/topics` with the full list; archive: `PATCH archived`), un-archiving before topics and archiving after them. The state file is saved after each project, so a failure part-way loses nothing. The index project is made private if it doesn't exist; a project of that name that is public is never written to (the page lists private projects), and the README is only rewritten when its text changes. The service looks again 15 s after the last change in any group folder, and every 10 minutes for new projects on GitHub (made as stand-ins in Unsorted). Only one crow-github writes at a time (a lock in the runtime folder). Checks: `tst_github` (`applyWritesTopicsAndArchive`, `indexPage`, against `tests/crow/fake-gh.sh`). First real change, with the owner's OK: one project, two topics added.
   - Step 3: Crow Files: GitHub sidebar section, cloud mark on stand-ins, right-click Download / Update from GitHub / Send Changes to GitHub, refusing a project dropped into another project.
   - **Owner, 2026-12-06 — step 3's scope:** keep it an organiser, not a drive: nothing downloads by itself and saving never uploads. Right-click "Download from GitHub" on a project or a whole category, plus "Remove Download (Keep on GitHub)" and "Open on GitHub". Built into Crow Files as an option (no plugins). Update / Send Changes are not in this step.
   - *Built (phase 7 step 3, 2026-12-06):* Preferences → GitHub Projects → "Keep GitHub Projects in Folders" (`crow/app/GithubFeature`, reached as `Platform.crowControl.github`). Off by default. Turning it on sets `enabled = true` in github.toml (only that line changes), makes the folder, enables the `crow-github` service (which does nothing while `enabled` is false) and adds a sidebar bookmark for the folder; off undoes all three. Right-click, on folders inside the GitHub folder only: **Download from GitHub** (a stand-in; on a category "Download from GitHub (Everything Inside)", every stand-in under it), **Remove Download (Keep on GitHub)** (downloaded projects only) and **Open on GitHub** (one project). They come after the owner's own menu items and aren't in menus.toml. Jobs run `crow-github download / remove-download / open` as a separate process, one at a time; its lines ("Downloading 2 of 5: name…") show in the status line, which stays while it runs. **Decision — downloads are swapped in whole:** `gh repo clone` into a hidden folder beside the stand-in, which steps aside only when the copy is complete (a failure leaves the stand-in as it was; a stand-in holding other files is left alone). **Decision — removing a download is refused** unless everything is on GitHub (after a `git fetch`: no changes or untracked files, no commits not pushed, no stashes); the copy then goes to the trash under its own name, so it can be restored. **The cloud mark:** rows in the GitHub folder are checked off the UI thread for `.crow-github` (cloud) or `.git` (a project) and marked through the row's icon list; the mark shows from 24 px icons up, like omanta's other folder emblems. Not built: the sidebar section (the bookmark stands in for it) and refusing a project dropped into a project (the service reports it). Tests and the sandbox use `CROW_SYSTEMCTL`, `OMANTA_BOOKMARKS_FILE` and `CROW_GITHUB_BIN`. Checks: `tst_github` (`downloadAndRemove`, `standInsUnderAFolder`, `switchOnAndOff`), `tst_githubfeature`, `tst_qmlviews` (`crowGithubDownloadFromTheMenu`).
   - *Owner's first look (2026-12-06), and changes:* the switch adds no second sidebar entry when the owner already has a bookmark for the folder, and **switching off only removes a bookmark the switch itself added** (marked in `~/.local/share/crow-files/github-bookmark-added`; before this fix it would have removed the owner's own). **Right-click menus are as wide as their longest item** (`CrowMenus.fitWidth`; Qt's menus are a fixed width and cut longer text off with "…"). **Online/offline on the GitHub sidebar entry (owner request):** after each look the service writes `github-status.json` beside its state file (when, whether GitHub answered, the first problem, how many folders need a look); Crow Files reads it off the UI thread every 30 s and the folder's sidebar entry shows "•" (in step; the tooltip says when it last checked and any problem), "offline" (GitHub not reached, or not signed in, with the reason) or "not running" (no look for 25 minutes; the service looks every 10). Checks: `tst_githubfeature` (`switchingOn`, `sidebarStatus`), `tst_qmlviews` (`crowGithubDownloadFromTheMenu`: every label shows in full).
   - Step 4: moving the existing downloaded copies into `~/GitHub`, one at a time with the owner.
   - *Built (phase 7 step 4, 2026-12-06):* `crow-github move-in FOLDER…` moves a copy made elsewhere into the place of its project's stand-in, whatever the copy's folder is called, as it is (work not yet on GitHub included). Only a rename on the same disk, never a copy-and-delete; refused if the project already has a downloaded copy in the folder, has no stand-in, isn't from GitHub, or the stand-in holds other files. A read-only survey first: 15 of the owner's copies outside ~/GitHub (others' projects stay where they are); nothing points at their locations except build information inside one compiled program and old Claude session records. Checks: `tst_github` (`moveInReplacesTheStandIn`).
   - *Owner's decisions (2026-12-06):* each subject folder has **Active**, **Deprecated** and **Archived** folders (Omarchy's `@Deprecated` renamed to `Deprecated`). **The archive folder is now `Archived`, at any level** (`Linux/Archived`, or one at the top): a project in it is archived on GitHub, one moved out is un-archived; the folder adds no topic. `fill` no longer makes an empty archive folder up front; a project that is archived on GitHub and not yet in the tree arrives in a top-level `Archived` folder, made when needed. SayoDevice-O3C-Linux's un-archiving (moved out of the old top-level Archive) was intended.
   - *Public / private (owner request, 2026-12-06):* right-click a single project folder (stand-in or downloaded) in ~/GitHub → **Make Public on GitHub…** or **Make Private on GitHub…**, whichever applies. Always behind a confirmation that names the project, says what changes (public: everyone sees all code and history, secrets included; private: stars and watchers go) and gives the project's link; the button says "Make Public" / "Make Private". Run by `crow-github visibility FOLDER public|private` (refused for archived projects; nothing sent when already so). The menus know each project's visibility without the network from `github-projects.json`, written by the service after each look (and by `visibility` at once). Checks: `tst_github` (`visibility`), `tst_githubfeature` (`menuItems`), `tst_qmlviews` (`crowGithubDownloadFromTheMenu`: the item, the question with the link, cancelling sends nothing).
   - *Renaming (owner question, 2026-12-06; owner chose a separate item):* renaming a **category folder** in Crow Files is reflected on GitHub by the topics, as before. Renaming a **project folder** stays a local change (projects are known by their note or link, not their folder's name). To rename a project on GitHub: right-click a single project → **Rename on GitHub…**: asks for the new name (starting from the current one), then a question giving the new address and saying that GitHub forwards the old one but hand-written links may need changing; the button says "Rename". `crow-github rename FOLDER NEW-NAME` checks the name (letters, numbers, `- _ .`, up to 100, not ending `.git`), refuses archived projects, renames on GitHub (`PATCH name`; a taken name is reported), then updates the stand-in's note or the download's `origin` (same form, ssh stays ssh), renames the folder when it was named after the project (unless that name is taken here), and moves the helper's notes (topics it added, the menus' list). Every git command the helper runs is kept inside the project folder (`GIT_CEILING_DIRECTORIES`): a folder with a broken `.git` is reported, never mistaken for the project around it (found 2026-12-06, when a test run's rename reached the Crow Files checkout's own `origin`; nothing was sent). Checks: `tst_github` (`renameFollowsHere`, `gitNeverLeavesTheProject`), `tst_githubfeature` (`menuItems`), `tst_qmlviews` (`crowGithubDownloadFromTheMenu`: name, question, folder follows).
   - *Step 4 progress (2026-12-06):* moved in: omarchy-apple-ascii, Repo-Organiser, snapkey, omabind, and `~/subtitle-renamer`, which was a copy of movie-and-tv-file-renamer on its merged `subtitle-renaming` branch (now on `main`, up to date).
   - Done when: the owner drags a project into a folder in Crow Files and, within a minute, GitHub shows the new topic and the index page shows it in its new place.

The total is about 4–5 months full-time. The fork is usable from phase 0 onward.

## Working with AI agents

| Task | Model |
| --- | --- |
| This spec, architecture, the thumbnail service design, config schema | Claude Opus 5.5 |
| Most implementation work, one phase at a time | Claude Sonnet 5.5 in Claude Code |
| Hard parts: thumbnail queue and concurrency, file watching, sign-in, upstream merges | Claude Opus 5.5 |
| Independent review of risky changes (file operations, merges) | Current GPT model in Codex |
| Small questions and error explanations | Claude Haiku 5.5 |

**Rules for `CLAUDE.md` in the repo:**

- The owner doesn't code. Explain what to test in plain language, one step at a time, and end each step with something they can try in a few minutes.
- Work one phase at a time. Read this spec and `FORK.md` before each session, and update them when a decision changes.
- Keep changes to omanta's files small and list every touched file in `FORK.md`. Prefer new files.
- Never run tests or experiments against real folders, the real Drive mount or the real NAS. Use fixtures in a temp directory.
- No blocking I/O on the UI thread. No fixed pixel sizes in new or touched QML; use the size tokens.
- No plugin loading.
- Run `./bin/test` before every commit, and the sanitizer run (`./bin/test-sanitizers`) before merging a phase. All must pass.
- The repo on GitHub (RobbieUK1) went public on 2026-12-02 (release). Before that, the owner's commits had their email replaced with GitHub's private stand-in address; this checkout commits with that address.

## Open questions

- [ ] Final app name: keep "Crow Files" or choose another?
- [ ] Should Drive-Thumbnails-Omarchy be retired once phase 1 ships?
- [ ] Which Drive folders are watched by default (for example the eBay Photos folders)?
- [ ] Should the app also manage the rclone mount itself (start, stop, flags), or only detect it?
- [ ] Should the fork install in place of omanta (simplest) or alongside it?
- [ ] How often should upstream omanta be merged: every release, or monthly?
- [x] Top bar: this machine runs Omarchy's own bar, not Waybar. Decided in phase 1 step 6: the module is an Omarchy bar widget (see "Top bar module").
