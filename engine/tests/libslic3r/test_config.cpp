#include <catch2/catch_all.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "catch2/catch_approx.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/PrintConfigConstants.hpp"
#include "libslic3r/LocalesUtils.hpp"

#include "test_utils.hpp"

#include <cereal/types/polymorphic.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>
#include <cereal/archives/binary.hpp>

#include <boost/nowide/fstream.hpp>
#include "libslic3r/Config.hpp"
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <map>
#include <iterator>
#include <nlohmann/json.hpp>

#include <set>
#include <sstream>
#include <vector>
#include <utility>
#include <catch2/matchers/catch_matchers_vector.hpp>

using namespace Slic3r;

SCENARIO("Generic config validation performs as expected.", "[Config]") {
    GIVEN("A config generated from default options") {
        Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
        WHEN( "outer_wall_line_width is set to 250%, a valid value") {
            config.set_deserialize_strict("outer_wall_line_width", "250%");
            THEN( "The config is read as valid.") {
                REQUIRE(config.validate().empty());
            }
        }
        WHEN( "outer_wall_line_width is set to -10, an invalid value") {
            config.set("outer_wall_line_width", -10);
            THEN( "Validate returns error") {
                REQUIRE_FALSE(config.validate().empty());
            }
        }

        WHEN( "wall_loops is set to -10, an invalid value") {
            config.set("wall_loops", -10);
            THEN( "Validate returns error") {
                REQUIRE_FALSE(config.validate().empty());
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
            config.set_deserialize_strict("raft_layers", "20");
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionInt>("raft_layers")->getInt() == 20);
            }
        }
	WHEN("An integer-based option is set through the integer interface") {
	    config.set("raft_layers", 100);
	    THEN("The underlying value is set correctly.") {
		REQUIRE(config.opt<ConfigOptionInt>("raft_layers")->getInt() == 100);
	    }
        }
        WHEN("An floating-point option is set through the integer interface") {
            config.set("max_bridge_length", 10);
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionFloat>("max_bridge_length")->getFloat() == 10.0);
            }
        }
        WHEN("A floating-point option is set through the double interface") {
            config.set("max_bridge_length", 5.5);
            THEN("The underlying value is set correctly.") {
                REQUIRE(config.opt<ConfigOptionFloat>("max_bridge_length")->getFloat() == 5.5);
            }
        }
        WHEN("An integer-based option is set through the double interface") {
            THEN("A BadOptionTypeException exception is thrown.") {
                REQUIRE_THROWS_AS(config.set("top_shell_layers", 5.5), BadOptionTypeException);
            }
        }
        WHEN("A numeric option is set to a non-numeric value.") {
	    auto prev_value = config.opt<ConfigOptionFloat>("max_bridge_length")->getFloat();
            THEN("A BadOptionTypeException exception is thrown.") {
                REQUIRE_THROWS_AS(config.set_deserialize_strict("max_bridge_length", "zzzz"), BadOptionValueException);
            }
            THEN("The value does not change.") {
                REQUIRE(config.opt<ConfigOptionFloat>("max_bridge_length")->getFloat() == prev_value);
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
        WHEN("A numeric vector is set from serialized string") {
	    config.set_deserialize_strict("temperature_vitrification", "10,20");
            THEN("The underlying value is set correctly.") {
                CHECK(config.opt<ConfigOptionInts>("temperature_vitrification")->get_at(0) == 10);
                CHECK(config.opt<ConfigOptionInts>("temperature_vitrification")->get_at(1) == 20);
            }
        }
	WHEN("An integer-based vector option is set through the set_key_value interface") {
	    config.set_key_value("temperature_vitrification", new ConfigOptionInts{10,20});
	    THEN("The underlying value is set correctly.") {
                CHECK(config.opt<ConfigOptionInts>("temperature_vitrification")->get_at(0) == 10);
                CHECK(config.opt<ConfigOptionInts>("temperature_vitrification")->get_at(1) == 20);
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
                REQUIRE(config.opt_float("layer_height") == INITIAL_LAYER_HEIGHT);
                REQUIRE(config.opt_int("raft_layers") == INITIAL_RAFT_LAYERS);
                REQUIRE(config.opt_bool("reduce_crossing_wall") == INITIAL_REDUCE_CROSSING_WALL);
            }
        }

        WHEN("opt_float called on an option that has been set.") {
            config.set("layer_height", INITIAL_LAYER_HEIGHT*2);
            THEN("The set value is returned.") {
                REQUIRE(config.opt_float("layer_height") == INITIAL_LAYER_HEIGHT*2);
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
            std::ostringstream ss;
            cereal::BinaryOutputArchive oarchive(ss);
            oarchive(cfg);
            serialized = ss.str();
	CAPTURE(serialized.length());

        THEN("Config object contains ini file options.") {
            DynamicPrintConfig cfg2;
                std::stringstream ss(serialized);
                cereal::BinaryInputArchive iarchive(ss);
                iarchive(cfg2);
	    CAPTURE(cfg.diff_report(cfg2));
            REQUIRE(cfg == cfg2);
        }
    }
}

SCENARIO("update_non_diff_values_to_base_config preserves child vectors when child has more extruders than parent",
         "[Config][Variant]") {
    GIVEN("A 2-extruder child printer config inheriting from a 1-extruder parent") {
        Slic3r::DynamicPrintConfig child;
        Slic3r::DynamicPrintConfig parent;

        child.set_key_value("nozzle_diameter",           new Slic3r::ConfigOptionFloats({0.4, 0.4}));
        child.set_key_value("printer_extruder_id",       new Slic3r::ConfigOptionInts({1, 2}));
        child.set_key_value("printer_extruder_variant",  new Slic3r::ConfigOptionStrings({"Direct Drive Standard", "Direct Drive Standard"}));
        child.set_key_value("retraction_length",         new Slic3r::ConfigOptionFloats({1.5, 1.5}));

        parent.set_key_value("nozzle_diameter",          new Slic3r::ConfigOptionFloats({0.4}));
        parent.set_key_value("printer_extruder_id",      new Slic3r::ConfigOptionInts({1}));
        parent.set_key_value("printer_extruder_variant", new Slic3r::ConfigOptionStrings({"Direct Drive Standard"}));
        parent.set_key_value("retraction_length",        new Slic3r::ConfigOptionFloats({0.8}));

        const Slic3r::t_config_option_keys keys = {
            "retraction_length", "printer_extruder_id", "printer_extruder_variant"
        };
        const std::set<std::string> different_keys = {
            "retraction_length", "printer_extruder_id", "printer_extruder_variant"
        };

        WHEN("update_non_diff_values_to_base_config is called") {
            std::string id_name  = "printer_extruder_id";
            std::string var_name = "printer_extruder_variant";
            child.update_non_diff_values_to_base_config(
                parent, keys, different_keys, id_name, var_name,
                Slic3r::printer_options_with_variant_1,
                Slic3r::printer_options_with_variant_2);

            THEN("printer_extruder_id retains size 2") {
                REQUIRE(child.option<Slic3r::ConfigOptionInts>("printer_extruder_id")->values.size() == 2);
            }
            THEN("printer_extruder_variant retains size 2") {
                REQUIRE(child.option<Slic3r::ConfigOptionStrings>("printer_extruder_variant")->values.size() == 2);
            }
            THEN("retraction_length retains size 2") {
                REQUIRE(child.option<Slic3r::ConfigOptionFloats>("retraction_length")->values.size() == 2);
            }
            THEN("printer_extruder_id values are preserved for both extruders") {
                auto* pe_id = child.option<Slic3r::ConfigOptionInts>("printer_extruder_id");
                REQUIRE(pe_id->values.size() == 2);
                REQUIRE(pe_id->values[0] == 1);
                REQUIRE(pe_id->values[1] == 2);
            }
        }
    }
}

SCENARIO("update_diff_values_to_child_config tolerates legacy machine-limit vector sizes",
         "[Config][Variant]") {
    GIVEN("A 4-nozzle parent with stride-2 limits extended to nozzles*2 but no printer_extruder_variant") {
        Slic3r::DynamicPrintConfig parent;
        Slic3r::DynamicPrintConfig child;

        parent.set_key_value("nozzle_diameter",
            new Slic3r::ConfigOptionFloats({0.4, 0.4, 0.4, 0.4}));
        parent.set_key_value("machine_max_acceleration_x",
            new Slic3r::ConfigOptionFloats({25000, 25000, 25000, 25000, 25000, 25000, 25000, 25000}));

        child.set_key_value("printer_extruder_id",
            new Slic3r::ConfigOptionInts({1, 2, 3, 4}));
        child.set_key_value("printer_extruder_variant",
            new Slic3r::ConfigOptionStrings({"Direct Drive Standard", "Direct Drive Standard",
                                             "Direct Drive Standard", "Direct Drive Standard"}));
        child.set_key_value("machine_max_acceleration_x",
            new Slic3r::ConfigOptionFloats({8000, 8000, 8000, 8000, 8000, 8000, 8000, 8000}));

        WHEN("update_diff_values_to_child_config merges the child overrides") {
            std::string id_name  = "printer_extruder_id";
            std::string var_name = "printer_extruder_variant";

            THEN("it does not throw on the legacy size mismatch") {
                REQUIRE_NOTHROW(parent.update_diff_values_to_child_config(
                    child, id_name, var_name,
                    Slic3r::printer_options_with_variant_1,
                    Slic3r::printer_options_with_variant_2));

                AND_THEN("the child's overridden machine limit is preserved") {
                    auto* mx = parent.option<Slic3r::ConfigOptionFloats>("machine_max_acceleration_x");
                    REQUIRE(mx != nullptr);
                    REQUIRE(mx->values.size() >= 2);
                    REQUIRE_THAT(mx->values[0], Catch::Matchers::WithinAbs(8000.0, 1e-6));
                    REQUIRE_THAT(mx->values[1], Catch::Matchers::WithinAbs(8000.0, 1e-6));
                }
            }
        }
    }
}

TEST_CASE("A variant index comes from the same variant and id, else the id's first variant", "[Config][Variant]") {
    const std::vector<std::string> variant_list{"Direct Drive Standard", "Direct Drive High Flow", "Direct Drive Standard"};
    const std::vector<int>         variant_ids{1, 1, 2};

    SECTION("same variant and id") {
        CHECK(Slic3r::find_variant_index("Direct Drive High Flow", 1, variant_list, variant_ids) == 1);
        CHECK(Slic3r::find_variant_index("Direct Drive Standard", 2, variant_list, variant_ids) == 2);
    }
    SECTION("a variant the id lacks falls back to the id's first variant") {
        CHECK(Slic3r::find_variant_index("Bowden Standard", 1, variant_list, variant_ids) == 0);
        CHECK(Slic3r::find_variant_index("Direct Drive High Flow", 2, variant_list, variant_ids) == 2);
    }
    SECTION("an id with no variants matches none") {
        CHECK(Slic3r::find_variant_index("Direct Drive Standard", 3, variant_list, variant_ids) == -1);
    }
    SECTION("a negative id or a list without ids matches any id") {
        CHECK(Slic3r::find_variant_index("Direct Drive High Flow", -1, variant_list, variant_ids) == 1);
        CHECK(Slic3r::find_variant_index("Direct Drive High Flow", 2, variant_list, {}) == 1);
    }
    SECTION("a variant past a shorter id list gets no variant index") {
        CHECK(Slic3r::map_variant_indices(variant_list, {1}, variant_list, variant_ids) == std::vector<int>{0, -1, -1});
    }
    SECTION("a list without variant strings has one variant per id, and an empty one a single variant") {
        CHECK(Slic3r::map_variant_indices(variant_list, variant_ids, {}, {1, 2}) == std::vector<int>{0, 0, 1});
        CHECK(Slic3r::map_variant_indices(variant_list, variant_ids, {}, {}) == std::vector<int>{0, 0, 0});
    }
}

SCENARIO("update_diff_values_to_child_config keeps a child's values on variants it does not list",
         "[Config][Variant]") {
    std::set<std::string> no_keys;
    auto variants = [](std::initializer_list<std::string> names) { return new Slic3r::ConfigOptionStrings(names); };

    GIVEN("A filament parent with three variants") {
        Slic3r::DynamicPrintConfig parent;
        parent.set_key_value("filament_extruder_variant",
            variants({"Direct Drive Standard", "Bowden Standard", "Direct Drive High Flow"}));
        parent.set_deserialize_strict("nozzle_temperature", "220,220,220");

        WHEN("the child was saved when the parent had only its first variant") {
            Slic3r::DynamicPrintConfig child;
            child.set_key_value("filament_extruder_variant", variants({"Direct Drive Standard"}));
            child.set_deserialize_strict("nozzle_temperature", "199");
            parent.update_diff_values_to_child_config(child, "", "filament_extruder_variant",
                                                      Slic3r::filament_options_with_variant, no_keys);
            THEN("the child's value applies to every variant") {
                REQUIRE(parent.opt_serialize("nozzle_temperature") == "199,199,199");
            }
        }
        WHEN("the child lists every variant, in another order") {
            Slic3r::DynamicPrintConfig child;
            child.set_key_value("filament_extruder_variant",
                variants({"Bowden Standard", "Direct Drive High Flow", "Direct Drive Standard"}));
            child.set_deserialize_strict("nozzle_temperature", "190,205,199");
            parent.update_diff_values_to_child_config(child, "", "filament_extruder_variant",
                                                      Slic3r::filament_options_with_variant, no_keys);
            THEN("each variant keeps its own value") {
                REQUIRE(parent.opt_serialize("nozzle_temperature") == "199,190,205");
            }
        }
        WHEN("the child lists no variants") {
            Slic3r::DynamicPrintConfig child;
            child.set_deserialize_strict("nozzle_temperature", "199");
            parent.update_diff_values_to_child_config(child, "", "filament_extruder_variant",
                                                      Slic3r::filament_options_with_variant, no_keys);
            THEN("the child's value applies to every variant") {
                REQUIRE(parent.opt_serialize("nozzle_temperature") == "199,199,199");
            }
        }
    }

    GIVEN("A two-extruder printer parent with two variants per extruder") {
        Slic3r::DynamicPrintConfig parent;
        parent.set_key_value("printer_extruder_variant",
            variants({"Direct Drive Standard", "Direct Drive High Flow", "Direct Drive Standard", "Direct Drive High Flow"}));
        parent.set_key_value("printer_extruder_id", new Slic3r::ConfigOptionInts({1, 1, 2, 2}));
        parent.set_deserialize_strict("retraction_length", "0.8,0.8,0.8,0.8");

        WHEN("the child lists only the Standard variant of each extruder") {
            Slic3r::DynamicPrintConfig child;
            child.set_key_value("printer_extruder_variant", variants({"Direct Drive Standard", "Direct Drive Standard"}));
            child.set_key_value("printer_extruder_id", new Slic3r::ConfigOptionInts({1, 2}));
            child.set_deserialize_strict("retraction_length", "1.1,2.2");
            parent.update_diff_values_to_child_config(child, "printer_extruder_id", "printer_extruder_variant",
                                                      Slic3r::printer_options_with_variant_1,
                                                      Slic3r::printer_options_with_variant_2);
            THEN("each extruder's High Flow variant takes that extruder's value") {
                REQUIRE(parent.opt_serialize("retraction_length") == "1.1,1.1,2.2,2.2");
            }
        }
        WHEN("the child lists no variants") {
            Slic3r::DynamicPrintConfig child;
            child.set_deserialize_strict("retraction_length", "1.1");
            parent.update_diff_values_to_child_config(child, "printer_extruder_id", "printer_extruder_variant",
                                                      Slic3r::printer_options_with_variant_1,
                                                      Slic3r::printer_options_with_variant_2);
            THEN("only the first extruder's variants take the child's value") {
                REQUIRE(parent.opt_serialize("retraction_length") == "1.1,1.1,0.8,0.8");
            }
        }
    }
}

SCENARIO("update_non_diff_values_to_base_config keeps a project's changed values on variants it does not list",
         "[Config][Variant]") {
    std::set<std::string> no_keys;
    auto variants = [](std::initializer_list<std::string> names) { return new Slic3r::ConfigOptionStrings(names); };

    GIVEN("A filament base with three variants") {
        Slic3r::DynamicPrintConfig base;
        base.set_key_value("filament_extruder_variant",
            variants({"Direct Drive Standard", "Bowden Standard", "Direct Drive High Flow"}));
        base.set_deserialize_strict("nozzle_temperature", "220,220,220");

        WHEN("the project was saved when the base had only its first variant") {
            Slic3r::DynamicPrintConfig project;
            project.set_key_value("filament_extruder_variant", variants({"Direct Drive Standard"}));
            project.set_deserialize_strict("nozzle_temperature", "199");

            AND_WHEN("the project lists the value as changed") {
                project.update_non_diff_values_to_base_config(base, project.keys(), {"nozzle_temperature"}, "", "filament_extruder_variant",
                                                              Slic3r::filament_options_with_variant, no_keys);
                THEN("the project's value applies to every variant") {
                    REQUIRE(project.opt_serialize("nozzle_temperature") == "199,199,199");
                }
            }
            AND_WHEN("the project does not list the value as changed") {
                project.update_non_diff_values_to_base_config(base, project.keys(), {}, "", "filament_extruder_variant",
                                                              Slic3r::filament_options_with_variant, no_keys);
                THEN("the base's values replace it") {
                    REQUIRE(project.opt_serialize("nozzle_temperature") == "220,220,220");
                }
            }
        }
        WHEN("the project lists every variant, in another order") {
            Slic3r::DynamicPrintConfig project;
            project.set_key_value("filament_extruder_variant",
                variants({"Bowden Standard", "Direct Drive High Flow", "Direct Drive Standard"}));
            project.set_deserialize_strict("nozzle_temperature", "190,205,199");
            project.update_non_diff_values_to_base_config(base, project.keys(), {"nozzle_temperature"}, "", "filament_extruder_variant",
                                                          Slic3r::filament_options_with_variant, no_keys);
            THEN("each variant keeps its own value") {
                REQUIRE(project.opt_serialize("nozzle_temperature") == "199,190,205");
            }
        }
        WHEN("the project lists no variants") {
            Slic3r::DynamicPrintConfig project;
            project.set_deserialize_strict("nozzle_temperature", "199");
            project.update_non_diff_values_to_base_config(base, project.keys(), {"nozzle_temperature"}, "", "filament_extruder_variant",
                                                          Slic3r::filament_options_with_variant, no_keys);
            THEN("the project's value applies to every variant") {
                REQUIRE(project.opt_serialize("nozzle_temperature") == "199,199,199");
            }
        }
    }

    GIVEN("A two-extruder printer base with two variants per extruder") {
        Slic3r::DynamicPrintConfig base;
        base.set_key_value("printer_extruder_variant",
            variants({"Direct Drive Standard", "Direct Drive High Flow", "Direct Drive Standard", "Direct Drive High Flow"}));
        base.set_key_value("printer_extruder_id", new Slic3r::ConfigOptionInts({1, 1, 2, 2}));
        base.set_deserialize_strict("retraction_length", "0.8,0.8,0.8,0.8");

        WHEN("the project lists only the Standard variant of each extruder") {
            Slic3r::DynamicPrintConfig project;
            project.set_key_value("printer_extruder_variant", variants({"Direct Drive Standard", "Direct Drive Standard"}));
            project.set_key_value("printer_extruder_id", new Slic3r::ConfigOptionInts({1, 2}));
            project.set_deserialize_strict("retraction_length", "1.1,2.2");
            project.update_non_diff_values_to_base_config(base, project.keys(), {"retraction_length"}, "printer_extruder_id", "printer_extruder_variant",
                                                          Slic3r::printer_options_with_variant_1,
                                                          Slic3r::printer_options_with_variant_2);
            THEN("each extruder's High Flow variant takes that extruder's value") {
                REQUIRE(project.opt_serialize("retraction_length") == "1.1,1.1,2.2,2.2");
            }
        }
        WHEN("the project lists only the Standard variant of each extruder, and the variant lists as changed") {
            Slic3r::DynamicPrintConfig project;
            project.set_key_value("printer_extruder_variant", variants({"Direct Drive Standard", "Direct Drive Standard"}));
            project.set_key_value("printer_extruder_id", new Slic3r::ConfigOptionInts({1, 2}));
            project.set_deserialize_strict("machine_max_speed_x", "300,100,400,150");
            base.set_deserialize_strict("machine_max_speed_x", "500,200,500,200,500,200,500,200");
            project.update_non_diff_values_to_base_config(base, project.keys(),
                                                          {"machine_max_speed_x", "printer_extruder_id", "printer_extruder_variant"},
                                                          "printer_extruder_id", "printer_extruder_variant",
                                                          Slic3r::printer_options_with_variant_1,
                                                          Slic3r::printer_options_with_variant_2);
            THEN("the variant lists are the base's") {
                REQUIRE(project.opt_serialize("printer_extruder_variant") == base.opt_serialize("printer_extruder_variant"));
                REQUIRE(project.opt_serialize("printer_extruder_id") == "1,1,2,2");
            }
            THEN("each extruder's High Flow variant takes that extruder's pair of limits") {
                REQUIRE(project.opt_serialize("machine_max_speed_x") == "300,100,300,100,400,150,400,150");
            }
        }
        WHEN("the project lists no variants") {
            Slic3r::DynamicPrintConfig project;
            project.set_deserialize_strict("retraction_length", "1.1");
            project.update_non_diff_values_to_base_config(base, project.keys(), {"retraction_length"}, "printer_extruder_id", "printer_extruder_variant",
                                                          Slic3r::printer_options_with_variant_1,
                                                          Slic3r::printer_options_with_variant_2);
            THEN("only the first extruder's variants take the project's value") {
                REQUIRE(project.opt_serialize("retraction_length") == "1.1,1.1,0.8,0.8");
            }
        }
    }
}

TEST_CASE("save_to_json round-trips plugin capability references as strings", "[Config][plugins]") {
    ScopedTemporaryFile tmp(".json");
    const std::vector<std::string> refs = {
        "local_plugin;;inset",
        "cloud_plugin;550e8400-e29b-41d4-a716-446655440000;inset"
    };

    std::unique_ptr<DynamicPrintConfig> config_ptr(
        DynamicPrintConfig::new_from_defaults_keys({"slicing_pipeline_plugin"}));
    DynamicPrintConfig config = std::move(*config_ptr);
    config.option<ConfigOptionStrings>("slicing_pipeline_plugin", true)->values = refs;
    config.save_to_json(tmp.string(), "test_preset", "User", "1.0.0.0");

    nlohmann::json j;
    {
        boost::nowide::ifstream ifs(tmp.string());
        ifs >> j;
    }
    REQUIRE(j["slicing_pipeline_plugin"] == nlohmann::json(refs));
    CHECK_FALSE(j.contains("plugins"));

    DynamicPrintConfig reloaded = DynamicPrintConfig::full_print_config();
    ConfigSubstitutionContext substitutions(ForwardCompatibilitySubstitutionRule::Disable);
    std::map<std::string, std::string> key_values;
    std::string reason;
    REQUIRE(reloaded.load_from_json(tmp.string(), substitutions, true, key_values, reason) == 0);
    CHECK(reason.empty());
    CHECK(reloaded.option<ConfigOptionStrings>("slicing_pipeline_plugin")->values == refs);
}

TEST_CASE("load_from_json hands a preset's include list to the caller instead of the config", "[Config]") {
    ScopedTemporaryFile tmp(".json");
    {
        boost::nowide::ofstream ofs(tmp.string());
        ofs << R"({"type":"machine","name":"P","instantiation":"true","include":["T start","T end"],"machine_end_gcode":"M84"})";
    }
    DynamicPrintConfig config;
    ConfigSubstitutionContext substitutions(ForwardCompatibilitySubstitutionRule::Disable);
    std::map<std::string, std::string> key_values;
    std::string reason;
    REQUIRE(config.load_from_json(tmp.string(), substitutions, false, key_values, reason) == 0);
    CHECK(reason.empty());
    CHECK(key_values["include"] == R"(["T start","T end"])");
    CHECK_FALSE(config.has("include"));
    CHECK(substitutions.unrecogized_keys.empty());
    CHECK(config.opt_string("machine_end_gcode") == "M84");
}

TEST_CASE("save_to_json writes the same document to a stream as to a file", "[Config]") {
    DynamicPrintConfig config;
    config.set_key_value("layer_height", new ConfigOptionFloat(0.2));
    config.set_key_value("wall_loops", new ConfigOptionInt(3));
    config.set_key_value("filament_type", new ConfigOptionStrings({ "PLA", "PETG" }));
    config.set_key_value("machine_start_gcode", new ConfigOptionString("G28\nG1 Z5"));

    ScopedTemporaryFile tmp(".json");
    config.save_to_json(tmp.string(), "test_preset", "User", "1.0.0.0");
    std::string file_contents;
    {
        boost::nowide::ifstream ifs(tmp.string());
        file_contents.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    }
    REQUIRE_FALSE(file_contents.empty());
    CHECK(file_contents.rfind("{\n\t\"", 0) == 0);
    CHECK(file_contents.back() == '\n');

    std::ostringstream strict, replaced;
    config.save_to_json(strict, "test_preset", "User", "1.0.0.0");
    config.save_to_json(replaced, "test_preset", "User", "1.0.0.0", true);
    CHECK(strict.str() == file_contents);
    CHECK(replaced.str() == file_contents);
    CHECK(nlohmann::json::parse(strict.str())["machine_start_gcode"] == "G28\nG1 Z5");
}

TEST_CASE("save_to_json replaces invalid UTF-8 in a stream only when asked", "[Config]") {
    DynamicPrintConfig config;
    config.set_key_value("machine_start_gcode", new ConfigOptionString("G28 ; \xff"));

    std::ostringstream strict, replaced;
    CHECK_THROWS_AS(config.save_to_json(strict, "test_preset", "User", "1.0.0.0"), nlohmann::json::type_error);
    REQUIRE_NOTHROW(config.save_to_json(replaced, "test_preset", "User", "1.0.0.0", true));
    CHECK(nlohmann::json::parse(replaced.str())["machine_start_gcode"] == "G28 ; \xEF\xBF\xBD");
}

TEST_CASE("save_to_json leaves an existing file untouched when the config cannot be serialized", "[Config]") {
    DynamicPrintConfig config;
    config.set_key_value("machine_start_gcode", new ConfigOptionString("G28 ; \xff"));

    ScopedTemporaryFile tmp(".json");
    {
        boost::nowide::ofstream ofs(tmp.string());
        ofs << "previous";
    }
    CHECK_THROWS_AS(config.save_to_json(tmp.string(), "test_preset", "User", "1.0.0.0"), nlohmann::json::type_error);

    boost::nowide::ifstream ifs(tmp.string());
    const std::string contents((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    CHECK(contents == "previous");
}

TEST_CASE("plugin capability references survive string-map serialization", "[Config][plugins]") {
    const std::vector<std::string> refs = {
        "master_plugin;;header-stamp",
        "Sample Plugin;1f998ea9-0183-4cc5-957f-4eef659ba4e6;G-code Benchmark (.py)"
    };

    DynamicPrintConfig original = DynamicPrintConfig::full_print_config();
    original.option<ConfigOptionStrings>("slicing_pipeline_plugin", true)->values = refs;

    std::map<std::string, std::string> serialized{
        {"slicing_pipeline_plugin", original.option<ConfigOptionStrings>("slicing_pipeline_plugin")->serialize()}
    };
    CHECK(serialized["slicing_pipeline_plugin"].find("\"master_plugin;;header-stamp\"") != std::string::npos);

    DynamicPrintConfig reloaded = DynamicPrintConfig::full_print_config();
    reloaded.load_string_map(serialized, ForwardCompatibilitySubstitutionRule::Disable);

    CHECK(reloaded.option<ConfigOptionStrings>("slicing_pipeline_plugin")->values == refs);
}

namespace {
struct PluginResolverFixture {
    PluginResolverFixture() {
        ConfigBase::set_resolve_capability_fn([](const std::string& name, const std::string& type) {
            return name.empty() ? std::string() : name + ";;" + type;
        });
    }
    ~PluginResolverFixture() { ConfigBase::set_resolve_capability_fn(nullptr); }
};
}

SCENARIO("ConfigOptionVector::set_to_index with stride=1 copies values correctly", "[Config][set_to_index]") {
    GIVEN("A destination vector and a source vector with 3 values") {
        Slic3r::ConfigOptionFloats dest({0.0});
        Slic3r::ConfigOptionFloats src({10.0, 20.0, 30.0});
        std::vector<int> variant_index = {0, 1, 2};
        int stride = 1;

        WHEN("set_to_index is called with stride=1") {
            dest.set_to_index(&src, variant_index, stride);

            THEN("The destination contains the source values") {
                REQUIRE(dest.values.size() == 3);
                REQUIRE(dest.values[0] == 10.0);
                REQUIRE(dest.values[1] == 20.0);
                REQUIRE(dest.values[2] == 30.0);
            }
        }
    }

    GIVEN("A destination vector and a source vector with subset mapping") {
        Slic3r::ConfigOptionFloats dest({0.0});
        Slic3r::ConfigOptionFloats src({100.0, 200.0, 300.0});
        std::vector<int> variant_index = {1, 2};
        int stride = 1;

        WHEN("set_to_index maps only indices 1 and 2") {
            dest.set_to_index(&src, variant_index, stride);

            THEN("Only the mapped values are copied, default fills the others") {
                REQUIRE(dest.values.size() == 2);
                REQUIRE(dest.values[0] == 200.0);
                REQUIRE(dest.values[1] == 300.0);
            }
        }
    }
}

SCENARIO("ConfigOptionVector::set_to_index with stride=2 copies grouped values correctly", "[Config][set_to_index]") {
    GIVEN("A destination vector and a source vector with stride=2 (e.g., nozzle groups)") {
        Slic3r::ConfigOptionFloats dest({0.0});
        Slic3r::ConfigOptionFloats src({10.0, 11.0, 20.0, 21.0, 30.0, 31.0, 40.0, 41.0});
        int stride = 2;

        WHEN("set_to_index maps groups 0, 1, 3") {
            std::vector<int> variant_index = {0, 1, 3};
            dest.set_to_index(&src, variant_index, stride);

            THEN("The destination has 3 groups (6 values) mapped correctly") {
                REQUIRE(dest.values.size() == 6);
                REQUIRE(dest.values[0] == 10.0);
                REQUIRE(dest.values[1] == 11.0);
                REQUIRE(dest.values[2] == 20.0);
                REQUIRE(dest.values[3] == 21.0);
                REQUIRE(dest.values[4] == 40.0);
                REQUIRE(dest.values[5] == 41.0);
            }
        }
    }

    GIVEN("A destination and a single-group source") {
        Slic3r::ConfigOptionFloats dest({0.0});
        Slic3r::ConfigOptionFloats src({50.0, 60.0});
        int stride = 2;

        WHEN("set_to_index maps group 0 from a single-group source") {
            std::vector<int> variant_index = {0};
            dest.set_to_index(&src, variant_index, stride);

            THEN("The destination contains the single group correctly") {
                REQUIRE(dest.values.size() == 2);
                REQUIRE(dest.values[0] == 50.0);
                REQUIRE(dest.values[1] == 60.0);
            }
        }
    }
}

SCENARIO("ConfigOptionVector::set_to_index handles empty dest_index", "[Config][set_to_index]") {
    GIVEN("A destination and source with stride=2") {
        Slic3r::ConfigOptionFloats dest({0.0});
        Slic3r::ConfigOptionFloats src({10.0, 11.0, 20.0, 21.0});
        std::vector<int> variant_index = {};
        int stride = 2;

        WHEN("set_to_index is called with an empty index vector") {
            dest.set_to_index(&src, variant_index, stride);

            THEN("The destination is resized to 0") {
                REQUIRE(dest.values.size() == 0);
            }
        }
    }
}

SCENARIO("ConfigOptionVector::set_to_index handles nil values in source", "[Config][set_to_index]") {
    GIVEN("A source with a nil group (stride=2)") {
        Slic3r::ConfigOptionFloatsNullable dest({0.0});
        Slic3r::ConfigOptionFloatsNullable src({10.0, 11.0,
            Slic3r::ConfigOptionFloatsNullable::nil_value(), Slic3r::ConfigOptionFloatsNullable::nil_value(),
            30.0, 31.0});
        int stride = 2;

        WHEN("set_to_index maps all groups including the nil one") {
            std::vector<int> variant_index = {0, 1, 2};
            dest.set_to_index(&src, variant_index, stride);

            THEN("Non-nil groups are copied and the nil group keeps the default") {
                REQUIRE(dest.values.size() == 6);
                REQUIRE(dest.values[0] == 10.0);
                REQUIRE(dest.values[1] == 11.0);
                REQUIRE(dest.values[2] == 10.0);
                REQUIRE(dest.values[3] == 10.0);
                REQUIRE(dest.values[4] == 30.0);
                REQUIRE(dest.values[5] == 31.0);
            }
        }
    }
}

SCENARIO("ConfigOptionVector::set_to_index handles out-of-bounds dest_index", "[Config][set_to_index]") {
    GIVEN("A source with only 2 groups (4 values) but dest_index references group 3") {
        Slic3r::ConfigOptionFloats dest({0.0});
        Slic3r::ConfigOptionFloats src({10.0, 11.0, 20.0, 21.0});
        int stride = 2;

        WHEN("set_to_index maps group 3 which is out of bounds") {
            std::vector<int> variant_index = {0, 3};
            dest.set_to_index(&src, variant_index, stride);

            THEN("Group 0 is copied, group 3 falls back to default without crashing") {
                REQUIRE(dest.values.size() == 4);
                REQUIRE(dest.values[0] == 10.0);
                REQUIRE(dest.values[1] == 11.0);
                REQUIRE(dest.values[2] == 10.0);
                REQUIRE(dest.values[3] == 10.0);
            }
        }
    }
}

SCENARIO("ConfigOptionVector::set_to_index handles negative dest_index values", "[Config][set_to_index]") {
    GIVEN("A destination and source with a negative entry in dest_index") {
        Slic3r::ConfigOptionFloats dest;
        Slic3r::ConfigOptionFloats src({100.0, 101.0, 200.0, 201.0});
        int stride = 2;

        WHEN("set_to_index maps group 0 and a negative index") {
            std::vector<int> variant_index = {-1, 0};
            dest.set_to_index(&src, variant_index, stride);

            THEN("The negative index is skipped, the valid group is copied") {
                REQUIRE(dest.values.size() == 4);
                REQUIRE(dest.values[0] == 100.0);
                REQUIRE(dest.values[1] == 100.0);
                REQUIRE(dest.values[2] == 100.0);
                REQUIRE(dest.values[3] == 101.0);
            }
        }
    }
}

SCENARIO("ConfigOptionVector::set_to_index handles single-element groups with stride=1", "[Config][set_to_index]") {
    GIVEN("A destination re-mapping one variant index with a stride=1 source") {
        Slic3r::ConfigOptionFloats dest({99.0, 99.0, 99.0, 99.0});
        Slic3r::ConfigOptionFloats src({0.5, 0.6, 0.7, 0.8});
        std::vector<int> variant_index = {1};
        int stride = 1;

        WHEN("set_to_index is called") {
            dest.set_to_index(&src, variant_index, stride);

            THEN("Only the mapped value is copied, rest are defaulted") {
                REQUIRE(dest.values.size() == 1);
                REQUIRE(dest.values[0] == 0.6);
            }
        }
    }
}

SCENARIO("ConfigOptionVector::set_to_index throws on incompatible type", "[Config][set_to_index]") {
    GIVEN("A Floats destination and an Ints source") {
        Slic3r::ConfigOptionFloats dest({0.0});
        Slic3r::ConfigOptionInts src({1, 2, 3});
        std::vector<int> variant_index = {0};
        int stride = 1;

        WHEN("set_to_index is called with mismatched types") {
            THEN("A ConfigurationError is thrown") {
                REQUIRE_THROWS_AS(dest.set_to_index(&src, variant_index, stride), Slic3r::ConfigurationError);
            }
        }
    }
}

TEST_CASE("get_filament_type treats empty vector options as absent", "[Config][Filament]")
{
    DynamicPrintConfig config;
    std::string displayed;

    SECTION("an empty filament_type yields no type at all")
    {
        config.set_key_value("filament_type", new ConfigOptionStrings());
        REQUIRE(config.get_filament_type(displayed, 0) == "");
    }

    SECTION("an empty filament_is_support falls back to the plain filament type")
    {
        config.set_key_value("filament_type", new ConfigOptionStrings({"PETG"}));
        config.set_key_value("filament_is_support", new ConfigOptionBools());
        REQUIRE(config.get_filament_type(displayed, 0) == "PETG");
        REQUIRE(displayed == "PETG");
    }

    SECTION("a support filament with an empty filament_id resolves from the type alone")
    {
        config.set_key_value("filament_type", new ConfigOptionStrings({"PLA"}));
        config.set_key_value("filament_is_support", new ConfigOptionBools({true}));
        config.set_key_value("filament_id", new ConfigOptionStrings());
        REQUIRE(config.get_filament_type(displayed, 0) == "PLA-S");
        REQUIRE(displayed == "Sup.PLA");
    }

    SECTION("a populated filament_id still selects the support type by id")
    {
        config.set_key_value("filament_type", new ConfigOptionStrings({"PETG"}));
        config.set_key_value("filament_is_support", new ConfigOptionBools({true}));
        config.set_key_value("filament_id", new ConfigOptionStrings({"GFS00"}));
        REQUIRE(config.get_filament_type(displayed, 0) == "PLA-S");
        REQUIRE(displayed == "Sup.PLA");
    }
}

TEST_CASE("handle_legacy migrates every IDEX/IQEX key testers already have", "[Config]") {
    ConfigSubstitutionContext ctxt(ForwardCompatibilitySubstitutionRule::Enable);

    DynamicPrintConfig era1;
    era1.set_deserialize("is_ixex", "1", ctxt);
    era1.set_deserialize("ixex_gantry_count", "2", ctxt);
    era1.set_deserialize("ixex_tools_per_gantry", "2", ctxt);
    era1.set_deserialize("ixex_carriage_width_x", "12.5", ctxt);
    era1.set_deserialize("ixex_carriage_width_y", "7.25", ctxt);
    era1.set_deserialize("ixex_carriage_margin", "1.5", ctxt);
    era1.set_deserialize("ixex_tool_layout", "front-right", ctxt);
    era1.set_deserialize("ixex_viz_theme", "deuteranopia", ctxt);
    era1.set_deserialize("ixex_parallel_mode", "copy", ctxt);
    era1.set_deserialize("ixex_mode_names", "\"Duplicate\";\"Mirror\"", ctxt);
    era1.set_deserialize("ixex_mode_active_tools", "\"0:P,1:C\";\"0:P,1:M\"", ctxt);
    era1.set_deserialize("ixex_mode_gcodes", "\"M118 copy\";\"M118 mirror\"", ctxt);

    REQUIRE(era1.option("is_imex") != nullptr);
    CHECK(era1.opt_bool("is_imex"));

    CHECK(era1.opt_int("imex_gantry_count") == 2);
    CHECK(era1.opt_int("imex_tools_per_gantry") == 2);
    CHECK(era1.opt_float("imex_nozzle_clearance_x") == Catch::Approx(12.5));
    CHECK(era1.opt_float("imex_nozzle_clearance_y") == Catch::Approx(7.25));
    CHECK(era1.opt_float("imex_carriage_margin") == Catch::Approx(1.5));
    CHECK(era1.opt_string("imex_parallel_mode") == "copy");

    CHECK(era1.opt_enum<ImexToolLayout>("imex_tool_layout") == ImexToolLayout::FrontRight);
    CHECK(era1.opt_enum<ImexVizTheme>("imex_viz_theme") == ImexVizTheme::Deuteranopia);

    CHECK(era1.opt_string("imex_mode_names", 0u) == "Duplicate");
    CHECK(era1.opt_string("imex_mode_names", 1u) == "Mirror");
    CHECK(era1.opt_string("imex_mode_active_tools", 0u) == "0:P,1:C");
    CHECK(era1.opt_string("imex_mode_gcodes", 1u) == "M118 mirror");

    DynamicPrintConfig era2;
    era2.set_deserialize("ixex_nozzle_clearance_x", "3.5", ctxt);
    CHECK(era2.opt_float("imex_nozzle_clearance_x") == Catch::Approx(3.5));

    DynamicPrintConfig era3;
    era3.set_deserialize("imex_nozzle_clearance_x", "9.0", ctxt);
    CHECK(era3.opt_float("imex_nozzle_clearance_x") == Catch::Approx(9.0));

    ConfigSubstitutionContext obsolete_ctxt(ForwardCompatibilitySubstitutionRule::Enable);
    DynamicPrintConfig        obsolete;
    obsolete.set_deserialize("ixex_primary_col", "1", obsolete_ctxt);
    obsolete.set_deserialize("ixex_primary_row", "0", obsolete_ctxt);
    CHECK(obsolete.option("imex_primary_col") == nullptr);
    CHECK(obsolete.option("imex_primary_row") == nullptr);
    CHECK(obsolete_ctxt.unrecogized_keys.size() == 2);
}

TEST_CASE("Static print configs compare, order and hash by their option values", "[Config]")
{
    SECTION("default-constructed configs are equal and find their options by key")
    {
        PrintObjectConfig a, b;
        REQUIRE(a == b);
        REQUIRE(a.hash() == b.hash());
        REQUIRE_FALSE(a < b);
        REQUIRE_FALSE(b < a);
        REQUIRE(a.optptr("layer_height") == &a.layer_height);
        REQUIRE(a.optptr("brim_object_gap") == &a.brim_object_gap);
    }

    SECTION("one differing option makes the configs unequal and orders them")
    {
        PrintObjectConfig a, b;
        b.layer_height.value = a.layer_height.value + 0.05;
        REQUIRE(a != b);
        REQUIRE(a.hash() != b.hash());
        REQUIRE(a < b);
        REQUIRE_FALSE(b < a);
    }

    SECTION("ordering is decided by the first option in declaration order that differs")
    {
        PrintObjectConfig a, b;
        a.brim_object_gap.value = b.brim_object_gap.value + 1.0;
        a.layer_height.value    = b.layer_height.value - 0.05;
        REQUIRE(b < a);
        REQUIRE_FALSE(a < b);
    }

    SECTION("a derived config sees differences in its parents and in its own options")
    {
        PrintConfig a, b;
        REQUIRE(a == b);
        REQUIRE(a.hash() == b.hash());

        b.gcode_flavor.value = b.gcode_flavor.value == gcfMarlinLegacy ? gcfKlipper : gcfMarlinLegacy;
        REQUIRE(a != b);
        REQUIRE(a.hash() != b.hash());

        PrintConfig c, d;
        d.skirt_distance.value = c.skirt_distance.value + 1.0;
        REQUIRE(c != d);
        REQUIRE(c.hash() != d.hash());
        REQUIRE(c.optptr("skirt_distance") == &c.skirt_distance);
        REQUIRE(c.optptr("gcode_flavor") == &c.gcode_flavor);
    }
}

namespace {

std::vector<std::string> differing_keys(const FullPrintConfig &a, const FullPrintConfig &b)
{
    std::vector<std::string> keys;
    for (const std::string &key : a.keys())
        if (a.opt_serialize(key) != b.opt_serialize(key))
            keys.push_back(key);
    return keys;
}

template<class Source> void check_member_apply_matches_key_apply(const Source &source)
{
    FullPrintConfig by_member;
    FullPrintConfig by_key;
    by_member.apply(source);
    by_key.apply_only(source, source.keys());
    CHECK(differing_keys(by_member, by_key).empty());
    CHECK_FALSE(differing_keys(by_member, FullPrintConfig()).empty());
}

}

TEST_CASE("A static config applies itself onto a config of its type as a lookup by name would", "[Config]")
{
    SECTION("region config")
    {
        PrintRegionConfig region;
        region.sparse_infill_pattern.value = ipGyroid;
        region.outer_wall_speed.values     = {37.};
        region.sparse_infill_density.value = 35.;
        FullPrintConfig full;
        REQUIRE(region.apply_to(full));
        check_member_apply_matches_key_apply(region);
    }
    SECTION("object config")
    {
        PrintObjectConfig object;
        object.seam_position.value  = spRear;
        object.wall_generator.value = PerimeterGeneratorType::Arachne;
        object.support_speed.values = {33.};
        object.enable_support.value = true;
        FullPrintConfig full;
        REQUIRE(object.apply_to(full));
        check_member_apply_matches_key_apply(object);
    }
    SECTION("G-code config, whose enum lists carry their names through a keys map")
    {
        GCodeConfig gcode;
        gcode.z_hop_types.values       = {int(zhtSpiral)};
        gcode.retraction_length.values = {1.5};
        FullPrintConfig full;
        REQUIRE(gcode.apply_to(full));
        check_member_apply_matches_key_apply(gcode);
    }
}

TEST_CASE("A static config applied onto a config of another type falls back to a lookup by name", "[Config]")
{
    PrintRegionConfig region;
    region.sparse_infill_pattern.value = ipGyroid;
    DynamicPrintConfig dynamic;
    REQUIRE_FALSE(region.apply_to(dynamic));
    dynamic.apply(region);
    CHECK(dynamic.opt_serialize("sparse_infill_pattern") == "gyroid");
}

TEST_CASE("Default options of enum lists get their definition's keys map", "[Config]")
{
    size_t enum_lists = 0;
    for (const auto &[key, def] : print_config_def.options) {
        if (def.type != coEnums || !def.default_value)
            continue;
        INFO(key);
        const std::unique_ptr<ConfigOption> opt(def.create_default_option());
        CHECK(*opt == *def.default_value);
        const auto *nullable_enums = dynamic_cast<const ConfigOptionEnumsGenericNullable *>(opt.get());
        const auto *enums          = dynamic_cast<const ConfigOptionEnumsGeneric *>(opt.get());
        REQUIRE((nullable_enums != nullptr) != (enums != nullptr));
        CHECK((nullable_enums != nullptr ? nullable_enums->keys_map : enums->keys_map) == def.enum_keys_map);
        ++enum_lists;
    }
    CHECK(enum_lists > 0);
}
