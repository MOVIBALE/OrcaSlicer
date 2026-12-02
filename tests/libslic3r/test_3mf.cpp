#include <catch2/catch_test_macros.hpp>

#include "libslic3r/Model.hpp"
#include "libslic3r/Format/3mf.hpp"
#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/Format/STL.hpp"
#include "libslic3r/miniz_extension.hpp"
#include "libslic3r/PrintConfig.hpp"

#include <boost/filesystem/operations.hpp>

#include <array>

using namespace Slic3r;

static std::string read_3mf_member(const boost::filesystem::path& path, const char* member)
{
    mz_zip_archive archive;
    mz_zip_zero_struct(&archive);
    REQUIRE(mz_zip_reader_init_file(&archive, path.string().c_str(), 0));
    const int index = mz_zip_reader_locate_file(&archive, member, nullptr, 0);
    REQUIRE(index >= 0);
    mz_zip_archive_file_stat stat;
    REQUIRE(mz_zip_reader_file_stat(&archive, index, &stat));
    std::string buffer(static_cast<size_t>(stat.m_uncomp_size), '\0');
    REQUIRE(mz_zip_reader_extract_file_to_mem(&archive, member, buffer.data(), buffer.size(), 0));
    mz_zip_reader_end(&archive);
    return buffer;
}

SCENARIO("Reading 3mf file", "[3mf]") {
    GIVEN("umlauts in the path of the file") {
        Model model;
        WHEN("3mf model is read") {
        	std::string path = std::string(TEST_DATA_DIR) + "/test_3mf/Geräte/Büchse.3mf";
        	DynamicPrintConfig config;
            ConfigSubstitutionContext ctxt{ ForwardCompatibilitySubstitutionRule::Disable };
            bool ret = load_3mf(path.c_str(), config, ctxt, &model, false);
            THEN("load should succeed") {
                REQUIRE(ret);
            }
        }
    }
}

SCENARIO("Export+Import geometry to/from 3mf file cycle", "[3mf]") {
    GIVEN("world vertices coordinates before save") {
        // load a model from stl file
        Model src_model;
        std::string src_file = std::string(TEST_DATA_DIR) + "/test_3mf/Prusa.stl";
        load_stl(src_file.c_str(), &src_model);
        src_model.add_default_instances();

        ModelObject* src_object = src_model.objects.front();

        // apply generic transformation to the 1st volume
        Geometry::Transformation src_volume_transform;
        src_volume_transform.set_offset({ 10.0, 20.0, 0.0 });
        src_volume_transform.set_rotation({ Geometry::deg2rad(25.0), Geometry::deg2rad(35.0), Geometry::deg2rad(45.0) });
        src_volume_transform.set_scaling_factor({ 1.1, 1.2, 1.3 });
        src_volume_transform.set_mirror({ -1.0, 1.0, -1.0 });
        src_object->volumes.front()->set_transformation(src_volume_transform);

        // apply generic transformation to the 1st instance
        Geometry::Transformation src_instance_transform;
        src_instance_transform.set_offset({ 5.0, 10.0, 0.0 });
        src_instance_transform.set_rotation({ Geometry::deg2rad(12.0), Geometry::deg2rad(13.0), Geometry::deg2rad(14.0) });
        src_instance_transform.set_scaling_factor({ 0.9, 0.8, 0.7 });
        src_instance_transform.set_mirror({ 1.0, -1.0, -1.0 });
        src_object->instances.front()->set_transformation(src_instance_transform);

        WHEN("model is saved+loaded to/from 3mf file") {
            // save the model to 3mf file
            std::string test_file = std::string(TEST_DATA_DIR) + "/test_3mf/prusa.3mf";
            store_3mf(test_file.c_str(), &src_model, nullptr, false);

            // load back the model from the 3mf file
            Model dst_model;
            DynamicPrintConfig dst_config;
            {
                ConfigSubstitutionContext ctxt{ ForwardCompatibilitySubstitutionRule::Disable };
                load_3mf(test_file.c_str(), dst_config, ctxt, &dst_model, false);
            }
            boost::filesystem::remove(test_file);

            // compare meshes
            TriangleMesh src_mesh = src_model.mesh();
            TriangleMesh dst_mesh = dst_model.mesh();

            bool res = src_mesh.its.vertices.size() == dst_mesh.its.vertices.size();
            if (res) {
                for (size_t i = 0; i < dst_mesh.its.vertices.size(); ++i) {
                    res &= dst_mesh.its.vertices[i].isApprox(src_mesh.its.vertices[i]);
                }
            }
            THEN("world vertices coordinates after load match") {
                REQUIRE(res);
            }
        }
    }
}

