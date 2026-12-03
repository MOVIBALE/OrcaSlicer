#ifndef slic3r_BundledProfiles_hpp_
#define slic3r_BundledProfiles_hpp_

#include <boost/filesystem/path.hpp>
#include <string>

namespace Slic3r {
class AppConfig;

// Explicit installation from the printer selection wizard.
bool install_bundled_profile(const boost::filesystem::path &resources, const boost::filesystem::path &system,
                             const std::string &vendor);

// Local startup pass, before PresetBundle loads system and inherited user presets.
void sync_bundled_profiles(const boost::filesystem::path &resources, const boost::filesystem::path &system,
                           const AppConfig &config, bool config_updates_enabled);
}

#endif
