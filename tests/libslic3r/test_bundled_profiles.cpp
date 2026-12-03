#include <catch2/catch_test_macros.hpp>

#include "libslic3r/BundledProfiles.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Utils.hpp"
#include "libslic3r/Thread.hpp"
#include <boost/filesystem.hpp>
#include <boost/nowide/cstdlib.hpp>
#include <boost/nowide/fstream.hpp>
#include <nlohmann/json.hpp>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace Slic3r;
using nlohmann::json;
namespace fs = boost::filesystem;

namespace {
struct UpgradeFixture {
    std::string previous_data = data_dir(), previous_resources = resources_dir();
    explicit UpgradeFixture(bool preserve_evidence = true)
        : evidence(preserve_evidence ? boost::nowide::getenv("SNAPORCA_UPGRADE_EVIDENCE") : nullptr) {}
    const char *evidence;
    fs::path root = evidence ? fs::path(evidence) : fs::temp_directory_path() / fs::unique_path("u1-upgrade-%%%%-%%%%");
    ~UpgradeFixture() {
        set_data_dir(previous_data);
        set_resources_dir(previous_resources);
        if (!evidence) {
            boost::system::error_code ec;
            fs::remove_all(root, ec);
        }
    }
};

json read_json(const fs::path &file)
{
    boost::nowide::ifstream in(file.string());
    return json::parse(in);
}

void write_json(const fs::path &file, const json &value)
{
    boost::nowide::ofstream out(file.string());
    out << value.dump(2);
    REQUIRE(out.good());
}
} // namespace