TEST_CASE("Timelapse type and Progressive target round-trip through 3MF", "[3mf][Timelapse][ESP32][ProgressiveTimelapse]")
{
    const std::array<std::pair<const char*, TimelapseType>, 4> cases {{
        { "0", TimelapseType::tlTraditional },
        { "1", TimelapseType::tlSmooth },
        { "2", TimelapseType::tlOff },
        { "3", TimelapseType::tlProgressive }
    }};

    for (const auto& [stored, expected] : cases) {
        INFO("stored timelapse_type=" << stored);
        Model model;
        std::string src_file = std::string(TEST_DATA_DIR) + "/test_3mf/Prusa.stl";
        load_stl(src_file.c_str(), &model);
        model.add_default_instances();

        DynamicPrintConfig config;
        config.set_deserialize_strict({
            { "timelapse_type", stored },
            { "progressive_timelapse_target_frames", "345" },
            { "filament_colour", "#000000" }
        });

        const boost::filesystem::path test_file = boost::filesystem::temp_directory_path() /
            boost::filesystem::unique_path("progressive-timelapse-%%%%-%%%%.3mf");
        const std::string test_file_string = test_file.string();

        PlateData plate;
        plate.plate_index = 0;
        plate.plate_name = "Plate 1";
        plate.objects_and_instances.emplace_back(0, 0);
        plate.is_sliced_valid = true;
        plate.printer_model_id = "Snapmaker U1";
        plate.nozzle_diameters = "0.4";

        StoreParams store_params;
        store_params.path = test_file_string.c_str();
        store_params.model = &model;
        store_params.config = &config;
        store_params.plate_data_list.push_back(&plate);
        store_params.strategy = SaveStrategy::Silence | SaveStrategy::SkipStatic | SaveStrategy::SkipAuxiliary;
        REQUIRE(store_bbs_3mf(store_params));

        const std::string project_settings = read_3mf_member(test_file, "Metadata/project_settings.config");
        const size_t timelapse_key = project_settings.find("\"timelapse_type\"");
        REQUIRE(timelapse_key != std::string::npos);
        CHECK(project_settings.find(stored, timelapse_key) != std::string::npos);
        const size_t target_key = project_settings.find("\"progressive_timelapse_target_frames\"");
        REQUIRE(target_key != std::string::npos);
        CHECK(project_settings.find("345", target_key) != std::string::npos);

        DynamicPrintConfig loaded_config = DynamicPrintConfig::full_print_config();
        ConfigSubstitutionContext ctxt{ ForwardCompatibilitySubstitutionRule::Disable };
        Model loaded_model;
        PlateDataPtrs loaded_plates;
        std::vector<Preset*> project_presets;
        bool is_bbl_3mf = false;
        Semver file_version;
        REQUIRE(load_bbs_3mf(test_file.string().c_str(), &loaded_config, &ctxt, &loaded_model, &loaded_plates,
            &project_presets, &is_bbl_3mf, &file_version, nullptr, LoadStrategy::LoadModel | LoadStrategy::LoadConfig));
        release_PlateData_list(loaded_plates);
        boost::filesystem::remove(test_file);

        REQUIRE(loaded_config.has("timelapse_type"));
        CHECK(loaded_config.opt_enum<TimelapseType>("timelapse_type") == expected);
        REQUIRE(loaded_config.has("progressive_timelapse_target_frames"));
        CHECK(loaded_config.opt_int("progressive_timelapse_target_frames") == 345);
    }
}

SCENARIO("2D convex hull of sinking object", "[3mf]") {
    GIVEN("model") {
        // load a model
        Model model;
        std::string src_file = std::string(TEST_DATA_DIR) + "/test_3mf/Prusa.stl";
        load_stl(src_file.c_str(), &model);
        model.add_default_instances();

        WHEN("model is rotated, scaled and set as sinking") {
            ModelObject* object = model.objects.front();
            object->center_around_origin(false);

            // set instance's attitude so that it is rotated, scaled and sinking
            ModelInstance* instance = object->instances.front();
            instance->set_rotation(X, -M_PI / 4.0);
            instance->set_offset(Vec3d::Zero());
            instance->set_scaling_factor({ 2.0, 2.0, 2.0 });

            // calculate 2D convex hull
            Polygon hull_2d = object->convex_hull_2d(instance->get_transformation().get_matrix());

            // verify result
            Points result = {
                { -91501495, -15914144 },
                { 91501495, -15914144 },
                { 91501495, 13792823 },
                { 34846496, 14717717 },
                { -85501495, 13917981 },
                { -91501495, 13792823 }
            };

            // Allow 1um error due to floating point rounding.
            bool res = hull_2d.points.size() == result.size();
            if (res)
                for (size_t i = 0; i < result.size(); ++ i) {
                    const Point &p1 = result[i];
                    const Point &p2 = hull_2d.points[i];
                    if (std::abs(p1.x() - p2.x()) > 1 || std::abs(p1.y() - p2.y()) > 1) {
                        res = false;
                        break;
                    }
                }
            THEN("2D convex hull should match with reference") {
                REQUIRE(res);
            }
        }
    }
}

