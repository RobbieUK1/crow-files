# CLAUDE.md — Crow Files

Crow Files is a personal fork of omanta, a Qt 6 Quick / GIO file manager for
Omarchy. Read **docs/SPEC.md** and **FORK.md** at the start of every session.

## The owner

- The owner doesn't code. Explain what to test in plain language, one step at
  a time, and end each step with something they can try in a few minutes.
- The owner tests each step on the real machine. You don't.

## How to work

- Work one phase at a time (spec, "Build phases"). Don't start a phase until
  the previous one's "Done when" checks pass. Update the spec and FORK.md when
  a decision changes.
- Change as little of omanta as possible. Put new work in new files. Where an
  omanta file must change, keep the edit small (a hook or a call into new
  code) and mark it with a `crow-files:` comment.
- List every touched omanta file in FORK.md, in the same commit.
- Keep internal names (`omanta` binary, `Omanta` QML module, config paths
  under `~/.config/omanta/`) so upstream merges stay easy. Fork-only config
  lives in `~/.config/crow-files/`.
- No plugin loading. Custom actions are configuration.
- Confirm current versions of any new library before adding it.

## Hard rules

- Never run tests or experiments against real folders, the real Google Drive
  mount or the real NAS. Use generated fixtures in a temp directory.
- No blocking I/O on the UI thread.
- No fixed pixel sizes in new or touched QML; use the size tokens (from
  phase 3; until they exist, don't add new fixed sizes beyond what the
  surrounding omanta code already does).
- Never write to `rclone.conf`. Tokens go in the system keyring, never in
  plain config.
- Run `./bin/test` before every commit, and `./bin/test-sanitizers` before
  merging a phase. All must pass.
- The GitHub repo (RobbieUK1/crow-files) is public since 2026-12-02: never
  commit personal details (the owner's email, NAS name, home paths); commits
  use the owner's GitHub no-reply address. Don't send changes upstream unless
  the owner asks.

## Code layout

- Fork code lives in `crow/` (built by `crow/CMakeLists.txt`); its tests in
  `tests/crow/`. omanta's code stays in `src/`, `qml/`, `tests/`.
- Use `crow-slowfs` (or `bin/crow-slow-demo`) for anything that needs slow,
  failing or offline storage. It mounts a temp folder, never real data.
- Hands-on checks of dev builds go through `bin/crow-sandbox`, never the
  owner's real settings, cache or running service. A plain
  `dbus-run-session` is not enough: it starts installed services (portals,
  the installed crow-thumbd) on demand, and the portal crashes on exit.

## Commands

| What | Command |
| --- | --- |
| Build | `./bin/build` |
| Tests | `./bin/test` |
| Sanitizer run | `./bin/test-sanitizers` (needs `clang`) |
| Run the dev build | `./build/omanta` |
| Build and install the package | `cd packaging && makepkg -si` |
| Thumbnail service status | `crow-thumbd --status` (`--pause`, `--resume`, `--scan-now`) |
| Service logs | `journalctl --user -u crow-thumbd` |
| Where is a path? (local/nas/drive) | `./build/crow/crow-thumbd --classify PATH` |
| Try a dev build in isolation | `./bin/crow-sandbox DIR ./build/omanta` (or `./build/crow/crow-thumbd`) |
| Fake slow drive for testing | `./bin/crow-slow-demo` (`offline`, `hang`, `stop`) |
| Switch default file manager | `omanta-switch omanta` / `omanta-switch nautilus` |
