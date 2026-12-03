#include "BundledProfiles.hpp"

#include "AppConfig.hpp"
#include "PresetBundle.hpp"
#include "Utils.hpp"

#include <boost/algorithm/string/predicate.hpp>
#include <boost/filesystem.hpp>
#include <boost/interprocess/sync/file_lock.hpp>
#include <boost/interprocess/sync/scoped_lock.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <nlohmann/json.hpp>

namespace Slic3r {
namespace fs = boost::filesystem;

static bool install_if_needed(const fs::path &resources, const fs::path &system, const std::string &vendor, bool force)
{
    const auto manifest = resources / (vendor + ".json");
    const auto installed = system / manifest.filename();
    const auto target = system / vendor;
    // Two application instances may share a system directory. Keep the version check,
    // staging directory swap and manifest commit together under one vendor lock.
    const auto lock_path = system / (vendor + ".lock");
    if (!boost::nowide::ofstream(lock_path.string(), std::ios::app))
        return false;
    boost::interprocess::file_lock file_lock(lock_path.c_str());
    boost::interprocess::scoped_lock<boost::interprocess::file_lock> lock(file_lock);

    const Semver resource_version = get_version_from_json(manifest.string());
    if (!force && fs::is_regular_file(installed) && fs::is_directory(target)) {
        const Semver local_version = get_version_from_json(installed.string());
        if (local_version.maj() == resource_version.maj() && local_version.min() == resource_version.min() &&
            local_version >= resource_version)
            return true;
    }
    auto skip_asset = [](const std::string name) {
        return boost::iends_with(name, ".stl") || boost::iends_with(name, ".png") || boost::iends_with(name, ".svg") ||
               boost::iends_with(name, ".jpeg") || boost::iends_with(name, ".jpg") || boost::iends_with(name, ".3mf");
    };
    auto valid_tree = [&](const fs::path &staging) {
        if (vendor != PresetBundle::SM_BUNDLE)
            return fs::is_directory(staging / PRESET_PRINTER_NAME) || fs::is_directory(staging / PRESET_FILAMENT_NAME) ||
                   fs::is_directory(staging / PRESET_PRINT_NAME);
        boost::nowide::ifstream stream(manifest.string());
        const auto index = nlohmann::json::parse(stream);
        for (const char *list : {"machine_model_list", "machine_list", "process_list", "filament_list"})
            for (const auto &entry : index.at(list))
                if (!fs::is_regular_file(staging / entry.at("sub_path").get<std::string>()))
                    return false;
        for (const char *rule : {"filament_hot_bed_nozzles.json", "filament_compatibility.json", "filament_allow_list.json"})
            if (!fs::is_regular_file(staging / PRESET_FILAMENT_NAME / rule))
                return false;
        return true;
    };
    // Publish the version only after all preset and rule files are in place. An
    // interrupted upgrade still has the old version and can retry at next startup.
    const auto pending = system / (vendor + ".json.new");
    std::string error;
    if (copy_file(manifest.string(), pending.string(), error, false) != CopyFileResult::SUCCESS)
        return false;
    if (!atomic_replace_directory(resources / vendor, target, skip_asset, valid_tree)) {
        fs::remove(pending);
        return false;
    }
    fs::permissions(pending, fs::owner_read | fs::owner_write | fs::group_read | fs::others_read);
    if (auto ec = rename_file(pending.string(), installed.string())) {
        BOOST_LOG_TRIVIAL(error) << "Could not install " << installed << ": " << ec.message();
        return false;
    }
    BOOST_LOG_TRIVIAL(info) << "Installed bundled profiles: " << vendor << " " << resource_version.to_string();
    return true;
}

bool install_bundled_profile(const fs::path &resources, const fs::path &system, const std::string &vendor)
{
    return install_if_needed(resources, system, vendor, true);
}

void sync_bundled_profiles(const fs::path &resources, const fs::path &system, const AppConfig &config, bool config_updates_enabled)
{
    for (const auto &entry : fs::directory_iterator(resources)) {
        const auto &manifest = entry.path();
        if (!is_json_file(manifest.string()))
            continue;
        const auto vendor = manifest.stem().string();
        const bool library = vendor == PresetBundle::ORCA_FILAMENT_LIBRARY;
        if (library || vendor == PresetBundle::SM_BUNDLE || config.vendors().count(vendor)) {
            if (!install_if_needed(resources, system, vendor, library || !config_updates_enabled))
                throw RuntimeError("Could not install bundled profiles for " + vendor);
        } else if (config_updates_enabled && fs::exists(system / manifest.filename())) {
            fs::remove(system / manifest.filename());
            fs::remove_all(system / vendor);
        }
    }
}
} // namespace Slic3r
