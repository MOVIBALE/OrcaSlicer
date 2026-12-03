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
#ifdef _WIN32
#include <windows.h>
#endif

namespace Slic3r {
namespace fs = boost::filesystem;

static bool skip_asset(const std::string &name)
{
    return boost::iends_with(name, ".stl") || boost::iends_with(name, ".png") || boost::iends_with(name, ".svg") ||
           boost::iends_with(name, ".jpeg") || boost::iends_with(name, ".jpg") || boost::iends_with(name, ".3mf");
}

static bool same_contents(const fs::path &a, const fs::path &b)
{
    if (!fs::is_regular_file(a) || !fs::is_regular_file(b) || fs::file_size(a) != fs::file_size(b))
        return false;
    std::string left, right;
    try {
        load_string_file(a, left);
        load_string_file(b, right);
    } catch (const std::ios_base::failure &) {
        return false;
    }
    return left == right;
}

// OrcaFilamentLibrary uses directory discovery and has empty manifest lists.
// Compare the actual deployable files, including same-version changes and missing children.
static bool same_tree(const fs::path &source, const fs::path &target)
{
    size_t expected = 0, installed = 0;
    for (const auto &entry : fs::recursive_directory_iterator(source)) {
        const auto dest = target / entry.path().lexically_relative(source);
        if (fs::is_directory(entry)) {
            if (!fs::is_directory(dest))
                return false;
            continue;
        }
        if (!fs::is_regular_file(entry) || skip_asset(entry.path().filename().string()))
            continue;
        if (!same_contents(entry.path(), dest))
            return false;
        ++expected;
    }
    for (const auto &entry : fs::recursive_directory_iterator(target))
        if (fs::is_regular_file(entry) && !skip_asset(entry.path().filename().string()))
            ++installed;
    return expected == installed;
}

static bool commit_manifest(const fs::path &pending, const fs::path &installed)
{
#ifdef _WIN32
    if (MoveFileExW(pending.c_str(), installed.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    const DWORD reason = GetLastError();
    if (reason != ERROR_SHARING_VIOLATION && reason != ERROR_ACCESS_DENIED)
        return false;

    // An ordinary reader may share writes but disallow deleting its manifest.
    // Open without truncation and lock its bytes before touching the original.
    std::string replacement;
    load_string_file(pending, replacement);
    HANDLE file = CreateFileW(installed.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    ScopeGuard close([&] { CloseHandle(file); });
    OVERLAPPED range{};
    if (!LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &range))
        return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart > MAXDWORD || replacement.size() > MAXDWORD)
        return false;
    std::string original(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!ReadFile(file, original.data(), static_cast<DWORD>(original.size()), &read, nullptr) || read != original.size())
        return false;
    auto write_bytes = [&](const std::string &bytes) {
        LARGE_INTEGER start{};
        DWORD written = 0;
        return SetFilePointerEx(file, start, nullptr, FILE_BEGIN) &&
               WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size() &&
               SetEndOfFile(file) && FlushFileBuffers(file);
    };
    if (write_bytes(replacement))
        return true;
    if (!write_bytes(original))
        throw RuntimeError("Failed to restore the previous vendor manifest: " + installed.string());
    return false;
#else
    boost::system::error_code ec;
    fs::rename(pending, installed, ec);
    return !ec;
#endif
}

static bool install_if_needed(const fs::path &resources, const fs::path &system, const std::string &vendor, bool allow_downgrade)
{
    const auto manifest = resources / (vendor + ".json");
    const auto installed = system / manifest.filename();
    const auto source = resources / vendor;
    const auto target = system / vendor;
    const auto staging = system / (vendor + ".new");
    const auto backup = system / (vendor + ".old");
    const auto pending = system / (vendor + ".json.new");
    const Semver resource_version = get_version_from_json(manifest.string());
    auto current = [&] {
        if (!fs::is_regular_file(installed) || !fs::is_directory(target))
            return false;
        const Semver local = get_version_from_json(installed.string());
        if (!allow_downgrade && local.maj() == resource_version.maj() && local.min() == resource_version.min() && local > resource_version)
            return true;
        return local == resource_version && same_contents(manifest, installed) && same_tree(source, target);
    };
    // A usable cache requires no write access, even to create a lock file.
    try {
        if (!fs::exists(backup) && !fs::exists(staging) && !fs::exists(pending) && current())
            return true;
    } catch (const fs::filesystem_error &) {
        // A concurrent installer may have just moved a file. Recheck under the lock.
    }
    const auto lock_path = system / (vendor + ".lock");
    if (!boost::nowide::ofstream(lock_path.string(), std::ios::app))
        return false;
    boost::interprocess::file_lock file_lock(lock_path.c_str());
    boost::interprocess::scoped_lock<boost::interprocess::file_lock> lock(file_lock);
    ScopeGuard cleanup([&] {
        boost::system::error_code ec;
        fs::remove_all(staging, ec);
        fs::remove(pending, ec);
    });
    auto discard_backup = [&] {
        boost::system::error_code ec;
        fs::remove_all(backup, ec);
        if (ec)
            BOOST_LOG_TRIVIAL(warning) << "Could not remove previous bundled profiles " << backup << ": " << ec.message();
    };
    if (fs::exists(backup) && !fs::exists(target))
        fs::rename(backup, target);
    if (current()) {
        discard_backup();
        return true;
    }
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
    if (fs::is_regular_file(installed) && !boost::nowide::ifstream(installed.string(), std::ios::binary))
        return false; // The old manifest cannot even be read. Leave its tree alone for retry.
    if (fs::exists(backup)) {
        // A previous process stopped between the tree swap and manifest publication.
        fs::remove_all(staging);
        fs::rename(target, staging);
        fs::rename(backup, target);
    }
    const bool publish_manifest = !same_contents(manifest, installed);
    if (publish_manifest) {
        std::string error;
        if (copy_file(manifest.string(), pending.string(), error, false) != CopyFileResult::SUCCESS)
            return false;
        fs::permissions(pending, fs::owner_read | fs::owner_write | fs::group_read | fs::others_read);
    }
    if (!copy_directory_recursively(source, staging, skip_asset) || !valid_tree(staging))
        return false;
    // Keep the old tree until publication succeeds. On an exclusive/read-only handle
    // the manifest is untouched and the old tree can be put straight back.
    if (fs::exists(target))
        fs::rename(target, backup);
    auto restore_tree = [&] {
        if (fs::exists(target))
            fs::rename(target, staging);
        if (fs::exists(backup))
            fs::rename(backup, target);
    };
    bool committed;
    try {
        fs::rename(staging, target);
        committed = !publish_manifest || commit_manifest(pending, installed);
    } catch (...) {
        restore_tree();
        throw;
    }
    if (!committed) {
        restore_tree();
        return false;
    }
    discard_backup();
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
            if (!install_if_needed(resources, system, vendor, !config_updates_enabled))
                throw RuntimeError("Could not install bundled profiles for " + vendor);
        } else if (config_updates_enabled && fs::exists(system / manifest.filename())) {
            fs::remove(system / manifest.filename());
            fs::remove_all(system / vendor);
        }
    }
}
} // namespace Slic3r
