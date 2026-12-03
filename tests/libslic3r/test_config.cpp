#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/ProjectSchemaVersion.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/GCode.hpp"
#include "libslic3r/LocalesUtils.hpp"
#include "libslic3r/Preset.hpp"

#include <boost/filesystem.hpp>
#include <nlohmann/json.hpp>

#include <fstream>
#include <cmath>
#include <vector>

#include <algorithm>

#include <cereal/types/polymorphic.hpp>
#include <cereal/types/string.hpp> 
#include <cereal/types/vector.hpp> 
#include <cereal/archives/binary.hpp>

using namespace Slic3r;

TEST_CASE("Project schema registry handles versions", "[Config][FlowVariant]")
{
    const auto& schema = ProjectSchemaRegistry::definition();
    REQUIRE(schema.config_key == std::string("project_schema_version"));
    REQUIRE(schema.current_version == 1);

    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.erase(schema.config_key);
    REQUIRE(ProjectSchemaRegistry::version_from(config) == schema.legacy_version);
    REQUIRE_FALSE(ProjectSchemaRegistry::is_newer(config));

    config.set_key_value(schema.config_key, new ConfigOptionInt(schema.current_version));
    REQUIRE_FALSE(ProjectSchemaRegistry::is_newer(config));

    config.set_key_value(schema.config_key, new ConfigOptionInt(schema.current_version + 1));
    REQUIRE(ProjectSchemaRegistry::is_newer(config));
}

SCENARIO("Generic config validation performs as expected.", "[Config]") {
    GIVEN("A config generated from default options") {
        Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
        WHEN( "line_width is set to 250%, a valid value") {
            config.set_deserialize_strict("line_width", "250%");
            THEN( "The config is read as valid.") {
                REQUIRE(config.validate().empty());
            }
        }
        WHEN( "line_width is set to -10, an invalid value") {
            config.set("line_width", -10);
            THEN( "Validate returns error") {
                REQUIRE(! config.validate().empty());
            }
        }

        WHEN( "wall_loops is set to -10, an invalid value") {
            config.set("wall_loops", -10);
            THEN( "Validate returns error") {
                REQUIRE(! config.validate().empty());
            }
        }
    }
}

SCENARIO("Config accessor functions perform as expected.", "[Config]") {
    GIVEN("A config generated from default options") {
        Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
        WHEN("A boolean option is set to a boolean value") {
            REQUIRE_NOTHROW(config.set("gcode_comments", true));
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionBool>("gcode_comments")->getBool() == true);
            }
        }
        WHEN("A boolean option is set to a string value representing a 0 or 1") {
            CHECK_NOTHROW(config.set_deserialize_strict("gcode_comments", "1"));
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionBool>("gcode_comments")->getBool() == true);
            }
        }
        WHEN("A boolean option is set to a string value representing something other than 0 or 1") {
            THEN("A BadOptionTypeException exception is thrown.") {
                REQUIRE_THROWS_AS(config.set("gcode_comments", "Z"), BadOptionTypeException);
            }
            AND_THEN("Value is unchanged.") {
                REQUIRE(config.opt<ConfigOptionBool>("gcode_comments")->getBool() == false);
            }
        }
        WHEN("A boolean option is set to an int value") {
            THEN("A BadOptionTypeException exception is thrown.") {
                REQUIRE_THROWS_AS(config.set("gcode_comments", 1), BadOptionTypeException);
            }
        }
        WHEN("A numeric option is set from serialized string") {
            config.set_deserialize_strict("nozzle_diameter", "0.6");
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionFloats>("nozzle_diameter")->get_at(0) == 0.6);
            }
        }
#if 0
		//FIXME better design accessors for vector elements.
		WHEN("An integer-based option is set through the integer interface") {
            config.set("bed_temperature", 100);
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionInts>("bed_temperature")->get_at(0) == 100);
            }
        }
