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
| `src/main.cpp` | Display name "Crow Files" (internal app name stays `omanta`) |
| `qml/Main.qml` | Window title ends in "— Crow Files" |
| `qml/AboutDialog.qml` | About dialog shows "Crow Files", "Based on omanta <version>", and credits 28allday with a link to their GitHub |
| `README.md` | Crow Files header crediting omanta and 28allday, with links |
| `packaging/omanta.desktop` | Launcher name "Crow Files" (file name and `Exec` unchanged) |
| `packaging/PKGBUILD` | Package `crow-files`, builds from this checkout, `provides`/`conflicts` omanta |
| `LICENSE` | Adds the Crow Files copyright line beside omanta's |
| `.gitignore` | Ignores makepkg output in `packaging/` |
| `CMakeLists.txt` | One `add_subdirectory(crow)` line at the end, to build the fork's own code |

## Files added by the fork

| File | What |
| --- | --- |
| `FORK.md` | This list |
| `CLAUDE.md` | Rules for AI agents working in this repo |
| `docs/SPEC.md` | The Crow Files spec (v2) |
| `crow/CMakeLists.txt` | Builds everything below; tests are registered here too |
| `crow/common/LocationDetector.*` | Local / NAS / Drive detection from mountinfo + rclone.conf (shared code) |
| `crow/thumbd/main.cpp` | `crow-thumbd` (step 1: `--classify`, `--mounts` diagnostics only) |
| `crow/tools/crow-slowfs.cpp` | Slow-storage simulator (FUSE): latency, failures, offline, hung. Test tool, not installed |
| `bin/crow-slow-demo` | Mounts a fake slow drive of generated pictures for hands-on testing |
| `tests/crow/tst_locationdetector.cpp` | Location detection tests (made-up mount tables only) |
| `tests/crow/tst_slowfs.cpp` | Simulator tests (temp directory only; skipped without FUSE) |

## Converted to size tokens (phase 3)

None yet.

## Merging upstream

```sh
git fetch upstream --tags
git merge upstream/main          # or a release tag, e.g. v0.1.34
./bin/test                       # omanta's suite must still pass
```

If a merge conflicts, it should only be in files listed above. Resolve by
keeping upstream's change and re-applying the small fork edit. Then update
"Last upstream merge" at the top of this file.
