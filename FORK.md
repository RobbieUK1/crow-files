# FORK.md — what Crow Files changes in omanta

Crow Files is a personal fork of [omanta](https://github.com/28allday/omanta).
The full plan is in [docs/SPEC.md](docs/SPEC.md).

- **Upstream remote:** `upstream` → https://github.com/28allday/omanta.git
- **Forked from:** omanta v0.1.33 (`55c67b9`)
- **Last upstream merge:** none yet (fork point)

## Rule

Every omanta file the fork changes gets one line below saying why. Update this
list in the same commit as the change. New files the fork adds are listed
separately and never conflict with upstream merges.

## Touched upstream files

| File | Why |
| --- | --- |
| `src/main.cpp` | Display name "Crow Files" (internal app name stays `omanta`); one line installing the Drive/NAS thumbnail hand-off; two lines around `QGuiApplication` (`crow/app/PortalTheme`): the file chooser doesn't load a Qt theme that waits on the portal at start-up (login deadlock, 2026-12-08) |
| `qml/Main.qml` (menu editor) | Phase 4 step 3: an "Edit Menus…" item in the main menu, `openMenuEditor()` and one `MenuEditorDialog` |
| `qml/Main.qml` (command confirm) | `crowRunCommand` takes an entry's own `confirmMessage` / `confirmButton` (GitHub's Make Public…); the dialog has objectName `crowCommandConfirm` for tests; an entry with `ask` first asks for text in one `crowAskPrompt` (`PromptDialog`; GitHub's Rename on GitHub…), passed on as the context's `input` |
| `qml/Main.qml` (sidebar editor) | Phase 5 step 3: an "Edit Sidebar…" item in the main menu, `openSidebarEditor()` and one `CrowSidebarEditor`; phase 6: Preferences' editor buttons open them |
| `qml/Main.qml` (tab menu) | Phase 4 step 2: a right-click menu on tabs (omanta has none): `tabMenu` with New Tab, Reload, Copy Location, Close Other Tabs, Close Tabs to the Right, Close Tab, arranged by `CrowMenus`; the tab's MouseArea also takes the right button; `closeOtherTabs`, `closeTabsToRight`; the sidebar's `crowCommandRequested` goes to `crowRunCommand` |
| `qml/Main.qml` (context menu) | Phase 4: every built-in context-menu item has `objectName: "crow:<id>"` and its text goes through `CrowMenus.label`; omanta's separators are marked `crow:|`; New Document joins the menu once (instead of being inserted/removed) and `CrowMenus.arrange` sets it aside when there are no templates; `onAboutToShow` ends with one `CrowMenus.arrange` call; `crowRunCommand`, a confirm dialog and a reload after `refresh = true` commands |
| `qml/Main.qml` (GitHub) | Phase 7: GitHub downloads report in the status line (`flashText`), kept while the job runs |
| `qml/Main.qml` (network drives) | Phase 8: an "Add Network Drive…" main-menu item, one `CrowNetworkDriveDialog` (the added drive opens in the current tab), the sidebar's `crowEditNetworkDriveRequested` (the dialog's `askEdit`) and `crowRemoveNetworkDriveRequested` with a `ConfirmDialog` (`crowRemoveDriveConfirm`), and Preferences' `network-drive` request |
| `qml/Main.qml` | Window title ends in "— Crow Files"; sidebar header reads "Crow Files", with its centring padding capped so the longer name fits. Phase 3: `ApplicationWindow` instead of `Window` (passes the zoomed font to controls and dialogs); Ctrl +/−/0 zoom everything; the View options −/+ say "Smaller/Larger icons"; a `CrowOverlay`; the sidebar's width comes from `Sizes.sidebarWidth`, with a `SidebarResizer` on its edge, and the header's name hides when it doesn't fit; sizes converted to size tokens |
| `qml/AboutDialog.qml` | About dialog shows "Crow Files", "Version <Crow Files version>", the build ("build N · commit"), "Based on omanta <version>", and credits 28allday with a link to their GitHub |
| `README.md` | Crow Files header crediting omanta and 28allday, with links; the one-line installer at the very top, what Crow Files adds, and "Good to know"; omanta's README follows unchanged |
| `packaging/omanta.desktop` | Launcher name "Crow Files" (file name and `Exec` unchanged) |
| `packaging/PKGBUILD` | Package `crow-files`, builds from this checkout, `provides`/`conflicts` omanta; `github-cli` optional (phase 7); `pkgver` starts from Crow Files' own version (`CROW_VERSION` in `crow/CMakeLists.txt`), not omanta's |
| `LICENSE` | Adds the Crow Files copyright line beside omanta's |
| `qml/FilePicker.qml` | `ApplicationWindow`, the zoom shortcuts, a `CrowOverlay` and the resizable sidebar, as in `Main.qml`; sizes converted to size tokens; the preview panel follows settings.toml `picker_preview` (off by default, owner 2026-12-08) |
| `qml/Colors.qml` | `radius` and `rowHeight` are size tokens; OLED mode makes `window` and `chrome` true black (dark themes only) |
| `qml/PreferencesDialog.qml` | An "OLED Black Backgrounds" switch under Appearance (with its caption), kept in step with hand edits; sizes converted to size tokens; `CrowPreferences` at the end, and a `crowEditorRequested` signal for its editor buttons |
| `qml/Tab.qml` | `crowSelection()`: the selected rows' paths, folder flags and types, for menus.toml conditions; phase 7: whether each is a GitHub stand-in or project (`crowGithubKind`, from the row's icon marks) |
| `src/DirectoryModel.h`, `src/DirectoryModel.cpp` | Phase 7: in the GitHub folder, new and updated rows are sent to `crow::GithubFeature::markFolders` (checked off the UI thread), whose answer comes back through `crowSetIconHints` (an icon name put first in a row's list) |
| `src/IconImageProvider.cpp` | Phase 7: `folder-crow-cloud` draws the folder with a cloud (a GitHub stand-in) |
| `tests/tst_qmlviews.cpp` | The icon-size steps go through the tab's `zoomIn`/`zoomOut` (Ctrl +/− now zoom everything), plus checks that Ctrl +/−/0 scale text, icons and rows, that the sidebar's edge drags, that OLED mode blackens the backgrounds live, and that menus.toml rearranges the real context menu; starts each run at 100%, and that sidebar.toml arranges the real sidebar, including a saved search, and the sidebar editor end to end (including a real mouse drag across sections and a separator line); Preferences → Crow Files (watched folders, export and import, the editor buttons); a box drawn over grid rows selects those rows, scrolled and after zooming; phase 7: a GitHub stand-in downloaded from the real context menu (`crowGithubDownloadFromTheMenu`); phase 8: Add Network Drive from find-shares to the opened folder, Change from the sidebar (filled in, password kept) and Remove after the question, with a stand-in `crow-netdrive` (`CROW_NETDRIVE_BIN` is always the stand-in here) |
| `qml/FileIconView.qml`, `qml/FileListView.qml` | Box selection counts rows from the view's `originY`, not 0: after a zoom change while scrolled, the box took the row below the pointer (an upstream bug too) |
| `.gitignore` | Ignores makepkg output in `packaging/` |
| `CMakeLists.txt` | One `add_subdirectory(crow)` line at the end, to build the fork's own code; `qml/Sizes.qml`, `qml/CrowOverlay.qml`, `qml/SidebarResizer.qml`, `qml/CrowMenus.qml`, `qml/MenuEditorDialog.qml`, `qml/CrowSidebarEditor.qml`, `qml/CrowPreferences.qml` and `qml/CrowNetworkDriveDialog.qml` added to the QML file list (Sizes as a singleton) |
| `packaging/omanta.install` | One line after install: how to switch on `crow-thumbd` |
| `packaging/bin/omanta-switch` | `status` reports the file chooser the portal will really use (`portal_chooser`: the last `FileChooser=` in `[preferred]`), and says when a later line overrides omanta's (also an upstream bug) |
| `tests/tst_switcher.cpp` | `statusSeesALaterFileChooserLine` |
| `src/Application.cpp` | "Is it a folder?" when opening windows goes through `crow::pathKind` (never waits long on Drive/NAS) |
| `src/Platform.{h,cpp}` | `crowMenus` (menus.toml, `crow::MenuLayout`); `crowSidebar` (sidebar.toml, `crow::SidebarLayout`); `crowControl` (Preferences → Crow Files, `crow::CrowControl`); `crowBackup` (export/import, `crow::SettingsBackup`); `crowAppearance` (zoom and look settings, `crow::Appearance`) for `qml/Sizes.qml`; `isDir`, `exists`, `isNavigable` go through `crow::pathKind`; `sameFilesystem` answers Drive/NAS from the mount table; `crowStatus(location)` and `crowStatusRevision` for the sidebar indicators (from `crow::SidebarStatus`); `collisions` reads a Drive/NAS destination once instead of checking each pasted name |
| `src/Location.cpp` | `parent()` worked out from the path text: `QDir::cdUp()` stat'ed the parent and froze the window on a dead mount (also an upstream bug) |
| `src/DirectoryModel.{h,cpp}` | Drive/NAS folders are handed to `crow::NetworkFolder` (hooks in `beginLoad`, `armMonitor` and the two listing callbacks): polled instead of watched with inotify, shown from memory when unreachable, and listed with `NetworkFolder::listingAttributes()` (no file reads) |
| `src/FileEntry.cpp` | `fromInfo` falls back to the name-based type (`standard::fast-content-type`) and builds the icon from it when no icon was asked for: Drive/NAS listings ask for neither, as GIO reads into every `.png` to answer them |
| `src/FileOperationWorker.cpp` | File copies go through `crow::withRetry` (Drive/NAS: retried after a dropped connection); `copyStaged` reports temporary folders it couldn't remove, which are removed afterwards; a move's quick rename (and its "already there?" check) goes to `crow::directFile`, the GVfs share's own path rather than the `~/NAS` shortcut |
| `src/FileOperations.{h,cpp}` | A `crow::TransferPace` words slow or stalled Drive/NAS copies on the progress line; every finished (or part-finished) operation tells `crow::FolderChanges` what it touched, so open Drive/NAS folders show the result at once |
| `qml/Sidebar.qml` | One `crowBadge` text per row (reachability / progress, with a tooltip shown when hovering anywhere on the row) between the name and the eject button; sizes converted to size tokens. Phase 4 step 2: the row menu's items have `crow:<id>` names and `CrowMenus.label` texts, the menu is arranged by `CrowMenus` on open (objectName `sidebarRowMenu`), and a `crowCommandRequested` signal hands the owner's commands to the window. Phase 5 step 1: the list shows `Platform.crowSidebar.model(places)` (sidebar.toml) instead of `places`; sections come from its `group` role, with a header that folds a named section; `mount`, `eject` and `moveBookmark` take the row's `sourceRow`; rows hide while folded; Phase 5 step 2: a `crowSearchRequested` signal for saved-search rows (never highlighted, take no drops); phase 8: "Add Network Drive…" on the Network row and "Change Network Drive…" and "Remove Network Drive…" on a drive added in Crow Files (`crowEditNetworkDriveRequested`, `crowRemoveNetworkDriveRequested`); a `separator` row (sidebar.toml) is drawn as a hairline and takes no clicks or drops |
| `src/SearchModel.{h,cpp}` | Phase 5 step 2: the query `*` matches any name (filter-only saved searches), and Drive/NAS walks ask for `NetworkFolder::listingAttributes()` (no file reads); with a date filter on, a date after today counts as wrong and never matches |
| `tests/tst_search.cpp` | The date-range test has a future-dated file, left out by every date filter |
| `src/IconImageProvider.cpp` | Phase 5 step 2: a `search` glyph (magnifying glass) for `system-search`, `edit-find` and `folder-saved-search` |
| `qml/Tab.qml` (network drives) | Phase 8: an "Add Network Drive…" button in the empty Network view |
| `qml/Tab.qml` (saved searches) | Phase 5 step 2: `crowSearchRecursion`, set by a saved search and cleared with the search; the search model's recursion follows it when set |
| `qml/Main.qml` (saved searches) | Phase 5 step 2: `crowOpenSearch(search)`, wired to the sidebar's `crowSearchRequested` (opens the search with the keyboard in the field, so Escape closes it); a ✕ at the end of the search bar that closes the search (omanta has none) |
| `src/ThumbnailProvider.{h,cpp}` | New `ThumbnailCache::savePng`, used by `store` and `markFailed`: thumbnail text saved as plain tEXt and written atomically. Qt compressed long URIs into zTXt, which GLib ignores, so GNOME Files rejected those thumbnails. An upstream bug too. Also a `setCrowHook` hook in `ThumbnailProvider`, which hands Drive/NAS requests to `crow/app/ThumbHandoff` |

## Files added by the fork

| File | What |
| --- | --- |
| `FORK.md` | This list |
| `CLAUDE.md` | Rules for AI agents working in this repo |
| `docs/SPEC.md` | The Crow Files spec (v2) |
| `crow/CMakeLists.txt` | Builds everything below; tests are registered here too |
| `crow/common/LocationDetector.*` | Local / NAS / Drive detection from mountinfo + rclone.conf (shared code); follows shortcuts on local disks (`~/NAS/Plex` -> GVfs) without looking inside network mounts; an fstab automount counts as the share on top of it, or, not opened yet, as what `/etc/fstab` says it will be |
| `crow/common/CrowPaths.h` | Fork config/data paths and D-Bus names |
| `crow/thumbd/main.cpp` | `crow-thumbd`: the service, plus `--status`, `--watch-json`, `--pause`, `--resume`, `--scan-now`, `--classify`, `--mounts` |
| `crow/thumbd/Service.*` | Queue, worker pools per location, watched folders, polling, local change watching |
| `crow/thumbd/JobQueue.*` | Priority queue (visible > open folder > watched > background) |
| `crow/thumbd/Renderer.*` | Sources in order: valid cache entry, Google Drive thumbnail, embedded preview / cover art, full decode (via omanta's `ThumbnailCache`, compiled in) |
| `crow/common/LocationHealth.*` | Is each network share reachable? Checks on throwaway threads with a time limit; offline shares are skipped and re-checked. Used by crow-thumbd and by the window |
| `crow/thumbd/DriveSource.*` | Google Drive's own thumbnails: rclone's sign-in (read only, refreshed in memory), folder listings via the Drive API, the changes feed |
| `crow/common/RcloneMountCheck.*` | Mount health check for rclone mounts (shown by `crow-thumbd --mounts`) |
| `crow/thumbd/EmbeddedPreview.*` | Previews inside photos and RAW files (exiv2, partial reads) and cover art in MP3/FLAC/M4A tags |
| `crow/app/QuickStat.*` | `pathKind`: a stat that never waits more than 50 ms on a Drive/NAS path (throwaway thread); "can't reach it" errors count as Unknown, not Missing, so an offline folder still opens; `isNetworkPath`; `sameFilesystemQuick` |
| `crow/app/FolderPoller.*` | Change detection for an open Drive/NAS folder: lists names off-thread every 10 s, one listing at a time |
| `crow/app/NetworkFolder.*` | An open Drive/NAS folder: notices a stalled listing, checks the location, shows remembered rows when slow or unreachable, reloads when it's back |
| `crow/app/FolderMemory.*` | What each Drive/NAS folder last contained, in `~/.cache/crow-files/listings/` |
| `crow/app/NetworkTransfer.*` | Network-safe copies: retry on "couldn't get there" errors, removal of leftover temporary folders, the slow-transfer wording |
| `crow/app/SidebarStatus.*` | The sidebar indicators: Drive/NAS reachability (checked every 30 s) and watched-folder thumbnail progress (crow-thumbd's status) |
| `crow/app/Appearance.*` | `~/.config/crow-files/settings.toml`: the zoom level (50–300%), the sidebar's width and OLED mode, reloaded live, last good settings kept on a mistake |
| `qml/Sizes.qml` | The size tokens: `Sizes.text(n)`, `Sizes.px(n)`, `Sizes.body`, `Sizes.line`, `Sizes.fit(n, room)` |
| `qml/SidebarResizer.qml` | The sidebar's draggable right edge (double-click: the usual width) |
| `crow/app/MenuLayout.*` | `~/.config/crow-files/menus.toml`: parsing (line-numbered errors, last good kept), each menu's layout, the conditions, the placeholders, running commands |
| `crow/app/SidebarLayout.*` | `~/.config/crow-files/sidebar.toml`: parsing (line-numbered errors, last good kept), matching entries, folded sections, and `SidebarModel`, the arranged list the sidebar shows over omanta's PlacesModel; saved searches; the editor's side (`draft`, `arrange`, `save`, `SidebarConfig::render`) |
| `qml/CrowSidebarEditor.qml` | The sidebar editor (main menu → Edit Sidebar…): every row drags anywhere, separator lines |
| `qml/CrowPreferences.qml`, `crow/app/CrowControl.*` | Preferences → Crow Files and Background Thumbnails (zoom, editors, the thumbnail service, watched folders, the bar widget; phase 8: Network Drives, with Change… and Remove on a second click) |
| `qml/CrowNetworkDriveDialog.qml`, `crow/app/NetworkDrives.*` | Add and Change Network Drive (phase 8): the dialog, and the window's side of `crow-netdrive` (list, shares, add, edit, remove, in its own process) |
| `tests/crow/fake-netdrive.sh` | A stand-in `crow-netdrive` for the window tests |
| `install.sh`, `tests/crow/test_install.sh` | The installer (one line from the README; `--yes`, `--dry-run`, `--uninstall`), tested in dry-run mode with stand-in commands |
| `crow/app/SettingsBackup.*`, `tests/crow/tst_settingsbackup.cpp` | Export/import of all settings as one file |
| `tests/crow/tst_crowcontrol.cpp` | Watched-folder edits to locations.toml keep the owner's comments |
| `qml/MenuEditorDialog.qml` | The menu editor: each menu as rows (show/hide, drag or Move Up/Down, Out of a submenu, Edit, Reset, Remove), a form for commands and conditions, and a live preview for sample selections |
| `qml/CrowMenus.qml` | Arranges an omanta menu by that layout each time it opens (items set aside, never destroyed) |
| `tests/crow/tst_menulayout.cpp` | menus.toml: layouts, conditions, placeholders, quoting, mistakes |
| `tests/crow/tst_sidebarlayout.cpp` | sidebar.toml: parsing, matching, arranging, folding, moves kept as moves |
| `qml/CrowOverlay.qml` | Over each window: Ctrl + scroll zoom, the brief zoom percentage, the settings.toml / menus.toml notice |
| `tests/crow/tst_appearance.cpp` | settings.toml: parsing, steps and limits, saving, live hand edits, mistakes |
| `crow/app/AppHealth.*` | The window's shared `LocationHealth` |
| `crow/app/StallWatch.*` | With `CROW_STALL_LOG=FILE`, logs every time the window's thread is late by over 100 ms (the freeze check) |
| `tests/crow/tst_nofreeze.cpp` | Every path check and folder-model call the window makes, against a frozen crow-slowfs mount: each must answer within 100 ms; Drive/NAS listings and searches read no files |
| `crow/app/ThumbHandoff.*` | The app's side of "hand off, don't decode": Drive/NAS thumbnails come from the cache (checked without touching the file) or from crow-thumbd over D-Bus, never from a decode in the window |
| `crow/thumbd/CacheRepair.*` | One-off re-save of thumbnails written before the `savePng` fix (only `Software=omanta` ones), run once by crow-thumbd |
| `crow/thumbd/Crawler.*` | Folder walking on worker threads |
| `crow/thumbd/Index.*` | `~/.local/share/crow-files/index.sqlite`: done / failed / retry-with-backoff, scan times |
| `crow/common/LocationsConfig.*` | `~/.config/crow-files/locations.toml` (toml++), with line-numbered errors |
| `crow/thumbd/DBusApi.*` | Session-bus interface `io.github.RobbieUK1.CrowFiles.Thumbd` |
| `crow/omarchy-plugin/` | Omarchy bar widget for crow-thumbd (manifest, QML, English strings) |
| `crow/packaging/crow-files-bar` | Puts the bar widget on the Omarchy bar or takes it off, backing up `shell.json` first |
| `crow/packaging/*.in` | systemd user unit and D-Bus activation file for `crow-thumbd` |
| `crow/tools/crow-slowfs.cpp` | Slow-storage simulator (FUSE): latency, failures, offline, hung, a read log proving partial reads, and an operation log naming the calling thread. Test tool, not installed |
| `bin/crow-sandbox` | Runs a dev build isolated: own settings/cache, private D-Bus that starts nothing by itself; its own `CROW_LOCATIONS_FILE`, so it never changes the real bar, and `CROW_BACKUP_DIR` for settings exports |
| `bin/crow-slow-demo` | Mounts a fake slow drive of generated pictures for hands-on testing |
| `tests/crow/tst_locationdetector.cpp` | Location detection tests (made-up mount tables only) |
| `tests/crow/tst_handoff.cpp` | Hand-off against a real crow-thumbd and crow-slowfs, inside `bin/crow-sandbox` |
| `tests/crow/tst_slowfs.cpp` | Simulator tests (temp directory only; skipped without FUSE) |
| `tests/crow/tst_jobqueue.cpp`, `tst_locationsconfig.cpp`, `tst_thumbindex.cpp` | Unit tests for the queue, config and index |
| `tests/crow/tst_drivesource.cpp` | Drive source against a pretend Google server in the test (never the real Drive) |
| `tests/crow/tst_embeddedpreview.cpp` | Embedded previews, RAW-style files, cover art, and a partial-read check over crow-slowfs |
| `tests/crow/tst_thumbd.cpp` | Service end to end on generated pictures, including over crow-slowfs and a fake NAS that freezes or disconnects |
| `tests/crow/tst_thumbd_cli.sh` | The real `crow-thumbd` process on a private D-Bus session |
| `crow/netdrive/NetDrives.*` | Network drives (phase 8): checks, fstab lines and Crow Files' marked blocks in `/etc/fstab` and `/etc/davfs2/secrets`, read back and taken out; no I/O |
| `crow/netdrive/helper.cpp` | `crow-netdrive-helper` (`/usr/lib/crow-files/`): the only part run as root, through pkexec; one JSON request; writes its own blocks, sign-in file and folder (`/mnt/network` open to all), changes a drive in place (putting it back if it doesn't reconnect), installs the package a kind needs, connects first and takes it all out again if that fails |
| `crow/netdrive/main.cpp` | `crow-netdrive`: `list`, `shares`, `add`, `edit`, `remove`; checks the sign-in as the owner before asking for the admin password; the sidebar bookmark |
| `crow/packaging/io.github.robbieuk1.crow-files.netdrive.policy` | The polkit action for the helper (admin password, kept a few minutes) |
| `tests/crow/tst_netdrive.cpp` | Network drives against a temp folder standing in for `/`, with stand-in systemctl, pacman, smbclient and pkexec (never the real `/etc`, never a real mount) |

## Converted to size tokens (phase 3)

Every QML file in `qml/` (phase 3 step 1): fixed font sizes became
`Sizes.text(n)`, fixed lengths `Sizes.px(n)` (n is omanta's size at 100%),
hairline borders `Sizes.line`. Dialogs also got `margins`, `clip` and a
width/height that fits the window (`Sizes.fit`). Only the windows' own
default and minimum sizes stay in screen pixels, so a zoomed window still
fits the screen. Each file's edits are marked only where the logic changed
(the token swaps themselves are unmarked, to keep the diff readable).

`AboutDialog`, `BatchRenameDialog`, `Colors`, `CompressDialog`,
`ConfirmDialog`, `ConflictDialog`, `CredentialDialog`, `DialogCloseButton`,
`FileIconView`, `FileListView`, `FilePicker`, `FolderPickerDialog`, `Main`,
`OpsPie`, `PathBar`, `PreferencesDialog`, `PromptDialog`, `PropertiesDialog`,
`ShortcutsDialog`, `Sidebar`, `Tab`, `TabPanes`, `ToolbarButton`,
`VisibleColumnsDialog`.

## Merging upstream

```sh
git fetch upstream --tags
git merge upstream/main          # or a release tag, e.g. v0.1.34
./bin/test                       # omanta's suite must still pass
```

If a merge conflicts, it should only be in files listed above. Resolve by
keeping upstream's change and re-applying the small fork edit. Then update
"Last upstream merge" at the top of this file.