#endif
        WHEN("An floating-point option is set through the integer interface") {
            config.set("bridge_flow", 10);
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionFloat>("bridge_flow")->getFloat() == 10.0);
            }
        }
        WHEN("A floating-point option is set through the double interface") {
            config.set("bridge_flow", 5.5);
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionFloat>("bridge_flow")->getFloat() == 5.5);
            }
        }
        WHEN("An integer-based option is set through the double interface") {
            THEN("A BadOptionTypeException exception is thrown.") {
                REQUIRE_THROWS_AS(config.set("wall_loops", 5.5), BadOptionTypeException);
            }
        }
        WHEN("A numeric option is set to a non-numeric value.") {
            THEN("A BadOptionTypeException exception is thown.") {
                REQUIRE_THROWS_AS(config.set_deserialize_strict("bridge_flow", "zzzz"), BadOptionValueException);
            }
            THEN("The value does not change.") {
                REQUIRE(config.opt<ConfigOptionFloat>("bridge_flow")->getFloat() == 1.0);
            }
        }
        WHEN("A string option is set through the string interface") {
            config.set("machine_end_gcode", "100");
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionString>("machine_end_gcode")->value == "100");
            }
        }
        WHEN("A string option is set through the integer interface") {
            config.set("machine_end_gcode", 100);
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionString>("machine_end_gcode")->value == "100");
            }
        }
        WHEN("A string option is set through the double interface") {
            config.set("machine_end_gcode", 100.5);
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionString>("machine_end_gcode")->value == float_to_string_decimal_point(100.5));
            }
        }
        WHEN("A float or percent is set as a percent through the string interface.") {
            config.set_deserialize_strict("initial_layer_line_width", "100%");
            THEN("Value and percent flag are 100/true") {
                auto tmp = config.opt<ConfigOptionFloatOrPercent>("initial_layer_line_width");
                REQUIRE(tmp->percent == true);
                REQUIRE(tmp->value == 100);
            }
        }
        WHEN("A float or percent is set as a float through the string interface.") {
            config.set_deserialize_strict("initial_layer_line_width", "100");
            THEN("Value and percent flag are 100/false") {
                auto tmp = config.opt<ConfigOptionFloatOrPercent>("initial_layer_line_width");
                REQUIRE(tmp->percent == false);
                REQUIRE(tmp->value == 100);
            }
        }
        WHEN("A float or percent is set as a float through the int interface.") {
            config.set("initial_layer_line_width", 100);
            THEN("Value and percent flag are 100/false") {
                auto tmp = config.opt<ConfigOptionFloatOrPercent>("initial_layer_line_width");
                REQUIRE(tmp->percent == false);
                REQUIRE(tmp->value == 100);
            }
        }
        WHEN("A float or percent is set as a float through the double interface.") {
            config.set("initial_layer_line_width", 100.5);
            THEN("Value and percent flag are 100.5/false") {
                auto tmp = config.opt<ConfigOptionFloatOrPercent>("initial_layer_line_width");
                REQUIRE(tmp->percent == false);
                REQUIRE(tmp->value == 100.5);
            }
        }
        WHEN("An invalid option is requested during set.") {
            THEN("A BadOptionTypeException exception is thrown.") {
                REQUIRE_THROWS_AS(config.set("deadbeef_invalid_option", 1), UnknownOptionException);
                REQUIRE_THROWS_AS(config.set("deadbeef_invalid_option", 1.0), UnknownOptionException);
                REQUIRE_THROWS_AS(config.set("deadbeef_invalid_option", "1"), UnknownOptionException);
                REQUIRE_THROWS_AS(config.set("deadbeef_invalid_option", true), UnknownOptionException);
            }
        }

        WHEN("An invalid option is requested during get.") {
            THEN("A UnknownOptionException exception is thrown.") {
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionString>("deadbeef_invalid_option", false), UnknownOptionException);
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionFloat>("deadbeef_invalid_option", false), UnknownOptionException);
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionInt>("deadbeef_invalid_option", false), UnknownOptionException);
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionBool>("deadbeef_invalid_option", false), UnknownOptionException);
            }
        }
        WHEN("An invalid option is requested during opt.") {
            THEN("A UnknownOptionException exception is thrown.") {
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionString>("deadbeef_invalid_option", false), UnknownOptionException);
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionFloat>("deadbeef_invalid_option", false), UnknownOptionException);
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionInt>("deadbeef_invalid_option", false), UnknownOptionException);
                REQUIRE_THROWS_AS(config.option_throw<ConfigOptionBool>("deadbeef_invalid_option", false), UnknownOptionException);
            }
        }

        WHEN("getX called on an unset option.") {
            THEN("The default is returned.") {
                REQUIRE(config.opt_float("layer_height") == 0.2);
                REQUIRE(config.opt_int("raft_layers") == 0);
                REQUIRE(config.opt_bool("enable_support") == false);
            }
        }

        WHEN("getFloat called on an option that has been set.") {
            config.set("layer_height", 0.5);
            THEN("The set value is returned.") {
                REQUIRE(config.opt_float("layer_height") == 0.5);
            }
        }
    }
}

SCENARIO("Config ini load/save interface", "[Config]") {
    WHEN("new_from_ini is called") {
		Slic3r::DynamicPrintConfig config;
		std::string path = std::string(TEST_DATA_DIR) + "/test_config/new_from_ini.ini";
		config.load_from_ini(path, ForwardCompatibilitySubstitutionRule::Disable);
        THEN("Config object contains ini file options.") {
			REQUIRE(config.option_throw<ConfigOptionStrings>("filament_colour", false)->values.size() == 1);
			REQUIRE(config.option_throw<ConfigOptionStrings>("filament_colour", false)->values.front() == "#ABCD");
        }
    }
}

SCENARIO("DynamicPrintConfig serialization", "[Config]") {
    WHEN("DynamicPrintConfig is serialized and deserialized") {
        FullPrintConfig full_print_config;
        DynamicPrintConfig cfg;
        cfg.apply(full_print_config, false);

        std::string serialized;
        try {
            std::ostringstream ss;
            cereal::BinaryOutputArchive oarchive(ss);
            oarchive(cfg);
            serialized = ss.str();
        } catch (const std::runtime_error & /* e */) {
            // e.what();
        }

        THEN("Config object contains ini file options.") {
            DynamicPrintConfig cfg2;
            try {
                std::stringstream ss(serialized);
                cereal::BinaryInputArchive iarchive(ss);
                iarchive(cfg2);
            } catch (const std::runtime_error & /* e */) {
                // e.what();
            }
            REQUIRE(cfg == cfg2);
        }
    }
}