TEST_CASE("U1 bundled vendor startup installs fresh profiles and upgrades stock and Gate-1 caches", "[BundledProfiles][U1]")
{
    UpgradeFixture fixture;
    REQUIRE_FALSE(fs::exists(fixture.root));
    REQUIRE(fs::create_directories(fixture.root));
    const auto packaged = boost::nowide::getenv("SNAPORCA_UPGRADE_RESOURCES");
    const auto resources = packaged ? fs::path(packaged) : fs::path(TEST_RESOURCES_DIR);
    const auto profiles = resources / "profiles";
    const auto stock = fs::path(TEST_RESOURCES_DIR).parent_path() / "submodules" / "Profiles";
    const auto gate1 = boost::nowide::getenv("SNAPORCA_GATE1_PROFILES");
    set_resources_dir(resources.string());
    const std::string native = "Snapmaker U1 (0.4 nozzle)";
    const std::string external = "Snapmaker U1 ESP32 (0.4 nozzle)";
    const std::string mixed = "0.10 Mixed Layer Outer Nozzle2 Inner Nozzle1 @Snapmaker U1";
    const auto bundled_version = get_version_from_json((profiles / "Snapmaker.json").string());
    REQUIRE(bundled_version > Semver("02.03.09.00"));

    for (std::string scenario : {"fresh", "stock", "gate1"}) {
        CAPTURE(scenario);
        const auto data = fixture.root / scenario;
        const auto system = data / PRESET_SYSTEM_DIR;
        const auto index = system / "Snapmaker.json";
        fs::create_directories(system);
        set_data_dir(data.string());
        if (scenario != "fresh") {
            const auto old = scenario == "gate1" && gate1 ? fs::path(gate1) : stock;
            fs::copy_file(old / "Snapmaker.json", index);
            REQUIRE(copy_directory_recursively(old / "Snapmaker", system / "Snapmaker"));
            const auto base = system / "Snapmaker/machine/fdm_U1.json";
            if (scenario == "gate1" && !gate1) {
                // Minimal reproducer when the complete historical vendor cache is unavailable.
                auto printer = read_json(base);
                printer["supports_esp32_timelapse"] = "1";
                write_json(base, printer);
            }
            REQUIRE(get_version_from_json(index.string()) == Semver("02.03.09.00"));
            REQUIRE(read_json(base).value("supports_esp32_timelapse", "0") == (scenario == "gate1" ? "1" : "0"));
            REQUIRE_FALSE(fs::exists(system / "Snapmaker/machine" / (external + ".json")));
        }
        if (scenario == "fresh") {
            AppConfig first_start;
            REQUIRE_FALSE(first_start.exists());
            REQUIRE(fs::is_empty(system));
            sync_bundled_profiles(profiles, system, first_start, !first_start.get_preset_upgrade_url().empty());
            REQUIRE(get_version_from_json(index.string()) == bundled_version);
        }
        const auto user = data / PRESET_USER_DIR / DEFAULT_USER_FOLDER_NAME / PRESET_PRINTER_NAME;
        fs::create_directories(user);
        const std::string custom = "Custom U1";
        const std::string custom_box = "Custom U1 With Box";
        json child = {{"name",custom},{"version","02.03.09.00"},{"type","machine"},{"from","User"},
                      {"inherits",native},{"printer_notes","Retain custom settings"}};
        write_json(user / (custom + ".json"), child);
        child["name"] = custom_box;
        child["supports_esp32_timelapse"] = "1";
        write_json(user / (custom_box + ".json"), child);
        save_main_thread_id();
        AppConfig saved;
        saved.set("presets", PRESET_PRINTER_NAME, custom);
        saved.set_variant("Snapmaker", "Snapmaker U1", "0.4", true);
        saved.set_variant("BBL", "Bambu Lab A1", "0.4", true);
        saved.save();
        const auto conf = saved.config_path();
        std::string before, after;
        load_string_file(conf, before);
        AppConfig config;
        REQUIRE(config.load().empty());
        REQUIRE(config.get("presets", PRESET_PRINTER_NAME) == custom);
        PresetBundle bundle;
        bundle.setup_directories();
        const bool updates = !config.get_preset_upgrade_url().empty();
        REQUIRE(updates);
        sync_bundled_profiles(profiles, system, config, updates);
        REQUIRE(read_json(index) == read_json(profiles / "Snapmaker.json"));
        REQUIRE(fs::exists(system / "BBL.json"));
        for (const char *rule : {"filament_compatibility.json", "filament_hot_bed_nozzles.json", "filament_allow_list.json"})
            REQUIRE(read_json(system / "Snapmaker/filament" / rule) == read_json(profiles / "Snapmaker/filament" / rule));

        bundle.load_presets(config, ForwardCompatibilitySubstitutionRule::EnableSilentDisableSystem);
        for (const auto &entry : {std::make_pair(native, false), {external, true}, {custom, false}, {custom_box, true}}) {
            const Preset *printer = bundle.printers.find_preset(entry.first);
            REQUIRE(printer != nullptr);
            REQUIRE(printer->config.opt_bool("supports_esp32_timelapse") == entry.second);
        }
        REQUIRE(bundle.printers.find_preset(custom)->config.opt_string("printer_notes") == "Retain custom settings");
        REQUIRE(read_json(user / (custom_box + ".json")) == child);
        load_string_file(conf, after);
        REQUIRE(after == before);
        REQUIRE(bundle.printers.get_selected_preset_name() == custom);
        REQUIRE(bundle.prints.find_preset(mixed) != nullptr);
        REQUIRE(bundle.prints.find_preset(mixed + " ESP32") != nullptr);
        REQUIRE(bundle.prints.find_preset(mixed)->config.opt_serialize("mixed_nozzle_mode") == "mixed_layer");

        const auto stamp = fs::last_write_time(index) - 3600;
        fs::last_write_time(index, stamp);
        sync_bundled_profiles(profiles, system, config, updates);
        REQUIRE(fs::last_write_time(index) == stamp);
        REQUIRE(get_version_from_json(index.string()) == bundled_version);
    }
}

TEST_CASE("A failed bundled vendor upgrade retains the old cache for retry", "[BundledProfiles]")
{
    UpgradeFixture fixture(false);
    const auto resources = fixture.root / "profiles";
    const auto system = fixture.root / "system";
    const auto printer = fs::path("Snapmaker/machine/U1.json");
    fs::create_directories((resources / printer).parent_path());
    fs::create_directories((system / printer).parent_path());
    const auto old = Semver("02.03.09.00");
    write_json(system / "Snapmaker.json", {{"version","02.03.09.00"}});
    write_json(system / printer, {{"name","original"}});
    write_json(resources / "Snapmaker.json", {{"version","02.03.09.01"},
               {"machine_list", {{{"sub_path","machine/U1.json"}}}}, {"machine_model_list",json::array()},
               {"process_list",json::array()}, {"filament_list",json::array()}});
    AppConfig config;
    REQUIRE_THROWS_AS(sync_bundled_profiles(resources, system, config, true), Slic3r::RuntimeError);
    REQUIRE(get_version_from_json((system / "Snapmaker.json").string()) == old);
    REQUIRE(read_json(system / printer).at("name") == "original");
    write_json(resources / printer, {{"name","replacement"}});
    const auto filament = resources / "Snapmaker/filament";
    fs::create_directories(filament);
    for (const char *rule : {"filament_hot_bed_nozzles.json", "filament_compatibility.json", "filament_allow_list.json"})
        write_json(filament / rule, json::object());
    sync_bundled_profiles(resources, system, config, true);
    REQUIRE(read_json(system / printer).at("name") == "replacement");
    REQUIRE(get_version_from_json((system / "Snapmaker.json").string()) == Semver("02.03.09.01"));
    write_json(system / "Snapmaker.json", {{"version","02.03.09.02"}});
    sync_bundled_profiles(resources, system, config, true);
    REQUIRE(get_version_from_json((system / "Snapmaker.json").string()) == Semver("02.03.09.02"));
}

