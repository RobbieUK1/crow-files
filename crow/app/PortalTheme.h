#pragma once

// crow-files: the file chooser (`omanta --portal`) and Qt platform themes
// that ask xdg-desktop-portal for settings while the app starts.
//
// xdg-desktop-portal starts the chooser at login and waits (25 s) for it to
// take its D-Bus name. A theme plug-in that, while QGuiApplication is being
// made, reads the portal's settings and waits for the answer (qtengine, set
// by Omarchy since December 2026) waits on that same portal: neither answers
// until the portal gives up, and the session then has no file chooser at
// all. So the chooser loads Qt's plain theme instead and applies the
// plug-in's look (icon theme, font) itself, from its settings file.

#include <QString>

namespace crow {

// Before QGuiApplication: for `--portal`, swap a theme known to wait on the
// portal for Qt's generic one. Returns the theme set aside ("" if none).
QString avoidPortalThemeWait(int argc, char *argv[]);

// After QGuiApplication: apply what the set-aside theme would have (only
// qtengine is known: ~/.config/qtengine/config.json, iconTheme and font).
void applySetAsideTheme(const QString &theme);

} // namespace crow