TEST_CASE("DynamicPrintConfig normalizes support filament types from filament_ids", "[Config]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.option<ConfigOptionStrings>("filament_type", true)->values      = { "PLA", "PA" };
    config.option<ConfigOptionStrings>("filament_ids", true)->values       = { "GFS00", "GFS01" };
    config.option<ConfigOptionBools>("filament_is_support", true)->values  = { true, true };

    std::string display_type;
    CHECK(config.get_filament_type(display_type, 0) == "PLA-S");
    CHECK(display_type == "Sup.PLA");

    CHECK(config.get_filament_type(display_type, 1) == "PA-S");
    CHECK(display_type == "Sup.PA");
}

TEST_CASE("DynamicPrintConfig keeps ordinary filament types unchanged", "[Config]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.option<ConfigOptionStrings>("filament_type", true)->values      = { "PLA" };
    config.option<ConfigOptionStrings>("filament_ids", true)->values       = { "GFSL99" };
    config.option<ConfigOptionBools>("filament_is_support", true)->values  = { false };

    std::string display_type;
    CHECK(config.get_filament_type(display_type, 0) == "PLA");
    CHECK(display_type == "PLA");
}

TEST_CASE("Timelapse enum values map to the reordered GUI choices", "[Config][Timelapse][ESP32]")
{
    const ConfigOptionDef* timelapse = print_config_def.get("timelapse_type");
    REQUIRE(timelapse != nullptr);

    SECTION("stored enum values select Off, Traditional, and Smooth in display order") {
        CHECK(timelapse->enum_value_to_gui_index(TimelapseType::tlOff) == 0);
        CHECK(timelapse->enum_value_to_gui_index(TimelapseType::tlTraditional) == 1);
        CHECK(timelapse->enum_value_to_gui_index(TimelapseType::tlSmooth) == 2);
        CHECK(timelapse->enum_value_to_gui_index(TimelapseType::tlProgressive) == 3);
    }

    SECTION("display choices write the historical enum values") {
        CHECK(timelapse->gui_index_to_enum_value(0) == TimelapseType::tlOff);
        CHECK(timelapse->gui_index_to_enum_value(1) == TimelapseType::tlTraditional);
        CHECK(timelapse->gui_index_to_enum_value(2) == TimelapseType::tlSmooth);
        CHECK(timelapse->gui_index_to_enum_value(3) == TimelapseType::tlProgressive);
    }

    SECTION("Bambu legacy values retain their serialized keys") {
        ConfigOptionEnum<TimelapseType> traditional(TimelapseType::tlTraditional);
        ConfigOptionEnum<TimelapseType> smooth(TimelapseType::tlSmooth);
        ConfigOptionEnum<TimelapseType> off(TimelapseType::tlOff);
        ConfigOptionEnum<TimelapseType> progressive(TimelapseType::tlProgressive);

        CHECK(traditional.serialize() == "0");
        CHECK(smooth.serialize() == "1");
        CHECK(off.serialize() == "2");
        CHECK(progressive.serialize() == "3");

        DynamicPrintConfig numeric_off = DynamicPrintConfig::full_print_config();
        numeric_off.set_deserialize_strict("timelapse_type", "2");
        CHECK(numeric_off.opt_enum<TimelapseType>("timelapse_type") == TimelapseType::tlOff);

        DynamicPrintConfig numeric_progressive = DynamicPrintConfig::full_print_config();
        numeric_progressive.set_deserialize_strict("timelapse_type", "3");
        CHECK(numeric_progressive.opt_enum<TimelapseType>("timelapse_type") == TimelapseType::tlProgressive);

        DynamicPrintConfig named_off = DynamicPrintConfig::full_print_config();
        named_off.set_deserialize_strict("timelapse_type", "off");
        CHECK(named_off.opt_enum<TimelapseType>("timelapse_type") == TimelapseType::tlOff);
    }

    SECTION("ESP32 Timelapse Box dwell exposes the receiver-safe minimum") {
        const ConfigOptionDef* dwell = print_config_def.get("esp32_timelapse_dwell_ms");
        REQUIRE(dwell != nullptr);
        CHECK(dwell->min == ESP32_TIMELAPSE_MIN_DWELL_MS);
    }

    SECTION("Progressive target frames have bounded serialization") {
        const ConfigOptionDef* target = print_config_def.get("progressive_timelapse_target_frames");
        REQUIRE(target != nullptr);
        CHECK(target->min == 2);
        CHECK(target->max == 1000);
        CHECK(target->default_value->getInt() == 300);

        DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
        config.set_deserialize_strict("progressive_timelapse_target_frames", "345");
        CHECK(config.opt_int("progressive_timelapse_target_frames") == 345);
    }

    SECTION("ESP32 frame commands require executable G-code") {
        CHECK_FALSE(gcode_has_executable_lines(""));
        CHECK_FALSE(gcode_has_executable_lines(" \t\r\n"));
        CHECK_FALSE(gcode_has_executable_lines("; disabled\r\n ; ESP_TIMELAPSE_SHOT"));
        CHECK(gcode_has_executable_lines("; camera trigger follows\n  esp_timelapse_shot  "));
    }

    SECTION("the development command name migrates to the U1-compatible macro") {
        DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
        config.set_deserialize_strict("supports_cyberbrick_timelapse", "1");
        config.set_deserialize_strict("cyberbrick_timelapse_gcode", "CYBERBRICK_SHOT");
        config.set_deserialize_strict("cyberbrick_timelapse_dwell_ms", "1000");
        config.set_deserialize_strict("cyberbrick_timelapse_park_x", "125");
        CHECK(config.opt_bool("supports_esp32_timelapse"));
        CHECK(config.opt_string("esp32_timelapse_gcode") == "ESP_TIMELAPSE_SHOT");
        CHECK(config.opt_int("esp32_timelapse_dwell_ms") == 2000);
        CHECK(config.opt_float("esp32_timelapse_park_x") == Catch::Approx(125));
        config.set_deserialize_strict("esp32_timelapse_gcode", "ESP32_TIMELAPSE_SHOT");
        CHECK(config.opt_string("esp32_timelapse_gcode") == "ESP_TIMELAPSE_SHOT");
    }

    SECTION("plate metadata and spiral vase compatibility preserve the Off state") {
        CHECK(timelapse_type_to_plate_metadata(TimelapseType::tlTraditional) == 0);
        CHECK(timelapse_type_to_plate_metadata(TimelapseType::tlSmooth) == 1);
        CHECK(timelapse_type_to_plate_metadata(TimelapseType::tlOff) == -1);
        CHECK(timelapse_type_to_plate_metadata(TimelapseType::tlProgressive) == -1);
        CHECK(timelapse_type_compatible_with_spiral_vase(TimelapseType::tlTraditional));
        CHECK_FALSE(timelapse_type_compatible_with_spiral_vase(TimelapseType::tlSmooth));
        CHECK(timelapse_type_compatible_with_spiral_vase(TimelapseType::tlOff));
        CHECK_FALSE(timelapse_type_compatible_with_spiral_vase(TimelapseType::tlProgressive));

        DynamicPrintConfig bambu_config = DynamicPrintConfig::full_print_config();
        bambu_config.set_deserialize_strict("timelapse_type", "3");
        CHECK(normalize_timelapse_for_bambu_ui(bambu_config));
        CHECK(bambu_config.opt_enum<TimelapseType>("timelapse_type") == TimelapseType::tlOff);
        CHECK(timelapse_type_to_plate_metadata(bambu_config.opt_enum<TimelapseType>("timelapse_type")) == -1);

        DynamicPrintConfig bambu_smooth_config = DynamicPrintConfig::full_print_config();
        bambu_smooth_config.set_deserialize_strict("timelapse_type", "1");
        CHECK_FALSE(normalize_timelapse_for_bambu_ui(bambu_smooth_config));
        CHECK(bambu_smooth_config.opt_enum<TimelapseType>("timelapse_type") == TimelapseType::tlSmooth);

        DynamicPrintConfig off_config = DynamicPrintConfig::full_print_config();
        off_config.set_deserialize_strict("timelapse_type", "2");
        normalize_timelapse_for_spiral_vase(off_config);
        CHECK(off_config.opt_enum<TimelapseType>("timelapse_type") == TimelapseType::tlOff);

        DynamicPrintConfig smooth_config = DynamicPrintConfig::full_print_config();
        smooth_config.set_deserialize_strict("timelapse_type", "1");
        normalize_timelapse_for_spiral_vase(smooth_config);
        CHECK(smooth_config.opt_enum<TimelapseType>("timelapse_type") == TimelapseType::tlTraditional);
    }
}