TEST_CASE("Current bundled vendor startup skips disk writes and repairs an incomplete same-version library", "[BundledProfiles]")
{
    UpgradeFixture fixture(false);
    const auto resources = fixture.root / "profiles";
    const auto system = fixture.root / "system";
    const std::string vendor = PresetBundle::ORCA_FILAMENT_LIBRARY;
    const auto leaf = fs::path(vendor) / "filament" / "PLA.json";
    const auto index = system / (vendor + ".json");
    fs::create_directories((resources / leaf).parent_path());
    fs::create_directories(system);
    write_json(resources / index.filename(), {{"version","02.03.01.10"},{"filament_list",json::array()}});
    write_json(resources / leaf, {{"name","PLA"}});
    AppConfig config;
    sync_bundled_profiles(resources, system, config, true);
    const auto stamp = fs::last_write_time(index) - 3600;
    fs::last_write_time(index, stamp);
    fs::last_write_time(system / leaf, stamp);
    fs::remove(system / (vendor + ".lock"));
#ifdef _WIN32
    HANDLE reader = CreateFileW(index.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(reader != INVALID_HANDLE_VALUE);
    ScopeGuard close([&] { CloseHandle(reader); });
#endif
    sync_bundled_profiles(resources, system, config, false);
    REQUIRE(fs::last_write_time(index) == stamp);
    REQUIRE(fs::last_write_time(system / leaf) == stamp);
    REQUIRE_FALSE(fs::exists(system / (vendor + ".lock")));
    REQUIRE_FALSE(fs::exists(system / (vendor + ".json.new")));
    write_json(system / leaf, {{"name","BAD"}});
    sync_bundled_profiles(resources, system, config, true);
    REQUIRE(read_json(system / leaf) == read_json(resources / leaf));
    fs::remove(system / leaf);
    sync_bundled_profiles(resources, system, config, true);
    REQUIRE(fs::is_regular_file(system / leaf));
    REQUIRE(fs::last_write_time(index) == stamp);
}

#ifdef _WIN32
TEST_CASE("Windows bundled vendor upgrade respects manifest sharing and rolls back on denial", "[BundledProfiles]")
{
    UpgradeFixture fixture(false);
    const auto resources = fixture.root / "profiles";
    const auto system = fixture.root / "system";
    const std::string vendor = PresetBundle::ORCA_FILAMENT_LIBRARY;
    const auto leaf = fs::path(vendor) / "filament" / "PLA.json";
    const auto index = system / (vendor + ".json");
    fs::create_directories((resources / leaf).parent_path());
    fs::create_directories((system / leaf).parent_path());
    write_json(resources / index.filename(), {{"version","02.03.01.10"}});
    write_json(resources / leaf, {{"name","new"}});
    const json old_manifest = {{"version","02.03.01.09"},{"description","Old longer manifest"}};
    for (DWORD share : {DWORD(FILE_SHARE_READ | FILE_SHARE_WRITE), DWORD(FILE_SHARE_READ), DWORD(0)}) {
        CAPTURE(share);
        write_json(index, old_manifest);
        write_json(system / leaf, {{"name","old"}});
        {
            HANDLE reader = CreateFileW(index.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr);
            REQUIRE(reader != INVALID_HANDLE_VALUE);
            ScopeGuard close([&] { CloseHandle(reader); });
            REQUIRE(install_bundled_profile(resources, system, vendor) == bool(share & FILE_SHARE_WRITE));
            REQUIRE(read_json(system / leaf).at("name") == ((share & FILE_SHARE_WRITE) ? "new" : "old"));
            for (auto suffix : {".new", ".old", ".json.new"})
                REQUIRE_FALSE(fs::exists(system / (vendor + suffix)));
        }
        REQUIRE(read_json(index) == ((share & FILE_SHARE_WRITE) ? read_json(resources / index.filename()) : old_manifest));
        REQUIRE(install_bundled_profile(resources, system, vendor));
        REQUIRE(read_json(index) == read_json(resources / index.filename()));
        REQUIRE(read_json(system / leaf) == read_json(resources / leaf));
    }
}
#endif
