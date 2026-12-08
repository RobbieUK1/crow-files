# Crow Files

**Install it — paste this one line into a terminal (Super + Enter):**

```bash
bash <(curl -fsSL https://raw.githubusercontent.com/RobbieUK1/crow-files/main/install.sh)
```

That's all. It builds and installs Crow Files, starts background thumbnails,
finds your Google Drive folder (or offers to connect one), and asks whether
to make Crow Files your file manager and put its widget on the Omarchy bar.
It takes a few minutes, and running it again updates Crow Files.

---

A file manager for [Omarchy](https://omarchy.org), built on
**[omanta](https://github.com/28allday/omanta)** by
**[28allday](https://github.com/28allday)**. Everything omanta does still
works the same way (see omanta's own README at the end of this page), and all
credit for it belongs to its author. Crow Files adds the features below.

**Contents:** [What Crow Files adds](#what-crow-files-adds) ·
[GitHub projects in folders](#github-projects-in-folders) ·
[Good to know](#good-to-know) · [omanta's README](#omanta)

## What Crow Files adds

### Thumbnails on Google Drive and NAS folders

- **Made in the background** by a small service (`crow-thumbd`), so pictures
  appear without the window ever waiting on the network.
- **Google Drive thumbnails come straight from Google**: nothing is
  downloaded to make them.
- **Cheapest source first:** an existing thumbnail, then Google's, then a
  preview already embedded in the file (photos, RAW files, album art), and
  only then the whole file.
- **Visible files first**, then the rest of the open folder, then
  **watched folders** crawled in the background, so they're ready before you
  open them.
- **Shared thumbnail cache:** the standard one, so other apps reuse them.
- **Status on the Omarchy bar** (optional widget): busy, paused or offline.
  Click it to pause or resume.

### Browsing slow and offline storage

- **The window never freezes** on a slow or stuck Drive or NAS. Every check
  of a network folder has a time limit.
- **Folders you've visited are remembered** (names, sizes, dates, never the
  contents). An offline folder still shows what was there, with its
  thumbnails, and says when it was last seen. It reloads by itself once the
  location answers again.
- **Status in the sidebar** for Drive and NAS entries: a faint **•** when
  connected, **offline** when not, and progress (**42%**) while a watched
  folder's thumbnails are made. Hover over the entry for details.
- **Safer copies over the network:** a copy that drops out is retried after
  2, 5, 15 and 30 seconds, and a very slow transfer says so.
- **Fast moves on a NAS:** a move within a share is one quick rename on the
  NAS, and the result shows at once.

### Network drives

- **Add Network Drive…** (main menu, the Network view, or Preferences): SMB
  (Windows and most NAS boxes), NFS, SFTP (SSH) or WebDAV (Nextcloud and
  similar). **Find Shares** lists what an SMB server offers.
- **Permanent:** the drive goes into the computer's own drive list
  (`/etc/fstab`), so it's there after every restart, connects by itself when
  opened, and other programs (Plex, say) see it too. It appears in the
  sidebar under the name you gave it.
- **Checked before anything changes:** the user name and password are tried
  first; then the admin password is asked for once; a drive that doesn't
  connect is taken out again, so nothing half-made is left behind.
- **Tidy and reversible:** Crow Files only touches its own clearly marked
  lines in `/etc/fstab` (a copy is kept as `/etc/fstab.crow-files.bak`);
  passwords go in files only the system can read. Drives you set up by hand
  are listed in Preferences but never changed. Remove a drive with a
  right-click on it in the sidebar, or in Preferences; nothing on the server
  is deleted.
- **Change a drive** (right-click it in the sidebar → Change Network
  Drive…, or Change… in Preferences): server, share, user name, password
  or name. It keeps its folder, so anything using it keeps working; leave
  the password empty to keep the saved one. If the changed drive doesn't
  connect, it's left exactly as it was.
- **Missing tools are installed when first needed** (`nfs-utils`, `sshfs`,
  `davfs2`). SFTP signs in with your SSH key, never a stored password.
- From a terminal: `crow-netdrive list`, `crow-netdrive remove ID`.

### Size and look

- **One zoom for everything** (Ctrl + / Ctrl − / Ctrl 0, or Ctrl + scroll):
  text and icons together, in every window and dialog, 50% to 300%.
- **Resizable sidebar:** drag its edge; double-click it for the usual width.
- **OLED black mode:** true-black backgrounds that keep your Omarchy theme's
  colours (Preferences → Appearance).

### Right-click menus you can rearrange

- **Every item can be changed**, built-in ones included: show or hide,
  reorder, rename, change its icon, or move it into a submenu.
- **Your own commands**, with `%f` (the files), `%d` (the folder) and `%n`
  (the names). Each command can run in a terminal, ask first, or refresh the
  folder afterwards.
- **Conditions:** file type, extension, path, location (local, NAS, Drive),
  how many items are selected, file or folder.
- **Separate menus** for files, folders, empty space, sidebar entries, and
  tabs (Crow Files adds a tab menu: New Tab, Reload, Copy Location, Close
  Other Tabs, Close Tabs to the Right).
- **A built-in editor:** main menu → **Edit Menus…**, with drag to reorder
  and reset per item. Or edit `menus.toml` by hand.
- **Menus fit their longest item**, so labels are never cut short.

### A sidebar you can rearrange

- **Sections** can be renamed, reordered, folded, hidden or added.
- **Entries** can be renamed, given another icon, moved between sections,
  pinned or hidden, including automatic ones such as drives.
- **Your own folders and saved searches**, for example "pictures changed
  this week", and **separator lines** between entries.
- **A built-in editor:** main menu → **Edit Sidebar…**, or edit
  `sidebar.toml` by hand. Drag any row where you want it: an entry goes
  under the heading above where you drop it, and dragging a heading takes
  its whole section along.
- **Hover over any entry with a status mark** to read its details.

### Preferences, settings and version

- **Preferences → Crow Files** (Ctrl + ,): zoom, sidebar width, the menu and
  sidebar editors, background thumbnails (status, pause, watched folders),
  the bar widget, and GitHub projects.
- **Export / Import** of every setting as one readable file (Preferences →
  Crow Files → All Settings).
- **Hand-editable settings** in `~/.config/crow-files/`. A mistake never
  breaks anything: Crow Files keeps the last good settings and tells you the
  line.
- **Its own version number** in About (for example "Version 0.7,
  build 96"), alongside the omanta version it's based on.

## GitHub projects in folders

GitHub keeps all your projects in one long flat list, with no folders. Crow
Files lets you **file them in ordinary folders on your computer**, and
**GitHub follows the structure you make**. It's an organiser, not a drive:
nothing downloads by itself, and nothing you save is uploaded behind your
back.

### Setting it up

1. Install the GitHub command-line tool and sign in once:
   `sudo pacman -S github-cli && gh auth login`
2. In Crow Files, open **Preferences → GitHub Projects** and switch on
   **Keep GitHub Projects in Folders**.

When you switch it on, Crow Files:
- makes `~/GitHub` (if it doesn't exist);
- adds a **GitHub** entry to the sidebar (unless you already have one);
- starts a background helper (`crow-github`, a user service);
- puts a **cloud folder** in `~/GitHub/Unsorted` for each of your projects.

Switching it off stops the helper and leaves your folders exactly as they
are. It only removes the sidebar entry if Crow Files added it.

### The three kinds of folder

| In `~/GitHub` | What it is | Looks like |
| --- | --- | --- |
| **Cloud folder** | A project that isn't downloaded. It holds only a small hidden note (`.crow-github`) naming the project. | Folder with a cloud |
| **Downloaded project** | A real copy of the project's code, with its history. | Plain folder |
| **Group** | Any other folder, such as `Android`, `Linux/Active` or `Omarchy/Themes`. Groups can be nested. | Plain folder |

Cloud folders and downloaded projects are recognised by their note or their
link to GitHub, not by their folder name, so you can file them anywhere and
name the folder as you like.

### Filing projects

- **Drag a project into a group** and GitHub gives it a **topic** for each
  group it's in. For example, `Linux/Active/my-tool` gets the topics `linux`
  and `active`. Move it, and the topics follow.
- **Rename a group**, and every project inside gets the new topic instead.
- **Archived folders:** any folder called **Archived**, at any level (for
  example `Linux/Archived`), archives its projects on GitHub (read-only).
  Moving a project out un-archives it.
- **Unsorted:** new projects arrive here. It gives no topic.
- **Your own topics are never touched.** The helper remembers which topics
  it added, and only ever removes those.
- **The index page:** a private project called `GitHub-Index`, made for
  you, whose front page shows your whole folder tree. Each project is
  linked, with its description and private, public or archived marks. Each
  group heading links to GitHub's list of the projects with that topic.

### Right-click menu (inside `~/GitHub`)

| Item | What it does |
| --- | --- |
| **Download from GitHub** | Turns a cloud folder into a downloaded copy, in the same place. On a group: **Download from GitHub (Everything Inside)**. |
| **Remove Download (Keep on GitHub)** | Turns a downloaded copy back into a cloud folder. The copy goes to the Trash. **Refused** if anything in it isn't on GitHub yet: unsaved changes, saved changes not uploaded, or work set aside. |
| **Open on GitHub** | Opens the project's page in your browser. |
| **Rename on GitHub…** | Asks for the new name, then shows the new address and asks you to confirm. Renames the project on GitHub (GitHub forwards the old address), and the folder follows. |
| **Make Public on GitHub…** / **Make Private on GitHub…** | Always asks first, and names the project and its link. Making a project public shows all its code and history to everyone, including any passwords ever saved in it. Making one private removes its stars and watchers. |

Progress and results show in the status bar at the bottom of the window.
Archived projects can't be renamed or made public or private (GitHub keeps
them as they are), so move them out of Archived first.

### The sidebar entry

The **GitHub** entry shows how the helper is doing. Hover over it for
details:

- **•** in step with GitHub (and when it last checked);
- **offline**: GitHub couldn't be reached, or you need to sign in again
  (the reason is given);
- **not running**: the helper hasn't checked in for 25 minutes.

### How it keeps in step

- The helper watches `~/GitHub`. After you stop moving things it waits 15
  seconds, then updates GitHub: topics, archiving and the index page.
- Every 10 minutes it also looks for new projects on GitHub and adds a
  cloud folder for each one in `Unsorted`.
- **What it changes on GitHub is only** topics, the archived setting, and
  the index page. It never deletes or moves projects, and never changes
  their code or history. Renaming and making a project public or private
  only happen when you choose them from the menu and confirm.
- **Projects owned by someone else** (for example a copy of another
  person's project) are left alone.
- **Problems are reported, not guessed at**: for example the same project
  in two places, or a cloud folder dropped inside a project. They show in
  the sidebar tooltip and in `crow-github status`.
- Signing in is handled by the GitHub tool (`gh`) and your system keyring.
  Crow Files never stores a GitHub token.

### From a terminal

Everything the menus do is also a command:

```bash
crow-github status        # what's in ~/GitHub, and what needs a look
crow-github plan          # what would change on GitHub (changes nothing)
crow-github download FOLDER…          # download cloud folders
crow-github remove-download FOLDER…   # back to cloud folders (refused if work isn't on GitHub)
crow-github move-in FOLDER…           # bring a copy made elsewhere into ~/GitHub, in place of its cloud folder
crow-github rename FOLDER NEW-NAME
crow-github visibility FOLDER public|private
crow-github open FOLDER
```

**Already have projects downloaded somewhere else?** `crow-github move-in`
moves each copy into the place of its cloud folder. It's a rename on the
same disk: nothing is copied, uploaded or overwritten, and unsaved work
moves with it. It refuses if the project already has a downloaded copy in
`~/GitHub`.

**Files:** settings in `~/.config/crow-files/github.toml` (the folder, the
`Unsorted` and `Archived` names, and the index project's name); the
helper's notes in `~/.local/share/crow-files/`. The service is
`crow-github.service`, and `journalctl --user -u crow-github` shows what it
did.

## Good to know

- **Google Drive** is reached through an [rclone](https://rclone.org) mount.
  For the fastest Drive thumbnails, give rclone its own Google client ID
  ([rclone's guide](https://rclone.org/drive/#making-your-own-client-id)).
  Without one, thumbnails still appear, but some are made by reading the
  picture instead of asking Google.
- **Thumbnail service:** `crow-thumbd --status` shows what it's doing.
- **To update:** run the install line again.
- **To remove it:** `~/.local/src/crow-files/install.sh --uninstall` (or the
  `install.sh` in your copy). Your settings, Drive folder and `~/GitHub` stay.

See [docs/SPEC.md](docs/SPEC.md) for the design and [FORK.md](FORK.md) for
every change made to omanta. Licensed under MIT, keeping omanta's original
copyright notice (see [LICENSE](LICENSE)).

---

*The rest of this page is omanta's own README, kept as it is.*

# omanta

A native file manager for [Omarchy](https://omarchy.org), built with Qt Quick
and GIO as a drop-in replacement for GNOME Files (Nautilus) — same
keybindings, same launch semantics, same D-Bus integration, themed by your
Omarchy theme.

![omanta](docs/screenshot.png)

> **Testing preview.** omanta installs *alongside* your existing file manager
> and stays out of the way until you choose it. The only thing it adds by
> itself is a switch in the Omarchy Toggle menu. The switch flips between the
> two and restores the stock setup byte-identically. Please file issues for
> anything that doesn't behave exactly as you'd expect.

## What you get

- List and grid views, tabs, split view (F3), tree expansion, breadcrumbs +
  Ctrl+L, type-ahead, configurable columns
- Adjustable icon sizes in both views: Ctrl++ / Ctrl+- to resize, Ctrl+0
  to reset, or use View Options → Icon Size. List and grid each keep their
  own size, shared by every window and remembered after a restart.
- Theme-coloured folders with two-tone panels and special-location symbols;
  small icons simplify their detail for clarity.
- All write operations — copy/cut/paste (system clipboard, interops with
  other file managers), move, rename, batch rename, trash, delete — with
  undo/redo and a progress popover
- Thumbnails (images, video, PDF) via the freedesktop spec, sharing the
  system-wide cache
- Places sidebar: devices with mount/unmount/eject, Network (`smb://`,
  `sftp://`) with credential prompts, Trash, Recent, Starred, bookmarks.
  F9 shows or hides it, and the choice is remembered. In a narrow window
  (tiled side by side on a laptop, say) it tucks itself away; F9 or the
  sidebar button slides it back over the files. Drag a folder onto the
  sidebar and a "New Bookmark" row appears to drop it on (Ctrl+D bookmarks
  the folder you are in, including remote ones)
- Drag and drop between folders, tabs, the sidebar and other applications.
  A label under the drag image says what letting go will do — move within a
  filesystem, copy across one, Ctrl forces a copy, Shift forces a move —
  and it changes as you press the keys
- Hidden files: Ctrl+H or Preferences → Show Hidden Files, remembered
  after a restart
- Quick preview: Space (or right-click → Preview) shows the selected file in
  Sushi, the previewer stock Omarchy ships — zoomable images, text,
  Markdown, PDF, audio, video, and office files when LibreOffice is
  installed. Arrow keys step through the folder; Space or Escape closes it
- Open With: right-click a file, including one on a share, to open it in
  any app registered for its type, or "Other Application…" to choose one
  and set the default. Other lists the same applications as the app
  launcher, so one that is not registered for the type can be added and
  then opened or set as the default
- Move to… and Copy to… in the right-click menu: pick a destination folder
  and the selection goes there, with the same name-clash dialog as paste
- Copy Path in the right-click menu: the selected files' full paths as text,
  one per line
- Reorder bookmarks: hold a bookmark until it fills, then drag it into place
  (or right-click → Reorder Bookmarks); Escape or a click elsewhere finishes.
  The hold time is in Preferences → Sidebar
- New Folder from the + button beside search, Ctrl+Shift+N, or right-click
- Search: recursive filename plus full-text (via `localsearch`), date and
  type filters
- Compress/extract (zip, tar.xz, 7z, encrypted zip), "Extract to…"
- Omarchy theming end to end — follows your active theme live, not just
  light/dark
- Custom context-menu actions from simple TOML files — no extension API
  needed (Omarchy's transcode/LocalSend/Omarchy-Send menu items ship
  included, plus Dropbox share links if you use Dropbox). An action can
  declare a setting that shows up in Preferences, and any action can be
  switched off there — see `examples/actions/` for one
- Multi-window single instance, `org.freedesktop.FileManager1` — "open
  containing folder" from browsers and other apps just works
- Its own file chooser: when omanta is the default, the Open and Save
  dialogs of other apps are omanta too — same sidebar, path bar and views,
  a preview of the selected file, the app's file types to choose from
  (files of other types are dimmed), and a Replace question before saving
  over a file. See [The file chooser](#the-file-chooser)

Completed work from a failed or cancelled copy/move remains undoable when it
has not replaced existing files. These partial batches cannot be redone.
Extraction Undo preserves later additions, edits, and replacement files by
refusing to remove an output that has changed.

## Install

Grab the package from the [latest release](https://github.com/28allday/omanta/releases)
and install it:

```bash
curl -LO https://github.com/28allday/omanta/releases/download/v0.1.33/omanta-0.1.33-1-x86_64.pkg.tar.zst
sudo pacman -U omanta-0.1.33-1-x86_64.pkg.tar.zst
```

(The package is unsigned, so pacman won't install it straight from a URL —
download it first and install the local file.)

Or build it yourself:

```bash
git clone https://github.com/28allday/omanta.git
cd omanta/packaging
makepkg -si
```

On ARM (aarch64 — Arch Linux ARM, Asahi, ARM laptops and VMs) there is no
prebuilt package yet, so build it this way. The code has nothing
architecture-specific, and `makepkg` needs only `base-devel` plus the
build tools it installs for you.

Installing changes none of your defaults — Nautilus (or whatever you use)
remains the file manager until you switch.

## Switching

The first time you open omanta, it adds an **Omanta File Manager** row to
the Omarchy Toggle menu (`SUPER+CTRL+O`). Select it to switch either way.
It shows a ✓ while omanta is the default, so the menu doubles as a status
check. If you remove the row, omanta won't add it back.

omanta's **Preferences → Default File Manager** has the same controls:
one switch makes omanta the default, the other shows or hides the
Toggle-menu row.

From a terminal:

```bash
omanta-switch omanta     # make omanta the default
omanta-switch nautilus   # back to stock
omanta-switch toggle     # flip
omanta-switch status     # what's active right now
```

`omanta-switch install-menu` and `omanta-switch remove-menu` add and remove
the Toggle-menu row. The row appears or disappears straight away, with no
shell restart.

Switching makes omanta (or Nautilus) the default everywhere at once:
`SUPER+SHIFT+F`, folders opened from other apps, and double-clicked
archives. It works by flipping the xdg-mime defaults and writing a
managed, clearly-marked block to `~/.config/hypr/bindings.lua` —
Omarchy's own files are never modified, no logout needed, and switching
back restores your configuration byte-for-byte. It also drops a user-level
D-Bus `.service` file for `org.freedesktop.FileManager1`, so "show in
folder" from a browser starts omanta (with `--service`, no extra window)
instead of activating Nautilus when neither is running. One note:
whichever file manager has windows open keeps that name until its last
window closes, so close the other one's windows after switching; omanta
takes the name over on its own once Nautilus exits.

## The file chooser

When omanta is the default (see above), the Open, Save and Select Folder
dialogs that other apps show are omanta's own. Apps ask the desktop for a
file through `xdg-desktop-portal`; switching to omanta names omanta as the
portal's file chooser, and switching back hands it to the GTK one again.
If you switched to omanta before version 0.1.27, run `omanta-switch omanta`
once more to turn the file chooser on.

- **Open**: pick a file (or several, when the app allows it) and press
  Enter, double-click it, or use the Open button. The panel on the right
  previews the selection; the panel button at the top right hides it. The **Show** menu at the
  bottom lists the file types the app accepts; files of other types stay
  visible but dimmed, and cannot be picked.
- **Save**: the name box at the top is ready to type in, with the name
  (not the extension) selected. Click a file to reuse its name. Saving
  over an existing file asks first. The + button makes a new folder.
- **Select Folder**: only folders are listed. Enter or double-click walks
  into a folder; the button (or Ctrl+Enter) chooses the selected folder,
  or the one you are in when nothing is selected.
- Anywhere: Ctrl+L or typing `/` or `~` starts typing a path, Ctrl+F
  searches, Ctrl+H shows hidden files, Alt+←/→/↑ go back, forward and up,
  Escape cancels.

Which apps use it: everything that asks the desktop portal for its
dialogs, such as Chromium-based browsers, GTK 4 apps and Flatpaks. An app
that draws its own GTK dialog without asking the portal keeps showing the
GTK one.

How it is wired, for the curious: the package installs
`/usr/share/xdg-desktop-portal/portals/omanta.portal` and a D-Bus service
that starts `omanta --portal` on demand (it lingers a few minutes after the
last dialog, then exits). `omanta-switch omanta` adds
`org.freedesktop.impl.portal.FileChooser=omanta` to
`~/.config/xdg-desktop-portal/hyprland-portals.conf` — creating that file
as a copy of the system one if you have none — restarts
`xdg-desktop-portal` so it takes effect, and adds a Hyprland rule that
floats the picker window, fully opaque so the app behind it never shows
through. `omanta-switch nautilus` removes the line (or the whole file, if
omanta created it). `omanta-switch status` shows which file chooser is
active.

## Uninstall

```bash
omanta-switch nautilus && omanta-switch remove-menu   # stock default, no menu row
sudo pacman -R omanta
```

## Requirements

Arch with Omarchy. Dependencies (`qt6-base`, `qt6-declarative`, `glib2`,
`gvfs`, `libarchive`, `tinysparql`) are all in Omarchy's default install or
pulled automatically. Optional: `gvfs-smb`/`gvfs-mtp`/`gvfs-gphoto2` for
network shares, phones and cameras, `ffmpegthumbnailer` for video
thumbnails, `localsearch` for full-text search.

## Hacking on it

These scripts work from any directory:

```bash
./bin/build      # cmake + ninja into build/, then run ./build/omanta
./bin/test       # the headless suites (ctest, ~25s)
./bin/test-sanitizers # Clang ASan, UBSan and leak checks
./bin/install    # user-local install: ~/.local/bin symlink, desktop entry, icon
```

`./bin/install` never touches `/usr` or pacman, and installs alongside your
existing file manager — later rebuilds are picked up without reinstalling. For
a real package instead, use the `makepkg -si` route above.

Requires `cmake`, `ninja` and the Qt 6 development packages in addition to the
runtime dependencies above.

The Empty Trash integration test also needs `bubblewrap` and GVfs. It runs
with a separate filesystem, home directory and D-Bus session; it is skipped
when those dependencies are unavailable. The full-disk and permission tests
also require `bubblewrap`. See the [validation report](docs/validation-v0.1.13.md)
for the latest integration checks and their limits.

## License

MIT