TEST_CASE("Progressive timelapse candidate helpers are deterministic", "[Config][Timelapse][ESP32][ProgressiveTimelapse]")
{
    auto point = [](double x, double y) {
        return Point(scale_(x), scale_(y));
    };
    auto scan_summary = [](size_t foundation_count, size_t artwork_count) {
        ProgressiveTimelapseScanSummary summary;
        for (size_t i = 0; i < foundation_count; ++i)
            summary.record_candidate(i, 0);
        for (size_t i = 0; i < artwork_count; ++i)
            summary.record_candidate(foundation_count + i, 1);
        return summary;
    };
    auto count_before = [](const std::vector<size_t>& indices, size_t boundary) {
        return size_t(std::count_if(indices.begin(), indices.end(), [boundary](size_t index) {
            return index < boundary;
        }));
    };
    auto turn_point = [&](double degrees) {
        constexpr double pi = 3.14159265358979323846;
        const double radians = degrees * pi / 180.0;
        return point(1000.0 + 1000.0 * std::cos(radians),
                     1000.0 * std::sin(radians));
    };

    SECTION("turn detection uses the frozen 75 degree boundary") {
        CHECK_FALSE(progressive_timelapse_turn_at_least_75_degrees(
            point(0.0, 0.0), point(1000.0, 0.0), turn_point(74.9)));
        CHECK(progressive_timelapse_turn_at_least_75_degrees(
            point(0.0, 0.0), point(1000.0, 0.0), turn_point(75.0)));
    }

    SECTION("only safe flat-art deposition roles are candidates") {
        const std::vector<ExtrusionRole> allowed {
            erBottomSurface, erTopSolidInfill, erInternalInfill, erSolidInfill, erGapFill
        };
        for (ExtrusionRole role : allowed)
            CHECK(progressive_timelapse_role_allowed(role));

        const std::vector<ExtrusionRole> excluded {
            erNone, erPerimeter, erExternalPerimeter, erOverhangPerimeter, erIroning,
            erBridgeInfill, erInternalBridgeInfill, erSkirt, erBrim,
            erSupportMaterial, erSupportMaterialInterface, erSupportTransition,
            erWipeTower, erCustom, erMixed
        };
        for (ExtrusionRole role : excluded)
            CHECK_FALSE(progressive_timelapse_role_allowed(role));
    }

    SECTION("midpoint quantile selection matches the frozen formula") {
        CHECK(progressive_timelapse_selected_candidate_indices(0, 300).empty());
        CHECK(progressive_timelapse_selected_candidate_indices(10, 1).empty());
        CHECK(progressive_timelapse_selected_candidate_indices(10, 5) == std::vector<size_t>{1, 3, 6, 8});
        CHECK(progressive_timelapse_selected_candidate_indices(5, 10) == std::vector<size_t>{0, 1, 2, 3, 4});

        const std::vector<size_t> default_target = progressive_timelapse_selected_candidate_indices(1000, 300);
        REQUIRE(default_target.size() == 299);
        CHECK(std::is_sorted(default_target.begin(), default_target.end()));
        CHECK(std::adjacent_find(default_target.begin(), default_target.end()) == default_target.end());
        for (size_t j = 0; j < default_target.size(); ++j)
            CHECK(default_target[j] == ((2 * j + 1) * size_t(1000)) / (2 * default_target.size()));

        const std::vector<size_t> exactly_enough = progressive_timelapse_selected_candidate_indices(299, 300);
        REQUIRE(exactly_enough.size() == 299);
        for (size_t i = 0; i < exactly_enough.size(); ++i)
            CHECK(exactly_enough[i] == i);
    }

    SECTION("smart foundation allocation preserves single-tool midpoint behavior") {
        ProgressiveTimelapseScanSummary single_tool;
        for (size_t i = 0; i < 1000; ++i)
            single_tool.record_candidate(i, 0);

        CHECK_FALSE(single_tool.has_artwork_phase);
        CHECK(single_tool.foundation_candidate_count == 1000);
        CHECK(progressive_timelapse_selected_candidate_indices(single_tool, 300) ==
              progressive_timelapse_selected_candidate_indices(size_t(1000), size_t(300)));
    }

    SECTION("smart foundation allocation caps the initial plain base phase") {
        const ProgressiveTimelapseScanSummary target_300 = scan_summary(500, 700);
        const std::vector<size_t> selected_300 = progressive_timelapse_selected_candidate_indices(target_300, 300);
        REQUIRE(selected_300.size() == 299);
        CHECK(count_before(selected_300, 500) == 30);
        CHECK(selected_300.size() - count_before(selected_300, 500) == 269);
        CHECK(std::is_sorted(selected_300.begin(), selected_300.end()));
        CHECK(std::adjacent_find(selected_300.begin(), selected_300.end()) == selected_300.end());

        const ProgressiveTimelapseScanSummary target_450 = scan_summary(500, 700);
        const std::vector<size_t> selected_450 = progressive_timelapse_selected_candidate_indices(target_450, 450);
        REQUIRE(selected_450.size() == 449);
        CHECK(count_before(selected_450, 500) == 30);
        CHECK(selected_450.size() - count_before(selected_450, 500) == 419);
    }

    SECTION("smart foundation allocation backfills unused phase budget") {
        const ProgressiveTimelapseScanSummary tiny_artwork = scan_summary(500, 10);
        const std::vector<size_t> selected_tiny_artwork = progressive_timelapse_selected_candidate_indices(tiny_artwork, 100);
        REQUIRE(selected_tiny_artwork.size() == 99);
        CHECK(count_before(selected_tiny_artwork, 500) == 89);
        CHECK(selected_tiny_artwork.size() - count_before(selected_tiny_artwork, 500) == 10);

        const ProgressiveTimelapseScanSummary tiny_foundation = scan_summary(5, 500);
        const std::vector<size_t> selected_tiny_foundation = progressive_timelapse_selected_candidate_indices(tiny_foundation, 100);
        REQUIRE(selected_tiny_foundation.size() == 99);
        CHECK(count_before(selected_tiny_foundation, 5) == 5);
        CHECK(selected_tiny_foundation.size() - count_before(selected_tiny_foundation, 5) == 94);

        const ProgressiveTimelapseScanSummary insufficient_total = scan_summary(3, 2);
        const std::vector<size_t> selected_all = progressive_timelapse_selected_candidate_indices(insufficient_total, 100);
        REQUIRE(selected_all.size() == 5);
        for (size_t i = 0; i < selected_all.size(); ++i)
            CHECK(selected_all[i] == i);
    }

    SECTION("the first non-foundation tool defines the artwork phase boundary") {
        ProgressiveTimelapseScanSummary summary;
        summary.record_candidate(0, 2);
        summary.record_candidate(1, 2);
        summary.record_candidate(2, 5);
        summary.record_candidate(3, 2);

        CHECK(summary.has_foundation_tool);
        CHECK(summary.foundation_tool == 2);
        CHECK(summary.has_artwork_phase);
        CHECK(summary.first_artwork_candidate_index == 2);
        CHECK(summary.foundation_candidate_count == 2);
        CHECK(summary.artwork_candidate_count() == 2);
    }

    SECTION("pending stroke ends become turns at continuous path boundaries") {
        ProgressiveTimelapseCandidateTracker tracker;
        ProgressiveTimelapseCandidateContext ctx { 7, 2, erInternalInfill };
        CHECK(tracker.finish_extrusion_segment(ctx, point(0.0, 0.0), point(10.0, 0.0), nullptr).empty());

        const std::vector<ProgressiveTimelapseCandidate> candidates =
            tracker.begin_extrusion_segment(ctx, point(10.0, 0.0), point(10.0, 10.0));
        REQUIRE(candidates.size() == 1);
        CHECK(candidates.front().kind == ProgressiveTimelapseCandidateKind::Turn);
        CHECK(candidates.front().context.layer_index == 7);
        CHECK(candidates.front().context.tool == 2);
        CHECK(candidates.front().context.role == erInternalInfill);
        CHECK(candidates.front().point == point(10.0, 0.0));
        CHECK(tracker.flush_pending_stroke_end().empty());
    }

    SECTION("continuous low-angle path boundaries do not create stroke-end frames") {
        ProgressiveTimelapseCandidateTracker tracker;
        ProgressiveTimelapseCandidateContext ctx { 1, 0, erTopSolidInfill };
        CHECK(tracker.finish_extrusion_segment(ctx, point(0.0, 0.0), point(10.0, 0.0), nullptr).empty());
        CHECK(tracker.begin_extrusion_segment(ctx, point(10.0, 0.0), point(20.0, 1.0)).empty());
        CHECK(tracker.flush_pending_stroke_end().empty());
    }

    SECTION("layer tool or role changes flush pending stroke ends with original metadata") {
        ProgressiveTimelapseCandidateTracker layer_tracker;
        ProgressiveTimelapseCandidateContext old_ctx { 3, 1, erGapFill };
        ProgressiveTimelapseCandidateContext new_layer { 4, 1, erGapFill };
        CHECK(layer_tracker.finish_extrusion_segment(old_ctx, point(0.0, 0.0), point(10.0, 0.0), nullptr).empty());
        std::vector<ProgressiveTimelapseCandidate> layer_candidates =
            layer_tracker.begin_extrusion_segment(new_layer, point(10.0, 0.0), point(10.0, 10.0));
        REQUIRE(layer_candidates.size() == 1);
        CHECK(layer_candidates.front().kind == ProgressiveTimelapseCandidateKind::StrokeEnd);
        CHECK(layer_candidates.front().context.layer_index == 3);
        CHECK(layer_candidates.front().context.tool == 1);
        CHECK(layer_candidates.front().context.role == erGapFill);

        ProgressiveTimelapseCandidateTracker tool_tracker;
        ProgressiveTimelapseCandidateContext new_tool { 3, 2, erGapFill };
        CHECK(tool_tracker.finish_extrusion_segment(old_ctx, point(0.0, 0.0), point(10.0, 0.0), nullptr).empty());
        std::vector<ProgressiveTimelapseCandidate> tool_candidates =
            tool_tracker.begin_extrusion_segment(new_tool, point(10.0, 0.0), point(10.0, 10.0));
        REQUIRE(tool_candidates.size() == 1);
        CHECK(tool_candidates.front().kind == ProgressiveTimelapseCandidateKind::StrokeEnd);
        CHECK(tool_candidates.front().context.tool == 1);

        ProgressiveTimelapseCandidateTracker role_tracker;
        ProgressiveTimelapseCandidateContext new_role { 3, 1, erSolidInfill };
        CHECK(role_tracker.finish_extrusion_segment(old_ctx, point(0.0, 0.0), point(10.0, 0.0), nullptr).empty());
        std::vector<ProgressiveTimelapseCandidate> role_candidates =
            role_tracker.begin_extrusion_segment(new_role, point(10.0, 0.0), point(10.0, 10.0));
        REQUIRE(role_candidates.size() == 1);
        CHECK(role_candidates.front().kind == ProgressiveTimelapseCandidateKind::StrokeEnd);
        CHECK(role_candidates.front().context.role == erGapFill);
    }
}

