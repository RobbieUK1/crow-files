#pragma once

// crow-files: the window's one view of which Drive/NAS locations answer,
// shared by the folder views (NetworkFolder) and the sidebar
// (SidebarStatus). Main thread only.

namespace crow {

class LocationHealth;

LocationHealth &locationHealth();

} // namespace crow