TEST_CASE("Legacy ESP32 timelapse dwell values migrate before range validation", "[Config][Preset][3MF][Timelapse][ESP32]")
{
    const std::array<std::pair<int, int>, 5> cases = {{
        { 1000, 2000 }, { 1200, 2000 }, { 1999, 2000 }, { 2000, 2000 }, { 2345, 2345 }
    }};

    SECTION("direct configuration loading migrates only historical low values") {
        for (const auto& [stored, expected] : cases) {
            INFO("stored dwell " << stored);
            DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
            REQUIRE_NOTHROW(config.set_deserialize_strict("esp32_timelapse_dwell_ms", std::to_string(stored)));
            CHECK(config.opt_int("esp32_timelapse_dwell_ms") == expected);
        }
    }

    SECTION("printer preset reload applies the same migration") {
        DynamicPrintConfig full = DynamicPrintConfig::full_print_config();
        DynamicPrintConfig printer_defaults;
        printer_defaults.apply_only(full, Preset::printer_options(), true);
        Preset parent(Preset::TYPE_PRINTER, "Legacy ESP32 Parent", true);
        parent.config = printer_defaults;

        for (const auto& [stored, expected] : cases) {
            INFO("stored dwell " << stored);
            Preset legacy(Preset::TYPE_PRINTER, "Legacy ESP32 Dwell");
            legacy.config = parent.config;
            legacy.config.set_key_value("esp32_timelapse_dwell_ms", new ConfigOptionInt(stored));
            const boost::filesystem::path path = boost::filesystem::temp_directory_path() /
                boost::filesystem::unique_path("legacy-esp32-dwell-%%%%-%%%%.json");
            legacy.file = path.string();
            legacy.save(&parent.config);

            Preset loaded(Preset::TYPE_PRINTER, "Legacy ESP32 Dwell");
            loaded.file = path.string();
            REQUIRE_NOTHROW(loaded.reload(parent));
            CHECK(loaded.config.opt_int("esp32_timelapse_dwell_ms") == expected);

            boost::filesystem::remove(path);
            boost::filesystem::path info_path(path);
            info_path.replace_extension(".info");
            boost::filesystem::remove(info_path);
        }
    }
}

TEST_CASE("Primary nozzle variant follows logical T0", "[Config][Preset][Nozzle]")
{
    CHECK(primary_nozzle_variant({0.4, 0.2, 0.6, 0.8}) == "0.4");
    CHECK(primary_nozzle_variant({0.2, 0.4, 0.4, 0.4}) == "0.2");
    CHECK(primary_nozzle_variant({0.8}) == "0.8");
    CHECK(primary_nozzle_variant({}).empty());
}

TEST_CASE("Configured ESP32 Timelapse Box is an additive capability", "[Config][Timelapse][ESP32][GUI]")
{
    DynamicPrintConfig printer = DynamicPrintConfig::full_print_config();
    printer.set_deserialize_strict({
        { "gcode_flavor", "klipper" },
        { "supports_esp32_timelapse", true },
        { "esp32_timelapse_gcode", "ESP_TIMELAPSE_SHOT" },
        { "esp32_timelapse_park_x", 250.0 },
        { "esp32_timelapse_park_y", 240.0 },
        { "esp32_timelapse_dwell_ms", 2000 }
    });

    CHECK(dynamic_print_config_supports_esp32_timelapse(printer));

    DynamicPrintConfig process = DynamicPrintConfig::full_print_config();
    process.set_deserialize_strict("timelapse_type", "1");
    CHECK(dynamic_print_config_uses_legacy_smooth_timelapse(process, printer));
    CHECK(dynamic_print_config_uses_smooth_timelapse_tower(process, printer));

    printer.set("supports_esp32_timelapse", false);
    CHECK_FALSE(dynamic_print_config_supports_esp32_timelapse(printer));
    CHECK(dynamic_print_config_uses_legacy_smooth_timelapse(process, printer));

    printer.set_deserialize_strict("gcode_flavor", "marlin");
    CHECK_FALSE(dynamic_print_config_supports_esp32_timelapse(printer));
}

TEST_CASE("Snapmaker U1 ships native and opt-in ESP32 machines for every nozzle", "[Config][Profile][Timelapse][ESP32]")
{
    const auto profiles = boost::filesystem::path(TEST_DATA_DIR).parent_path().parent_path() / "resources" / "profiles" / "Snapmaker";
    auto read = [](const boost::filesystem::path &path) {
        INFO(path.string());
        std::ifstream stream(path.string());
        REQUIRE(stream.good());
        return nlohmann::json::parse(stream);
    };
    CHECK(read(profiles / "machine/fdm_U1.json").value("supports_esp32_timelapse", std::string("0")) == "0");
    CHECK(read(profiles / "process/fdm_process_U1.json").at("timelapse_type") == "0");
    CHECK(read(profiles / "process/fdm_process_U1_esp32.json").at("timelapse_type") == "2");
    for (const char *diameter : {"0.2", "0.4", "0.6", "0.8"}) {
        const std::string variant = std::string(" (") + diameter + " nozzle)";
        const auto native = read(profiles / "machine" / ("Snapmaker U1" + variant + ".json"));
        const auto external = read(profiles / "machine" / ("Snapmaker U1 ESP32" + variant + ".json"));
        CHECK(native.value("supports_esp32_timelapse", std::string("0")) == "0");
        CHECK(external.at("inherits") == native.at("name"));
        CHECK(external.at("supports_esp32_timelapse") == "1");
        CHECK(external.at("esp32_timelapse_gcode") == "ESP_TIMELAPSE_SHOT");
        for (const char *hook : {"machine_start_gcode", "before_layer_change_gcode", "machine_end_gcode"})
            CHECK(native.at(hook).get<std::string>().find("{if timelapse_type != 2}") != std::string::npos);
    }
}

TEST_CASE("Generic Klipper printer presets retain ESP32 Timelapse Box fields", "[Config][Preset][Timelapse][ESP32]")
{
    DynamicPrintConfig full = DynamicPrintConfig::full_print_config();
    CHECK(full.opt_float("esp32_timelapse_park_x") == Catch::Approx(-99999.0));
    CHECK(full.opt_float("esp32_timelapse_park_y") == Catch::Approx(-99999.0));
    DynamicPrintConfig printer_defaults;
    printer_defaults.apply_only(full, Preset::printer_options(), true);

    Preset parent(Preset::TYPE_PRINTER, "Synthetic Klipper Parent", true);
    parent.config = printer_defaults;

    Preset child(Preset::TYPE_PRINTER, "Synthetic Klipper ESP32 Timelapse Box");
    child.config = parent.config;
    child.config.set_deserialize_strict({
        { "gcode_flavor", "klipper" },
        { "supports_esp32_timelapse", true },
        { "esp32_timelapse_gcode", "SYNTHETIC_ESP_TIMELAPSE_SHOT" },
        { "esp32_timelapse_park_x", 17.5 },
        { "esp32_timelapse_park_y", 231.25 },
        { "esp32_timelapse_travel_speed", 12345.0 },
        { "esp32_timelapse_dwell_ms", 2345 }
    });
    child.config.set_key_value("invalid_synthetic_printer_key", new ConfigOptionString("remove me"));

    const std::string removed = Preset::remove_invalid_keys(child.config, parent.config);
    CHECK(removed.find("invalid_synthetic_printer_key") != std::string::npos);
    CHECK_FALSE(child.config.has("invalid_synthetic_printer_key"));

    const std::array<const char*, 6> esp32_keys = {
        "supports_esp32_timelapse",
        "esp32_timelapse_gcode",
        "esp32_timelapse_park_x",
        "esp32_timelapse_park_y",
        "esp32_timelapse_travel_speed",
        "esp32_timelapse_dwell_ms"
    };
    for (const char* key : esp32_keys) {
        INFO("printer option " << key);
        REQUIRE(child.config.has(key));
        CHECK(std::find(Preset::printer_options().begin(), Preset::printer_options().end(), key) != Preset::printer_options().end());
    }

    const boost::filesystem::path path = boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("synthetic-klipper-esp32-timelapse-%%%%-%%%%.json");
    child.file = path.string();
    child.save(&parent.config);

    Preset loaded(Preset::TYPE_PRINTER, "Synthetic Klipper ESP32 Timelapse Box");
    loaded.file = path.string();
    loaded.reload(parent);

    CHECK(loaded.config.opt_enum<GCodeFlavor>("gcode_flavor") == gcfKlipper);
    CHECK(loaded.config.opt_bool("supports_esp32_timelapse"));
    CHECK(loaded.config.opt_string("esp32_timelapse_gcode") == "SYNTHETIC_ESP_TIMELAPSE_SHOT");
    CHECK(loaded.config.opt_float("esp32_timelapse_park_x") == Catch::Approx(17.5));
    CHECK(loaded.config.opt_float("esp32_timelapse_park_y") == Catch::Approx(231.25));
    CHECK(loaded.config.opt_float("esp32_timelapse_travel_speed") == Catch::Approx(12345.0));
    CHECK(loaded.config.opt_int("esp32_timelapse_dwell_ms") == 2345);

    boost::filesystem::remove(path);
    boost::filesystem::path info_path(path);
    info_path.replace_extension(".info");
    boost::filesystem::remove(info_path);
}

TEST_CASE("Smooth timelapse tower semantics include active ESP32 Timelapse Box", "[Config][Timelapse][ESP32]")
{
    DynamicPrintConfig process = DynamicPrintConfig::full_print_config();
    process.set_deserialize_strict("timelapse_type", "1");

    DynamicPrintConfig esp32_printer = DynamicPrintConfig::full_print_config();
    esp32_printer.set_deserialize_strict({
        { "gcode_flavor", "klipper" },
        { "supports_esp32_timelapse", true }
    });
    DynamicPrintConfig bambu_printer = DynamicPrintConfig::full_print_config();
    bambu_printer.set_deserialize_strict({
        { "gcode_flavor", "marlin" },
        { "supports_esp32_timelapse", false }
    });

    CHECK(dynamic_print_config_uses_legacy_smooth_timelapse(process, esp32_printer));
    CHECK(dynamic_print_config_uses_legacy_smooth_timelapse(process, bambu_printer));
    CHECK(dynamic_print_config_uses_smooth_timelapse_tower(process, esp32_printer));
    CHECK(dynamic_print_config_uses_smooth_timelapse_tower(process, bambu_printer));

    CHECK_FALSE(should_reserve_wipe_tower(false, true, 1));
    CHECK_FALSE(should_reserve_wipe_tower(true, false, 1));
    CHECK(should_reserve_wipe_tower(true, false, 2));
    CHECK(should_reserve_wipe_tower(true, true, 1));

    DynamicPrintConfig normalized_esp32 = esp32_printer;
    normalized_esp32.set_deserialize_strict({
        { "timelapse_type", "1" },
        { "enable_prime_tower", false }
    });

    SECTION("both normalization entry points force the single-tool ESP32 tower on") {
        DynamicPrintConfig normalized_legacy_path = normalized_esp32;
        normalized_legacy_path.normalize_fdm(1);
        CHECK(normalized_legacy_path.opt_bool("enable_prime_tower"));

        DynamicPrintConfig normalized_split_path = normalized_esp32;
        normalized_split_path.normalize_fdm_1();
        CHECK(normalized_split_path.opt_bool("enable_prime_tower"));
        const t_config_option_keys changed = normalized_split_path.normalize_fdm_2(1, 1);
        CHECK(normalized_split_path.opt_bool("enable_prime_tower"));
        CHECK(std::find(changed.begin(), changed.end(), "enable_prime_tower") == changed.end());
    }

    SECTION("split normalization reports the automatic Smooth tower change") {
        const t_config_option_keys changed = normalized_esp32.normalize_fdm_2(1, 1);
        CHECK(normalized_esp32.opt_bool("enable_prime_tower"));
        CHECK(std::find(changed.begin(), changed.end(), "enable_prime_tower") != changed.end());
    }

    SECTION("Off and Traditional do not retain a forced single-tool tower") {
        for (const char* type : { "2", "0" }) {
            DynamicPrintConfig switched = esp32_printer;
            switched.set_deserialize_strict({
                { "timelapse_type", type },
                { "enable_prime_tower", true }
            });
            switched.normalize_fdm_2(1, 1);
            CHECK_FALSE(switched.opt_bool("enable_prime_tower"));
        }
    }

    DynamicPrintConfig normalized_bambu = bambu_printer;
    normalized_bambu.set_deserialize_strict({
        { "timelapse_type", "1" },
        { "enable_prime_tower", true }
    });
    normalized_bambu.normalize_fdm_2(1, 1);
    CHECK(normalized_bambu.opt_bool("enable_prime_tower"));
}
