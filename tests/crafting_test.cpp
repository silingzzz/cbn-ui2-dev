#include "../src/map/map.h"
#include "../src/overmap/overmap.h"
#include "../src/overmap/overmapbuffer.h"
#include "../src/vehicle/vehicle_part.h"
#include "activity_actor_definitions.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "bionics.h"
#include "calendar.h"
#if defined( TILES )
#include <SDL3/SDL.h>
// This project's DebugLog() macro collides with ImGui's internal DebugLog()
// declaration on imgui.h's debug-tools section; shield just these includes.
#pragma push_macro("DebugLog")
#undef DebugLog
#include <imgui.h>
#include <imgui_internal.h>
#pragma pop_macro("DebugLog")
#include "action.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_shell.h"
#include "debug_log_capture.h"
#include "input.h"
#endif
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "character_functions.h"
#include "coordinates.h"
#include "craft_command.h"
#include "crafting.h"
#include "distribution_grid.h"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "map_helpers.h"
#include "npc.h"
#include "options_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "recipe.h"
#include "recipe_dictionary.h"
#include "requirements.h"
#include "state_helpers.h"
#include "string_id.h"
#include "type_id.h"
#include "value_ptr.h"
#include "vehicle/vehicle.h"
#include "weather/weather.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

class inventory;

static const bionic_id bio_digestion("bio_digestion");
static const trait_id trait_DEBUG_HS("DEBUG_HS");
static const trait_id trait_DEBUG_STORAGE("DEBUG_STORAGE");

TEST_CASE("recipe_subset") {
    clear_all_state();
    recipe_subset subset;

    REQUIRE(subset.size() == 0);
    GIVEN("a recipe of rum") {
        const recipe* r = &recipe_id("brew_rum").obj();

        WHEN("the recipe is included") {
            subset.include(r);

            THEN("it's in the subset") {
                CHECK(subset.size() == 1);
                CHECK(subset.contains(*r));
            }
            THEN("it has its default difficulty") {
                CHECK(subset.get_custom_difficulty(r) == r->difficulty);
            }
            THEN("it's in the right category") {
                const auto cat_recipes(subset.in_category("CC_FOOD"));

                CHECK(cat_recipes.size() == 1);
                CHECK(std::find(cat_recipes.begin(), cat_recipes.end(), r) != cat_recipes.end());
            }
            THEN("it uses water") {
                const auto comp_recipes(subset.of_component(itype_id("water")));

                CHECK(comp_recipes.size() == 1);
                CHECK(std::find(comp_recipes.begin(), comp_recipes.end(), r) != comp_recipes.end());
            }
            AND_WHEN("the subset is cleared") {
                subset.clear();

                THEN("it's no longer in the subset") {
                    CHECK(subset.size() == 0);
                    CHECK_FALSE(subset.contains(*r));
                }
            }
        }
        WHEN("the recipe is included with higher difficulty") {
            subset.include(r, r->difficulty + 1);

            THEN("it's harder to perform") {
                CHECK(subset.get_custom_difficulty(r) == r->difficulty + 1);
            }
            AND_WHEN("it's included again with default difficulty") {
                subset.include(r);

                THEN("it recovers its normal difficulty") {
                    CHECK(subset.get_custom_difficulty(r) == r->difficulty);
                }
            }
            AND_WHEN("it's included again with lower difficulty") {
                subset.include(r, r->difficulty - 1);

                THEN("it becomes easier to perform") {
                    CHECK(subset.get_custom_difficulty(r) == r->difficulty - 1);
                }
            }
        }
        WHEN("the recipe is included with lower difficulty") {
            subset.include(r, r->difficulty - 1);

            THEN("it's easier to perform") {
                CHECK(subset.get_custom_difficulty(r) == r->difficulty - 1);
            }
            AND_WHEN("it's included again with default difficulty") {
                subset.include(r);

                THEN("it's still easier to perform") {
                    CHECK(subset.get_custom_difficulty(r) == r->difficulty - 1);
                }
            }
            AND_WHEN("it's included again with higher difficulty") {
                subset.include(r, r->difficulty + 1);

                THEN("it's still easier to perform") {
                    CHECK(subset.get_custom_difficulty(r) == r->difficulty - 1);
                }
            }
        }
    }
}

TEST_CASE("available_recipes", "[recipes]") {
    clear_all_state();
    const recipe* r = &recipe_id("magazine_battery_light_mod").obj();
    avatar dummy;

    REQUIRE(dummy.get_skill_level(r->skill_used) == 0);
    REQUIRE_FALSE(dummy.knows_recipe(r));
    REQUIRE(r->skill_used);

    GIVEN("a recipe that can be automatically learned") {
        WHEN("the player has lower skill") {
            for (const std::pair<const skill_id, int>& skl : r->required_skills) {
                dummy.set_skill_level(skl.first, skl.second - 1);
            }

            THEN("he can't craft it") { CHECK_FALSE(dummy.knows_recipe(r)); }
        }
        WHEN("the player has just the skill that's required") {
            dummy.set_skill_level(r->skill_used, r->difficulty);
            for (const std::pair<const skill_id, int>& skl : r->required_skills) {
                dummy.set_skill_level(skl.first, skl.second);
            }

            THEN("he can craft it now!") {
                CHECK(dummy.knows_recipe(r));

                AND_WHEN("his skill rusts") {
                    dummy.set_skill_level(r->skill_used, 0);
                    for (const std::pair<const skill_id, int>& skl : r->required_skills) {
                        dummy.set_skill_level(skl.first, 0);
                    }

                    THEN("he still remembers how to craft it") { CHECK(dummy.knows_recipe(r)); }
                }
            }
        }
    }

    GIVEN("an appropriate book") {
        detached_ptr<item> det = item::spawn("manual_electronics");
        item& craftbook = *det;
        dummy.i_add(std::move(det));

        REQUIRE(craftbook.is_book());
        REQUIRE_FALSE(craftbook.type->book->recipes.empty());
        REQUIRE_FALSE(dummy.knows_recipe(r));

        WHEN("the player read it and has an appropriate skill") {
            dummy.do_read(&craftbook);
            dummy.set_skill_level(r->skill_used, 2);
            // Secondary skills are just set to be what the autolearn requires
            // but the primary is not
            for (const std::pair<const skill_id, int>& skl : r->required_skills) {
                dummy.set_skill_level(skl.first, skl.second);
            }

            AND_WHEN("he searches for the recipe in the book") {
                THEN("he finds it!") {
                    CHECK(dummy.get_recipes_from_books(dummy.crafting_inventory()).contains(*r));
                }
                THEN("it's easier in the book") {
                    CHECK(dummy.get_recipes_from_books(dummy.crafting_inventory())
                              .get_custom_difficulty(r)
                          == 2);
                }
                THEN("he still hasn't the recipe memorized") { CHECK_FALSE(dummy.knows_recipe(r)); }
            }
            AND_WHEN("he gets rid of the book") {
                craftbook.detach();

                THEN("he can't brew the recipe anymore") {
                    CHECK_FALSE(
                        dummy.get_recipes_from_books(dummy.crafting_inventory()).contains(*r));
                }
            }
        }
    }

    GIVEN("an eink pc with a sushi recipe") {
        const recipe* r2 = &recipe_id("sushi_rice").obj();
        detached_ptr<item> det = item::spawn("eink_tablet_pc");
        item& eink = *det;
        dummy.i_add(std::move(det));
        eink.set_var("EIPC_RECIPES", ",sushi_rice,");
        REQUIRE_FALSE(dummy.knows_recipe(r2));

        WHEN("the player holds it and has an appropriate skill") {
            dummy.set_skill_level(r2->skill_used, 2);

            AND_WHEN("he searches for the recipe in the tablet") {
                THEN("he finds it!") {
                    CHECK(dummy.get_recipes_from_books(dummy.crafting_inventory()).contains(*r2));
                }
                THEN("he still hasn't the recipe memorized") {
                    CHECK_FALSE(dummy.knows_recipe(r2));
                }
            }
            AND_WHEN("he gets rid of the tablet") {
                eink.detach();

                THEN("he can't make the recipe anymore") {
                    CHECK_FALSE(
                        dummy.get_recipes_from_books(dummy.crafting_inventory()).contains(*r2));
                }
            }
        }
    }
}

// This crashes subsequent testcases for some reason.
TEST_CASE("crafting_with_a_companion", "[.]") {
    clear_all_state();
    const recipe* r = &recipe_id("brew_mead").obj();
    avatar dummy;

    REQUIRE(dummy.get_skill_level(r->skill_used) == 0);
    REQUIRE_FALSE(dummy.knows_recipe(r));
    REQUIRE(r->skill_used);

    GIVEN("a companion who can help with crafting") {
        standard_npc who("helper");

        who.set_attitude(NPCATT_FOLLOW);
        who.spawn_at_sm(tripoint_abs_sm::zero());

        g->load_npcs();

        CHECK(!dummy.in_vehicle);
        dummy.setpos(who.bub_pos());
        const auto helpers(character_funcs::get_crafting_helpers(dummy));

        REQUIRE(std::find(helpers.begin(), helpers.end(), &who) != helpers.end());
        REQUIRE_FALSE(
            dummy.get_available_recipes(dummy.crafting_inventory(), &helpers).contains(*r));
        REQUIRE_FALSE(who.knows_recipe(r));

        WHEN("you have the required skill") {
            dummy.set_skill_level(r->skill_used, r->difficulty);

            AND_WHEN("he knows the recipe") {
                who.learn_recipe(r);

                THEN("he helps you") {
                    CHECK(dummy.get_available_recipes(dummy.crafting_inventory(), &helpers)
                              .contains(*r));
                }
            }
            AND_WHEN("he has the cookbook in his inventory") {
                detached_ptr<item> det = item::spawn("brewing_cookbook");
                item& cookbook = *det;
                who.i_add(std::move(det));

                REQUIRE(cookbook.is_book());
                REQUIRE_FALSE(cookbook.type->book->recipes.empty());

                THEN("he shows it to you") {
                    CHECK(dummy.get_available_recipes(dummy.crafting_inventory(), &helpers)
                              .contains(*r));
                }
            }
        }
    }
}

static void prep_craft(
    const recipe_id& rid, std::vector<detached_ptr<item>>& tools, bool expect_craftable) {
    clear_avatar();
    const tripoint_bub_ms test_origin(60, 60, 0);
    g->u.setpos(test_origin);
    g->u.wear_item(item::spawn("backpack"), false);
    for (detached_ptr<item>& gear : tools) { g->u.i_add(std::move(gear)); }

    const recipe& r = rid.obj();

    // Ensure adequate skill for all "required" skills
    for (const std::pair<const skill_id, int>& skl : r.required_skills) {
        g->u.set_skill_level(skl.first, skl.second);
    }
    // and just in case "used" skill difficulty is higher, set that too
    g->u.set_skill_level(r.skill_used, std::max(r.difficulty, g->u.get_skill_level(r.skill_used)));

    const inventory& crafting_inv = g->u.crafting_inventory();
    bool can_craft =
        r.deduped_requirements().can_make_with_inventory(crafting_inv, r.get_component_filter());
    REQUIRE(can_craft == expect_craftable);
}

static time_point midnight = calendar::turn_zero + 0_hours;
static time_point midday = calendar::turn_zero + 12_hours;

// This tries to actually run the whole craft activity, which is more thorough,
// but slow
static auto actually_test_craft(
    const recipe_id& rid, std::vector<detached_ptr<item>>& tools, int interrupt_after_turns)
    -> int {
    avatar& you = get_avatar();
    prep_craft(rid, tools, true);
    set_time(midday); // Ensure light for crafting
    const recipe& rec = rid.obj();
    REQUIRE(morale_crafting_speed_multiplier(you, rec) == 1.0);
    REQUIRE(lighting_crafting_speed_multiplier(you, rec) == 1.0);
    REQUIRE(!you.activity);

    // This really shouldn't be needed, but for some reason the tests fail for mingw builds without
    // it
    you.learn_recipe(&rec);
    REQUIRE(
        you.has_recipe(&rec, you.crafting_inventory(), character_funcs::get_crafting_helpers(you))
        != -1);

    you.make_craft(rid, 1);
    REQUIRE(you.activity);
    REQUIRE(you.activity->id() == activity_id("ACT_CRAFT"));
    int turns = 0;
    while (you.activity->id() == activity_id("ACT_CRAFT")) {
        ++turns;
        if (turns > interrupt_after_turns) {
            you.cancel_activity();
            break;
        }
        you.moves = 100;
        you.activity->do_turn(you);
    }
    return turns;
}

static void add_tool(std::vector<detached_ptr<item>>& tools, const char* type, int count = 1) {
    while (count--) { tools.push_back(item::spawn(type)); }
}

TEST_CASE("tools use charge to craft", "[crafting][charge]") {
    clear_all_state();
    std::vector<detached_ptr<item>> tools;

    GIVEN("recipe and required tools/materials") {
        recipe_id carver("carver_off");
        // Uses fabrication skill
        // Requires electronics 3
        // Difficulty 4
        // Learned from advanced_electronics or textbook_electronics

        // Tools needed:
        add_tool(tools, "screwdriver");
        add_tool(tools, "mold_plastic");

        // Materials needed
        add_tool(tools, "solder_wire", 10);
        add_tool(tools, "plastic_chunk", 6);
        add_tool(tools, "blade", 2);
        add_tool(tools, "cable", 5);
        add_tool(tools, "motor_tiny");
        add_tool(tools, "power_supply");
        add_tool(tools, "scrap");

        // Charges needed to craft:
        // - 10 charges of soldering iron
        // - 10 charges of surface heat

        WHEN("each tool has enough charges") {
            tools.push_back(item::spawn("hotplate", calendar::start_of_cataclysm, 20));
            tools.push_back(item::spawn("soldering_iron", calendar::start_of_cataclysm, 20));

            THEN("crafting succeeds, and uses charges from each tool") {
                int turns = actually_test_craft(recipe_id("carver_off"), tools, INT_MAX);
                CAPTURE(turns);
                CHECK(get_remaining_charges("hotplate") == 10);
                CHECK(get_remaining_charges("soldering_iron") == 10);
            }
        }

        WHEN("multiple tools have enough combined charges") {
            tools.emplace_back(item::spawn("hotplate", calendar::start_of_cataclysm, 5));
            tools.emplace_back(item::spawn("hotplate", calendar::start_of_cataclysm, 5));
            tools.emplace_back(item::spawn("soldering_iron", calendar::start_of_cataclysm, 5));
            tools.emplace_back(item::spawn("soldering_iron", calendar::start_of_cataclysm, 5));

            THEN("crafting succeeds, and uses charges from multiple tools") {
                actually_test_craft(recipe_id("carver_off"), tools, INT_MAX);
                CHECK(get_remaining_charges("hotplate") == 0);
                CHECK(get_remaining_charges("soldering_iron") == 0);
            }
        }

        WHEN("UPS-modded tools have enough charges") {
            detached_ptr<item> hotplate = item::spawn("hotplate", calendar::start_of_cataclysm, 0);
            hotplate->put_in(item::spawn("battery_ups"));
            tools.push_back(std::move(hotplate));
            detached_ptr<item> soldering_iron =
                item::spawn("soldering_iron", calendar::start_of_cataclysm, 0);
            soldering_iron->put_in(item::spawn("battery_ups"));
            tools.push_back(std::move(soldering_iron));
            tools.push_back(item::spawn("UPS_off", calendar::start_of_cataclysm, 500));

            THEN("crafting succeeds, and uses charges from the UPS") {
                actually_test_craft(recipe_id("carver_off"), tools, INT_MAX);
                CHECK(get_remaining_charges("hotplate") == 0);
                CHECK(get_remaining_charges("soldering_iron") == 0);
                CHECK(get_remaining_charges("UPS_off") == 480);
            }
        }

        WHEN("UPS-modded tools do not have enough charges") {
            detached_ptr<item> hotplate = item::spawn("hotplate", calendar::start_of_cataclysm, 0);
            hotplate->put_in(item::spawn("battery_ups"));
            tools.push_back(std::move(hotplate));
            detached_ptr<item> soldering_iron =
                item::spawn("soldering_iron", calendar::start_of_cataclysm, 0);
            soldering_iron->put_in(item::spawn("battery_ups"));
            tools.push_back(std::move(soldering_iron));
            tools.push_back(item::spawn("UPS_off", calendar::start_of_cataclysm, 10));

            THEN("crafting fails, and no charges are used") {
                prep_craft(recipe_id("carver_off"), tools, false);
                CHECK(get_remaining_charges("UPS_off") == 10);
            }
        }
    }
}

TEST_CASE("tool_use", "[crafting][tool]") {
    clear_all_state();
    SECTION("clean_water") {
        std::vector<detached_ptr<item>> tools;
        tools.push_back(item::spawn("hotplate", calendar::start_of_cataclysm, 20));
        detached_ptr<item> plastic_bottle = item::spawn("bottle_plastic");
        plastic_bottle->put_in(item::spawn("water", calendar::start_of_cataclysm, 2));
        tools.push_back(std::move(plastic_bottle));
        tools.push_back(item::spawn("pot"));

        // Can't actually test crafting here since crafting a liquid currently causes a ui prompt
        prep_craft(recipe_id("water_clean"), tools, true);
    }
    SECTION("clean_water_in_occupied_cooking_vessel") {
        std::vector<detached_ptr<item>> tools;
        tools.push_back(item::spawn("hotplate", calendar::start_of_cataclysm, 20));
        detached_ptr<item> plastic_bottle = item::spawn("bottle_plastic");
        plastic_bottle->put_in(item::spawn("water", calendar::start_of_cataclysm, 2));
        tools.push_back(std::move(plastic_bottle));
        detached_ptr<item> jar = item::spawn("jar_glass");
        // If it's not watertight the water will spill.
        REQUIRE(jar->is_watertight_container());
        jar->put_in(item::spawn("water", calendar::start_of_cataclysm, 2));
        tools.push_back(std::move(jar));

        prep_craft(recipe_id("water_clean"), tools, false);
    }
}

TEST_CASE("Component same as tool", "[crafting][tool]") {
    clear_all_state();
    SECTION("primitive_hammer with one rock") {
        std::vector<detached_ptr<item>> tools;
        tools.push_back(item::spawn("rock"));
        tools.push_back(item::spawn("2x4"));
        tools.push_back(item::spawn("thread", calendar::turn, 100));

        prep_craft(recipe_id("primitive_hammer"), tools, false);
    }
    SECTION("primitive_hammer with two rocks") {
        std::vector<detached_ptr<item>> tools;
        tools.push_back(item::spawn("rock"));
        tools.push_back(item::spawn("rock"));
        tools.push_back(item::spawn("2x4"));
        tools.push_back(item::spawn("thread", calendar::turn, 100));

        prep_craft(recipe_id("primitive_hammer"), tools, true);
    }
}

// Resume the first in progress craft found in the player's inventory
static auto resume_craft() -> int {
    avatar& you = get_avatar();
    std::vector<item*> crafts = you.items_with([](const item& itm) { return itm.is_craft(); });
    REQUIRE(crafts.size() == 1);
    item* craft = crafts.front();
    set_time(midday); // Ensure light for crafting
    REQUIRE(crafting_speed_multiplier(you, *craft, bench_location{bench_type::hands, you.abs_pos()})
            == 1.0);
    REQUIRE(!you.activity);
    avatar_funcs::use_item(you, *craft);
    REQUIRE(you.activity);
    REQUIRE(you.activity->id() == activity_id("ACT_CRAFT"));
    int turns = 0;
    while (you.activity->id() == activity_id("ACT_CRAFT")) {
        ++turns;
        you.moves = 100;
        you.activity->do_turn(you);
    }
    return turns;
}

static auto make_food_craft_with_components(
    const recipe& recipe_to_make, std::vector<detached_ptr<item>> components)
    -> detached_ptr<item> {
    auto craft = item::spawn(&recipe_to_make, 1, std::move(components), std::vector<item_comp>{});
    craft->set_tools_to_continue(true);
    craft->set_var("craft_tools_fully_prepaid", 1);
    return craft;
}

static auto make_food_craft(const recipe& recipe_to_make, const bool with_pine_nuts)
    -> detached_ptr<item> {
    auto components = std::vector<detached_ptr<item>>{};
    if (with_pine_nuts) {
        components.push_back(item::spawn("pine_nuts", calendar::turn, 1));
    } else {
        components.push_back(item::spawn("meat_smoked"));
    }
    return make_food_craft_with_components(recipe_to_make, std::move(components));
}

static auto make_woods_soup_components(const bool with_pine_nuts)
    -> std::vector<detached_ptr<item>> {
    auto components = std::vector<detached_ptr<item>>{};
    components.push_back(item::spawn("broth", calendar::turn, 2));
    components.push_back(item::spawn("meat_smoked", calendar::turn, 1));
    components.push_back(
        with_pine_nuts
            ? item::spawn("pine_nuts", calendar::turn, 2)
            : item::spawn("chili_pepper_roasted", calendar::turn, 2));
    return components;
}

static auto make_woods_soup_craft(const recipe& recipe_to_make, const bool with_pine_nuts)
    -> detached_ptr<item> {
    return make_food_craft_with_components(
        recipe_to_make, make_woods_soup_components(with_pine_nuts));
}

static auto expected_woods_soup_kcal(const Character& you, const bool with_pine_nuts) -> int {
    auto soup = item::spawn("soup_woods", calendar::turn, 2);
    soup->recipe_charges = 2;
    auto& components = soup->get_components();
    for (auto& component : make_woods_soup_components(with_pine_nuts)) {
        components.push_back(std::move(component));
    }
    return you.compute_effective_nutrients(*soup).kcal;
}

static auto has_component(const item& crafted, const itype_id& type) -> bool {
    const auto components = crafted.get_components().as_vector();
    return std::ranges::any_of(components, [&type](const item* component) {
        return component->typeId() == type;
    });
}

static auto finished_foods(Character& you, const itype_id& type) -> std::vector<item*> {
    return you.items_with([&type](const item& it) { return it.typeId() == type; });
}

static auto finished_sandwiches(Character& you) -> std::vector<item*> {
    return finished_foods(you, itype_id("sandwich_pb"));
}

static auto in_progress_crafts(Character& you) -> std::vector<item*> {
    return you.items_with([](const item& it) { return it.is_craft(); });
}

static auto assign_completed_craft_activity(
    Character& you, const recipe& recipe_to_make, item* target = nullptr) -> void {
    auto actor = std::make_unique<craft_activity_actor>(
        &recipe_to_make, 1, 10'000'000, you.abs_pos(), std::vector<comp_selection<item_comp>>{},
        std::vector<comp_selection<tool_comp>>{}, true, false);
    auto act = std::make_unique<player_activity>(std::move(actor));
    if (target != nullptr) { act->targets.emplace_back(*target); }
    you.assign_activity(std::move(act));
}

static auto finish_craft_activity(avatar& you) -> void {
    REQUIRE(you.activity->id() == activity_id("ACT_CRAFT"));
    you.set_moves(100);
    you.activity->do_turn(you);
    REQUIRE(you.activity->id() == activity_id::NULL_ID());
}

static auto resume_and_finish_craft(avatar& you, item& target) -> void {
    REQUIRE(iuse::craft(&you, &target, false, target.bub_pos()) == 0);
    REQUIRE(you.activity);
    finish_craft_activity(you);
}

TEST_CASE(
    "resuming in-progress food craft completes the activated craft",
    "[crafting][food]["
    "resume]") {
    clear_all_state();
    clear_map();
    clear_avatar();

    auto& you = get_avatar();
    auto& here = get_map();
    const auto& sandwich_recipe = recipe_id("sandwich_pb").obj();
    const auto& woods_soup_recipe = recipe_id("soup_woods").obj();
    you.learn_recipe(&sandwich_recipe);
    you.learn_recipe(&woods_soup_recipe);
    you.set_mutation(trait_DEBUG_HS);
    you.add_bionic(bio_digestion);

    SECTION("activated map woods soup craft is stored as the activity target") {
        const auto target_kcal = expected_woods_soup_kcal(you, true);
        const auto decoy_kcal = expected_woods_soup_kcal(you, false);
        REQUIRE(target_kcal > decoy_kcal);

        you.i_add(make_woods_soup_craft(woods_soup_recipe, false));
        here.add_item(you.bub_pos(), make_woods_soup_craft(woods_soup_recipe, true));
        auto& target_craft = here.i_at(you.bub_pos()).only_item();

        REQUIRE(iuse::craft(&you, &target_craft, false, target_craft.bub_pos()) == 0);

        REQUIRE(you.activity);
        REQUIRE(you.activity->id() == activity_id("ACT_CRAFT"));
        REQUIRE(!you.activity->targets.empty());
        CHECK(&*you.activity->targets.front() == &target_craft);
        CHECK(has_component(target_craft, itype_id("pine_nuts")));
        CHECK(!has_component(target_craft, itype_id("chili_pepper_roasted")));
    }

    SECTION("activated map craft completes over an inventory craft with the same recipe") {
        you.i_add(make_food_craft(sandwich_recipe, false));
        here.add_item(you.bub_pos(), make_food_craft(sandwich_recipe, true));
        auto& target_craft = here.i_at(you.bub_pos()).only_item();
        target_craft.set_counter(10'000'000);

        resume_and_finish_craft(you, target_craft);

        const auto sandwiches = finished_sandwiches(you);
        REQUIRE(sandwiches.size() == 1);
        CHECK(has_component(*sandwiches.front(), itype_id("pine_nuts")));
        CHECK(!has_component(*sandwiches.front(), itype_id("meat_smoked")));
        CHECK(you.compute_effective_nutrients(*sandwiches.front()).kcal == 76);
        CHECK(in_progress_crafts(you).size() == 1);
        CHECK(here.i_at(you.bub_pos()).empty());
    }

    SECTION("activated later inventory craft wins over an earlier same-recipe inventory craft") {
        you.i_add(make_food_craft(sandwich_recipe, false));
        auto& target_craft = you.i_add(make_food_craft(sandwich_recipe, true));
        target_craft.set_counter(10'000'000);

        resume_and_finish_craft(you, target_craft);

        const auto sandwiches = finished_sandwiches(you);
        REQUIRE(sandwiches.size() == 1);
        CHECK(has_component(*sandwiches.front(), itype_id("pine_nuts")));
        CHECK(!has_component(*sandwiches.front(), itype_id("meat_smoked")));
        CHECK(you.compute_effective_nutrients(*sandwiches.front()).kcal == 76);
        CHECK(in_progress_crafts(you).size() == 1);
    }
}

TEST_CASE("craft activity completes the targeted in-progress craft", "[crafting][food]") {
    clear_all_state();
    clear_map();
    clear_avatar();

    auto& you = get_avatar();
    auto& here = get_map();
    const auto& sandwich_recipe = recipe_id("sandwich_pb").obj();

    SECTION("targeted map craft wins over inventory craft with the same recipe") {
        you.i_add(make_food_craft(sandwich_recipe, false));
        here.add_item(you.bub_pos(), make_food_craft(sandwich_recipe, true));
        auto& target_craft = here.i_at(you.bub_pos()).only_item();
        target_craft.set_counter(10'000'000);

        assign_completed_craft_activity(you, sandwich_recipe, &target_craft);
        finish_craft_activity(you);

        const auto sandwiches = finished_sandwiches(you);
        REQUIRE(sandwiches.size() == 1);
        CHECK(has_component(*sandwiches.front(), itype_id("pine_nuts")));
        CHECK(!has_component(*sandwiches.front(), itype_id("meat_smoked")));
        CHECK(you.compute_effective_nutrients(*sandwiches.front()).kcal == 51);
        CHECK(in_progress_crafts(you).size() == 1);
        CHECK(here.i_at(you.bub_pos()).empty());
    }

    SECTION("targeted inventory craft is preserved when a map craft has the same recipe") {
        auto& target_craft = you.i_add(make_food_craft(sandwich_recipe, false));
        target_craft.set_counter(10'000'000);
        here.add_item(you.bub_pos(), make_food_craft(sandwich_recipe, true));

        assign_completed_craft_activity(you, sandwich_recipe, &target_craft);
        finish_craft_activity(you);

        const auto sandwiches = finished_sandwiches(you);
        REQUIRE(sandwiches.size() == 1);
        CHECK(has_component(*sandwiches.front(), itype_id("meat_smoked")));
        CHECK(!has_component(*sandwiches.front(), itype_id("pine_nuts")));
        CHECK(you.compute_effective_nutrients(*sandwiches.front()).kcal == 101);
        CHECK(in_progress_crafts(you).empty());
        REQUIRE(here.i_at(you.bub_pos()).size() == 1);
        CHECK(here.i_at(you.bub_pos()).only_item().is_craft());
    }

    SECTION("missing target falls back to an available matching craft") {
        auto& fallback_craft = you.i_add(make_food_craft(sandwich_recipe, true));
        fallback_craft.set_counter(10'000'000);

        assign_completed_craft_activity(you, sandwich_recipe);
        finish_craft_activity(you);

        const auto sandwiches = finished_sandwiches(you);
        REQUIRE(sandwiches.size() == 1);
        CHECK(has_component(*sandwiches.front(), itype_id("pine_nuts")));
        CHECK(you.compute_effective_nutrients(*sandwiches.front()).kcal == 51);
        CHECK(in_progress_crafts(you).empty());
    }
}

static void verify_inventory(
    const std::vector<std::string>& has, const std::vector<std::string>& hasnt) {
    std::ostringstream os;
    os << "Inventory:\n";
    for (const item* i : g->u.inv_dump()) {
        os << "  " << i->typeId().str() << " (" << i->charges << ")\n";
    }
    os << "Wielded:\n" << g->u.primary_weapon().tname() << "\n";
    INFO(os.str());
    for (const std::string& i : has) {
        INFO("expecting " << i);
        const bool has_item =
            player_has_item_of_type(i) || g->u.primary_weapon().type->get_id() == itype_id(i);
        REQUIRE(has_item);
    }
    for (const std::string& i : hasnt) {
        INFO("not expecting " << i);
        const bool hasnt_item =
            !player_has_item_of_type(i) && !(g->u.primary_weapon().type->get_id() == itype_id(i));
        REQUIRE(hasnt_item);
    }
}

TEST_CASE("total crafting time with or without interruption", "[crafting][time][resume]") {
    clear_all_state();
    GIVEN("a recipe and all the required tools and materials to craft it") {
        recipe_id test_recipe("crude_picklock");
        int expected_time_taken = test_recipe->batch_time(1, 1, 0);
        int expected_turns_taken = divide_round_up(expected_time_taken, 100);

        std::vector<detached_ptr<item>> tools;
        tools.push_back(item::spawn("hammer"));

        // Will interrupt after 2 turns, so craft needs to take at least that long
        REQUIRE(expected_turns_taken > 2);
        int actual_turns_taken;

        WHEN("crafting begins, and continues until the craft is completed") {
            tools.push_back(item::spawn("scrap", calendar::start_of_cataclysm, 1));
            actual_turns_taken = actually_test_craft(test_recipe, tools, INT_MAX);

            THEN("it should take the expected number of turns") {
                CHECK(actual_turns_taken == expected_turns_taken);

                AND_THEN("the finished item should be in the inventory") {
                    verify_inventory({"crude_picklock"}, {"scrap"});
                }
            }
        }

        WHEN("crafting begins, but is interrupted after 2 turns") {
            tools.push_back(item::spawn("scrap", calendar::start_of_cataclysm, 1));
            actual_turns_taken = actually_test_craft(test_recipe, tools, 2);
            REQUIRE(actual_turns_taken == 3);

            THEN("the in-progress craft should be in the inventory") {
                verify_inventory({"craft"}, {"crude_picklock"});

                AND_WHEN("crafting resumes until the craft is finished") {
                    actual_turns_taken = resume_craft();

                    THEN("it should take the remaining number of turns") {
                        CHECK(actual_turns_taken == expected_turns_taken - 2);

                        AND_THEN("the finished item should be in the inventory") {
                            verify_inventory({"crude_picklock"}, {"craft"});
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("debug hammerspace", "[crafting]") {
    clear_all_state();
    static const auto test_recipe = recipe_id("nodachi");

    GIVEN("A character with debug hammerspace trait") {
        avatar dummy;
        dummy.toggle_trait(trait_DEBUG_HS);
        // TODO: Shouldn't be needed!
        dummy.set_body();
        // TODO: Debug vision should handle this part
        dummy.toggle_trait(trait_DEBUG_STORAGE);
        dummy.i_add(item::spawn(itype_id("atomic_lamp")));
        REQUIRE(character_funcs::can_see_fine_details(dummy));

        WHEN("The character tries to craft a no-dachi") {
            craft_command command(&*test_recipe, 1, false, &dummy);
            item* craft_item = dummy.start_craft(command, dummy.bub_pos());

            THEN("The craft item is created") {
                REQUIRE((craft_item && !craft_item->is_null()));
                AND_WHEN(
                    "The character spends a second performing the activity set when starting "
                    "the craft") {
                    dummy.set_moves(100);
                    dummy.activity->do_turn(dummy);
                    THEN("The activity isn't finished yet") { CHECK(!dummy.activity->is_null()); }
                }
            }
        }
    }
}

TEST_CASE("craft catch-up uses activity progress scale", "[crafting][speed]") {
    clear_all_state();
    const auto global_scale = override_option("TIME_ACTION_SCALE", "50");
    const auto activity_scale = override_option("ACTIVITY_PROGRESS_SCALE", "50");
    static const auto test_recipe = recipe_id("nodachi");

    auto& dummy = get_avatar();
    clear_avatar();
    set_time(midday);
    dummy.set_mutation(trait_DEBUG_HS);
    dummy.set_body();
    dummy.set_mutation(trait_DEBUG_STORAGE);
    dummy.i_add(item::spawn(itype_id("atomic_lamp")));
    REQUIRE(character_funcs::can_see_fine_details(dummy));

    const auto& recipe = *test_recipe;
    auto command = craft_command(&recipe, 1, false, &dummy);
    auto* craft_item = dummy.start_craft(command, dummy.bub_pos());

    REQUIRE(craft_item);
    REQUIRE(dummy.activity);
    REQUIRE(dummy.activity->id() == activity_id("ACT_CRAFT"));
    REQUIRE(craft_item->get_counter() == 0);

    const auto elapsed_turns = 10;
    calendar::turn += time_duration::from_turns(elapsed_turns);
    dummy.activity->init_all_moves(dummy);

    const auto base_total_moves = std::max(1, recipe.batch_time(1, 1.0f, 0));
    const auto expected_progress = elapsed_turns * 25.0 / base_total_moves * 10'000'000.0;
    const auto expected_counter = std::min(static_cast<int>(expected_progress), 10'000'000);
    CHECK(craft_item->get_counter() == expected_counter);
}

TEST_CASE("craft progress uses activity scale", "[crafting][speed]") {
    clear_all_state();
    const auto global_scale = override_option("TIME_ACTION_SCALE", "50");
    const auto player_scale = override_option("PLAYER_ACTION_SCALE", "50");
    const auto activity_scale = override_option("ACTIVITY_PROGRESS_SCALE", "100");
    static const auto test_recipe = recipe_id("nodachi");

    auto& dummy = get_avatar();
    clear_avatar();
    set_time(midday);
    dummy.set_mutation(trait_DEBUG_HS);
    dummy.set_body();
    dummy.set_mutation(trait_DEBUG_STORAGE);
    dummy.i_add(item::spawn(itype_id("atomic_lamp")));
    REQUIRE(character_funcs::can_see_fine_details(dummy));

    const auto& recipe = *test_recipe;
    auto command = craft_command(&recipe, 1, false, &dummy);
    auto* craft_item = dummy.start_craft(command, dummy.bub_pos());

    REQUIRE(craft_item);
    REQUIRE(dummy.activity);
    REQUIRE(dummy.activity->id() == activity_id("ACT_CRAFT"));
    REQUIRE(craft_item->get_counter() == 0);

    dummy.set_moves(25);
    dummy.activity->do_turn(dummy);

    const auto base_total_moves = std::max(1, recipe.batch_time(1, 1.0f, 0));
    const auto expected_progress = 50.0 / base_total_moves * 10'000'000.0;
    const auto expected_counter =
        std::min(static_cast<int>(std::round(expected_progress)), 10'000'000);
    CHECK(craft_item->get_counter() == expected_counter);
    CHECK(dummy.get_moves() == 0);
}

TEST_CASE("oven electric grid", "[crafting][overmap][grids][slow]") {
    clear_all_state();
    map& m = get_map();
    avatar& u = get_avatar();
    constexpr tripoint_bub_ms start_pos = tripoint_bub_ms(60, 60, 0);
    const tripoint_abs_ms start_pos_abs(map_local_to_abs(m, start_pos));
    u.setpos(start_pos);
    clear_avatar();
    GIVEN("player is near an oven on an electric grid with a battery on it") {
        // TODO: clear_grids()
        auto om = ACTIVE_OVERMAP_BUFFER.get_om_global(u.abs_omt_pos());
        om.om->set_electric_grid_connections(om.local, {});

        m.furn_set(start_pos + point(10, 0), furn_str_id("f_battery"));
        m.furn_set(start_pos + point_east, furn_str_id("f_oven"));

        distribution_grid_tracker& grid_tracker = get_distribution_grid_tracker();
        distribution_grid& grid = grid_tracker.grid_at(start_pos_abs + point(10, 0));
        REQUIRE(!grid.empty());
        // We need the grid to be the same for both the oven and the battery
        REQUIRE(&grid == &grid_tracker.grid_at(start_pos_abs + point_east));
        WHEN("the grid is charged with 10 units of power") {
            grid.mod_resource(10);
            REQUIRE(grid.get_resource() == 10);
            AND_WHEN("crafting inventory is built") {
                u.invalidate_crafting_inventory();
                const inventory& crafting_inv = u.crafting_inventory();
                THEN("it contains an oven item with 10 charges") {
                    REQUIRE(crafting_inv.has_charges(itype_id("fake_oven"), 10));
                }
            }

            // Massive ladder of when/then
            // Any way to clean it up without re-running the slow test for every check?
            AND_WHEN("the player is near a pot and a chunk of meat") {
                u.invalidate_crafting_inventory();
                m.add_item(u.bub_pos(), item::spawn("pot"));
                m.add_item(u.bub_pos(), item::spawn("meat"));
                THEN("cooked meat can be crafted") {
                    const recipe& r = *recipe_id("meat_cooked");
                    const inventory& crafting_inv = u.crafting_inventory();
                    const deduped_requirement_data& ddrd = r.deduped_requirements();
                    bool can_craft =
                        ddrd.can_make_with_inventory(crafting_inv, r.get_component_filter());
                    REQUIRE(can_craft);
                    AND_THEN("there is only one possible tool/component selection") {
                        const auto filter = r.get_component_filter();
                        const auto tool_options = ddrd.feasible_alternatives(
                            u.crafting_inventory(), filter, 1, cost_adjustment::start_only);
                        REQUIRE(tool_options.size() == 1u);
                        AND_WHEN("the player crafts cooked meat") {
                            u.make_craft(r.ident(), 1);
                            REQUIRE(u.activity->id() == activity_id("ACT_CRAFT"));
                            // TODO: Nice way to finish a craft job
                            for (size_t i = 0; i < 10000; i++) {
                                u.set_moves(100000);
                                u.activity->do_turn(u);
                                if (u.activity->id() == activity_id::NULL_ID()) { break; }
                            }
                            REQUIRE(u.activity->id() == activity_id::NULL_ID());
                            THEN("the crafting inventory now contains cooked meat") {
                                u.invalidate_crafting_inventory();
                                // TODO: Reinstate the below check. Prior to isolation improvements
                                // it would pass when run as part of the full suite but fail alone
                                // CHECK( u.crafting_inventory().has_amount( itype_id( "meat_cooked"
                                // ), 1 ) );
                                AND_THEN("the grid contains less than 10 power") {
                                    CHECK(grid.get_resource() < 10);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("tool selection ui", "[crafting][ui]") {
    clear_all_state();
    npc dummy;

    std::vector<tool_comp> tools;
    comp_selection<tool_comp> expected_result;

    inventory map_inv;

    GIVEN("One compatible tool in map inventory") {
        tool_comp tool_component(itype_id("test_soldering_iron"), 10);
        tools = {tool_component};
        map_inv.add_item(
            *item::spawn_temporary(tool_component.type, calendar::start_of_cataclysm, 100), false);

        comp_selection<tool_comp> result = crafting::select_tool_component(
            tools, 1, map_inv, &dummy, false, DEFAULT_HOTKEYS, cost_adjustment::none);

        THEN("That tool is selected and is from map") {
            REQUIRE(map_inv.size() == 1);
            CAPTURE(map_inv.find_item(0).display_name());
            CHECK(result.comp.type == tool_component.type);
            CHECK(result.use_from == usage_from::map);
        }
    }

    GIVEN("Two compatible tools in map inventory, one free and one costly") {
        tool_comp costly(itype_id("test_soldering_iron"), 10);
        tool_comp free(itype_id("test_screwdriver"), -1);
        tools = {costly, free};
        map_inv.add_item(*item::spawn_temporary(costly.type), false);
        map_inv.add_item(*item::spawn_temporary(free.type), false);

        comp_selection<tool_comp> result = crafting::select_tool_component(
            tools, 1, map_inv, &dummy, false, DEFAULT_HOTKEYS, cost_adjustment::none);

        THEN("Use from is set to none") { CHECK(result.use_from == usage_from::none); }
    }

    GIVEN("Two compatible tools in map inventory, one with enough charges for entire craft and one "
          "with half") {
        tool_comp too_little(itype_id("test_soldering_iron"), 200);
        tool_comp enough(itype_id("test_battery_tool"), 100);
        tools = {too_little, enough};
        map_inv.add_item(
            *item::spawn_temporary(too_little.type, calendar::start_of_cataclysm, 100), false);
        map_inv.add_item(
            *item::spawn_temporary(enough.type, calendar::start_of_cataclysm, 100), false);

        comp_selection<tool_comp> result = crafting::select_tool_component(
            tools, 1, map_inv, &dummy, false, DEFAULT_HOTKEYS, cost_adjustment::none);

        THEN("The tool with enough charges is selected") { CHECK(result.comp.type == enough.type); }
    }
}

namespace {

struct vehicle_craft_fixture_options {
    vpart_id work_part;
    bool install_battery = false;
    bool install_freezer = false;
};

struct vehicle_craft_fixture {
    avatar* you = nullptr;
    map* here = nullptr;
    vehicle* veh = nullptr;
    int work_part = -1;
    int freezer_part = -1;
    tripoint_bub_ms vehicle_pos = tripoint_bub_ms::zero();
    tripoint_bub_ms stand_pos = tripoint_bub_ms::zero();
};

auto old_world_craft_turn() -> time_point {
    return calendar::start_of_cataclysm + 19_days + 12_hours;
}

auto setup_vehicle_rot_test_at(const time_point turn) -> void {
    clear_all_state();
    calendar::turn = turn;
    get_weather().temperature = 18_c;
    get_weather().clear_temp_cache();
    clear_avatar();
}

auto install_part_on_frame(vehicle& veh, const tripoint_mnt_veh& mount, const vpart_id& part)
    -> int {
    REQUIRE(veh.install_part(mount, vpart_id("frame_vertical"), true) >= 0);
    const auto part_index = veh.install_part(mount, part, true);
    REQUIRE(part_index >= 0);
    return part_index;
}

auto make_vehicle_craft_fixture(const vehicle_craft_fixture_options& opts)
    -> vehicle_craft_fixture {
    auto& you = get_avatar();
    auto& here = get_map();
    const auto vehicle_pos = tripoint_bub_ms(60, 60, 0);
    auto* veh = here.add_vehicle(vproto_id("none"), vehicle_pos, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);

    const auto work_part = install_part_on_frame(*veh, tripoint_mnt_veh::zero(), opts.work_part);
    auto freezer_part = -1;
    if (opts.install_battery) {
        static_cast<void>(
            install_part_on_frame(*veh, tripoint_mnt_veh(1, 0, 0), vpart_id("storage_battery")));
        veh->charge_battery(5000);
    }
    if (opts.install_freezer) {
        freezer_part =
            install_part_on_frame(*veh, tripoint_mnt_veh(-1, 0, 0), vpart_id("minifreezer"));
        veh->part(freezer_part).enabled = true;
    }

    here.add_vehicle_to_cache(veh);
    here.build_map_cache(vehicle_pos.z(), true);
    REQUIRE(here.veh_at(vehicle_pos));

    const auto stand_pos = vehicle_pos + tripoint(0, 1, 0);
    you.setpos(stand_pos);
    REQUIRE_FALSE(here.veh_at(stand_pos));

    return vehicle_craft_fixture{
        .you = &you,
        .here = &here,
        .veh = veh,
        .work_part = work_part,
        .freezer_part = freezer_part,
        .vehicle_pos = vehicle_pos,
        .stand_pos = stand_pos,
    };
}

auto add_fresh_meat_to_part(vehicle_craft_fixture& fixture, const int part) -> void {
    auto meat = item::spawn("meat");
    REQUIRE(meat->goes_bad());
    INFO("spawned meat bday_turn="
         << to_turn<int>(meat->birthday()) << " now=" << to_turn<int>(calendar::turn));
    REQUIRE_FALSE(fixture.veh->add_item(part, std::move(meat)));
}

auto add_fresh_meat_to_work_part(vehicle_craft_fixture& fixture) -> void {
    add_fresh_meat_to_part(fixture, fixture.work_part);
}

auto add_inventory_cooking_tools(avatar& you) -> void {
    you.i_add(item::spawn("hotplate", calendar::turn, 20));
    you.i_add(item::spawn("pot", calendar::turn));
}

auto keep_meat_frozen_then_move_to_work_part(vehicle_craft_fixture& fixture) -> void {
    REQUIRE(fixture.freezer_part >= 0);
    calendar::turn += 19_days;

    auto frozen_items = fixture.veh->get_items(fixture.freezer_part);
    REQUIRE(frozen_items.size() == 1);
    auto& frozen = frozen_items.only_item();
    INFO("POST-FREEZE meat bday_turn="
         << to_turn<int>(frozen.birthday()) << " relative_rot=" << frozen.get_relative_rot()
         << " rot_turns=" << to_turns<int>(frozen.get_rot())
         << " now=" << to_turn<int>(calendar::turn));
    REQUIRE(frozen.get_rot() == 0_turns);
    REQUIRE(frozen.attempt_detach([&fixture](detached_ptr<item>&& it) {
        return fixture.veh->add_item(fixture.work_part, std::move(it));
    }));

    REQUIRE(fixture.veh->get_items(fixture.freezer_part).empty());
    REQUIRE(fixture.veh->get_items(fixture.work_part).size() == 1);
}

auto find_cooked_meat_result(const vehicle_craft_fixture& fixture) -> item* {
    auto* result = static_cast<item*>(nullptr);
    fixture.you->visit_items([&result](item* it) {
        if (it->typeId() == itype_id("meat_cooked")) {
            result = it;
            return VisitResponse::ABORT;
        }
        return VisitResponse::NEXT;
    });

    for (const auto& p : {fixture.vehicle_pos, fixture.stand_pos}) {
        if (result != nullptr) { break; }
        for (auto* it : fixture.here->i_at(p)) {
            if (it->typeId() == itype_id("meat_cooked")) {
                result = it;
                break;
            }
        }
    }
    if (result == nullptr) {
        for (auto* it : fixture.veh->get_items(fixture.work_part)) {
            if (it->typeId() == itype_id("meat_cooked")) {
                result = it;
                break;
            }
        }
    }
    return result;
}

auto craft_cooked_meat_at_vehicle(const vehicle_craft_fixture& fixture) -> item* {
    auto& you = *fixture.you;
    const auto rid = recipe_id("meat_cooked");
    const auto& rec = rid.obj();
    you.set_skill_level(rec.skill_used, std::max(rec.difficulty, 2));
    you.learn_recipe(&rec);
    set_time(calendar::turn);

    you.invalidate_crafting_inventory();
    REQUIRE(you.crafting_inventory().has_components(itype_id("meat"), 1));

    you.make_craft(rid, 1, fixture.vehicle_pos);
    REQUIRE(you.activity);
    auto guard = 0;
    while (you.activity && you.activity->id() == activity_id("ACT_CRAFT")) {
        you.moves = 100;
        you.activity->do_turn(you);
        guard += 1;
        REQUIRE(guard <= 100000);
    }

    auto* result = find_cooked_meat_result(fixture);
    REQUIRE(result != nullptr);
    return result;
}

auto check_cooked_meat_is_fresh(item& result) -> void {
    INFO("result relative_rot = " << result.get_relative_rot());
    INFO("result rot turns = " << to_turns<int>(result.get_rot()));
    CHECK_FALSE(result.rotten());
    CHECK(result.get_relative_rot() < 0.5);
}

} // namespace

// REPRO for issue #9254: cooking in a vehicle kitchen with a fresh vehicle-stored
// component should NOT produce a rotten result.
TEST_CASE("vehicle kitchen craft preserves fresh component rot", "[crafting][rot]") {
    setup_vehicle_rot_test_at(old_world_craft_turn());
    auto fixture = make_vehicle_craft_fixture({
        .work_part = vpart_id("kitchen_unit"),
        .install_battery = true,
    });
    add_fresh_meat_to_work_part(fixture);

    auto& result = *craft_cooked_meat_at_vehicle(fixture);

    check_cooked_meat_is_fresh(result);
}

// AUTOCLAVE variant of the BN9254 test above: the autoclave part is
// CARGO+AUTOCLAVE on one tile, so any phantom from map::use_charges precedes the
// real component. Cooking tools come from inventory so the vehicle has no battery.
TEST_CASE("vehicle autoclave craft preserves fresh component rot", "[crafting][rot]") {
    setup_vehicle_rot_test_at(old_world_craft_turn());
    auto fixture = make_vehicle_craft_fixture({
        .work_part = vpart_id("autoclave"),
    });
    add_fresh_meat_to_work_part(fixture);
    add_inventory_cooking_tools(*fixture.you);

    auto& result = *craft_cooked_meat_at_vehicle(fixture);

    check_cooked_meat_is_fresh(result);
}

// REPRO for issue #9440: cooking with a frozen ingredient kept fresh for 19 days
// in a powered vehicle freezer near a kitchen should NOT produce a rotten result.
TEST_CASE("vehicle kitchen craft preserves frozen component rot", "[crafting][rot]") {
    setup_vehicle_rot_test_at(calendar::start_of_cataclysm + 12_hours);
    auto fixture = make_vehicle_craft_fixture({
        .work_part = vpart_id("kitchen_unit"),
        .install_battery = true,
        .install_freezer = true,
    });
    add_fresh_meat_to_part(fixture, fixture.freezer_part);
    keep_meat_frozen_then_move_to_work_part(fixture);

    auto& result = *craft_cooked_meat_at_vehicle(fixture);

    check_cooked_meat_is_fresh(result);
}

#if defined( TILES )
TEST_CASE("ui2 craft deferred cancel and session reset", "[crafting][ui]") {
    clear_all_state();
    ui2::reset_session();

    std::vector<detached_ptr<item>> tools;
    tools.push_back(item::spawn("rock"));
    tools.push_back(item::spawn("rock"));
    tools.push_back(item::spawn("2x4"));
    tools.push_back(item::spawn("thread", calendar::turn, 100));

    const recipe_id rid("primitive_hammer");
    prep_craft(rid, tools, true);
    set_time(midday);
    avatar& you = get_avatar();
    you.learn_recipe(&rid.obj());

    you.make_craft(rid, 1);
    REQUIRE(you.activity);
    REQUIRE(you.activity->id() == activity_id("ACT_CRAFT"));

    CHECK_FALSE(ui2::craft::has_deferred_action());
    CHECK_FALSE(ui2::craft::take_deferred_cancel());

    ui2::craft::request_cancel();
    CHECK(ui2::craft::has_deferred_action());
    CHECK(ui2::craft::take_deferred_cancel());
    CHECK_FALSE(ui2::craft::has_deferred_action());
    CHECK_FALSE(you.activity);

    ui2::craft::request_cancel();
    REQUIRE(ui2::craft::has_deferred_action());
    ui2::reset_session();
    CHECK_FALSE(ui2::craft::has_deferred_action());
    CHECK_FALSE(ui2::craft::take_deferred_cancel());
}

namespace {

/// Shared fixture for the UI2 craft panel keyboard tests: one learned,
/// craftable recipe (primitive_hammer) with deterministic tools/materials.
void make_ui2_craft_fixture( std::vector<detached_ptr<item>> &tools )
{
    clear_all_state();
    ui2::reset_session();
    tools.push_back( item::spawn( "rock" ) );
    tools.push_back( item::spawn( "rock" ) );
    tools.push_back( item::spawn( "2x4" ) );
    tools.push_back( item::spawn( "thread", calendar::turn, 100 ) );
    const recipe_id rid( "primitive_hammer" );
    prep_craft( rid, tools, true );
    set_time( midday );
    get_avatar().learn_recipe( &rid.obj() );
}

auto select_ui2_craftable_recipe() -> bool
{
    for( int step = 0; step < ui2::craft::visible_row_count(); ++step ) {
        const ui2::craft::keybar_context context = ui2::craft::keybar_context_now();
        if( context.has_selection && context.can_start ) {
            return true;
        }
        if( !ui2::craft::handle_key( SDLK_DOWN, false, false ) ) {
            return false;
        }
    }
    return false;
}

/// Throwaway ImGui context for tests that draw the real craft panel and click
/// the real widgets. Same fixture contract as aim_snapshot_test's context.
struct craft_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    craft_imgui_test_context() {
        if( context == nullptr ) {
            return;
        }
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        int atlas_width = 0;
        int atlas_height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &atlas_width, &atlas_height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~craft_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    craft_imgui_test_context( const craft_imgui_test_context & ) = delete;
    auto operator=( const craft_imgui_test_context & ) -> craft_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

/// Real SDL window + software renderer + cata_imgui backend for tests that
/// drive cata_imgui::process_event end to end. The destructor tears the backend
/// down and restores CBN_IMGUI before the SDL objects disappear, so a failed
/// assertion cannot leak an initialized overlay into later test cases.
struct cata_imgui_runtime_fixture {
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    std::string saved_env;
    bool had_env = false;
    bool init_attempted = false;
    bool valid_ = false;

    cata_imgui_runtime_fixture() {
        const char *old_env = SDL_getenv( "CBN_IMGUI" );
        had_env = old_env != nullptr;
        saved_env = had_env ? old_env : "";
        SDL_setenv_unsafe( "CBN_IMGUI", "1", 1 );
        cata_imgui::reset_prototype_explicit_for_test();
        window = SDL_CreateWindow( "cata_imgui_event_test", 800, 600, SDL_WINDOW_HIDDEN );
        if( window != nullptr ) {
            renderer = SDL_CreateRenderer( window, "software" );
        }
        if( renderer != nullptr ) {
            init_attempted = true;
            cata_imgui::init( window, renderer );
            valid_ = cata_imgui::initialized();
        }
    }

    ~cata_imgui_runtime_fixture() {
        if( init_attempted && cata_imgui::initialized() ) {
            ui2::shell::close_all();
            ui2::shell::reset_session();
            cata_imgui::shutdown();
        }
        if( had_env ) {
            SDL_setenv_unsafe( "CBN_IMGUI", saved_env.c_str(), 1 );
        } else {
            SDL_unsetenv_unsafe( "CBN_IMGUI" );
        }
        if( renderer != nullptr ) {
            SDL_DestroyRenderer( renderer );
        }
        if( window != nullptr ) {
            SDL_DestroyWindow( window );
        }
    }

    cata_imgui_runtime_fixture( const cata_imgui_runtime_fixture & ) = delete;
    auto operator=( const cata_imgui_runtime_fixture & ) -> cata_imgui_runtime_fixture & = delete;

    auto valid() const -> bool {
        return valid_ && window != nullptr && renderer != nullptr;
    }
};

SDL_Event make_key_event( SDL_Window *window, Uint32 type, SDL_Keycode key,
                          SDL_Scancode scancode, bool repeat = false )
{
    SDL_Event event{};
    event.type = type;
    event.key.windowID = SDL_GetWindowID( window );
    event.key.key = key;
    event.key.scancode = scancode;
    event.key.repeat = repeat;
    event.key.mod = SDL_KMOD_NONE;
    return event;
}

/// Flush queued ImGui input events without drawing a panel frame, then return
/// the internal key state for `im_key`.
auto imgui_key_down( ImGuiKey im_key, SDL_Window *window ) -> bool
{
    ImGuiIO &io = ImGui::GetIO();
    int w = 0;
    int h = 0;
    SDL_GetWindowSize( window, &w, &h );
    io.DisplaySize = ImVec2( static_cast<float>( std::max( w, 1 ) ),
                             static_cast<float>( std::max( h, 1 ) ) );
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    const bool down = ImGui::IsKeyDown( im_key );
    ImGui::EndFrame();
    return down;
}

} // namespace

TEST_CASE( "ui2 craft key bar and dispatch share one predicate", "[craft][ui]" )
{
    namespace c = ui2::craft;

    c::keybar_context idle;
    idle.has_rows = true;
    idle.has_selection = true;
    idle.can_start = true;
    idle.focus = c::focus_slot::list;
    idle.batch = 1;

    c::keybar_context no_selection = idle;
    no_selection.has_selection = false;
    no_selection.can_start = false;

    c::keybar_context crafting = idle;
    crafting.is_crafting = true;

    c::keybar_context help_open = idle;
    help_open.help_open = true;

    c::keybar_context confirm_open = idle;
    confirm_open.confirm_open = true;

    c::keybar_context search_focused = idle;
    search_focused.text_input_focused = true;
    search_focused.search_focused = true;
    search_focused.focus = c::focus_slot::search;

    c::keybar_context batch_focused = idle;
    batch_focused.text_input_focused = true;
    batch_focused.focus = c::focus_slot::batch;
    batch_focused.batch = 7;

    c::keybar_context checkbox_focused = idle;
    checkbox_focused.focus = c::focus_slot::only_craftable;

    const c::keybar_context contexts[] = {
        idle, no_selection, crafting, help_open, confirm_open,
        search_focused, batch_focused, checkbox_focused,
    };

    for( const c::keybar_context &context : contexts ) {
        const std::vector<c::key_entry> shown = c::keybar_entries( context );
        const std::string text = c::keybar_text( context );
        int last_group = -1;
        for( const c::key_entry &entry : shown ) {
            // Every advertised key is handled by the same predicate...
            CHECK( c::key_handles( entry.id, context ) );
            // ...and maps to a concrete effect, never `none`.
            CHECK( c::key_dispatch_effect( entry.id, context ) != c::key_effect::none );
            if( entry.sdl_key != 0 ) {
                const std::optional<c::key_id> mapped =
                    c::key_for_key( entry.sdl_key, false, context );
                REQUIRE( mapped.has_value() );
                CHECK( *mapped == entry.id );
            }
            if( entry.bar_action.find( "%d" ) == std::string::npos ) {
                CHECK( text.find( entry.bar_action ) != std::string::npos );
            } else {
                CHECK( text.find( "×" + std::to_string( context.batch ) ) !=
                       std::string::npos );
            }
            // Fixed group order: nav -> list -> craft -> panel.
            const int group = static_cast<int>( entry.group );
            CHECK( group >= last_group );
            last_group = group;
        }
        // Nothing the bar omits is accepted by the same predicate.
        for( const c::key_entry &entry : c::key_catalog() ) {
            if( std::ranges::find( shown, entry.id, &c::key_entry::id ) == shown.end() ) {
                CHECK_FALSE( c::key_handles( entry.id, context ) );
            }
        }
    }

    // Context changes add/remove action keys without reordering groups.
    const std::string idle_text = c::keybar_text( idle );
    CHECK( idle_text.find( "入队 ×1" ) != std::string::npos );
    CHECK( idle_text.find( "制作 1" ) != std::string::npos );
    CHECK( idle_text.find( "制作 ×1" ) != std::string::npos );
    CHECK( idle_text.find( "取消制作" ) == std::string::npos );

    const std::string no_selection_text = c::keybar_text( no_selection );
    CHECK( no_selection_text.find( "入队" ) == std::string::npos );
    CHECK( no_selection_text.find( "制作" ) == std::string::npos );
    CHECK( no_selection_text.find( "取消制作" ) == std::string::npos );
    for( const c::key_entry &entry : c::keybar_entries( no_selection ) ) {
        CHECK( entry.id != c::key_id::queue_selected );
        CHECK( entry.id != c::key_id::start_one );
        CHECK( entry.id != c::key_id::start_n );
        CHECK( entry.id != c::key_id::cancel_craft );
    }

    const std::string crafting_text = c::keybar_text( crafting );
    CHECK( crafting_text.find( "取消制作" ) != std::string::npos );
    c::keybar_context batch_number = idle;
    batch_number.batch = 7;
    CHECK( c::keybar_text( batch_number ).find( "入队 ×7" ) != std::string::npos );
    CHECK( c::keybar_text( batch_number ).find( "制作 ×7" ) != std::string::npos );
    CHECK( c::keybar_text( batch_focused ).find( "输入批量数字" ) != std::string::npos );
    CHECK( c::keybar_text( batch_focused ).find( "入队" ) == std::string::npos );
    CHECK( c::keybar_text( search_focused ).find( "输入搜索关键词" ) != std::string::npos );
    CHECK( c::keybar_text( search_focused ).find( "入队" ) == std::string::npos );
    CHECK( c::keybar_text( search_focused ).find( "制作 1" ) == std::string::npos );
    CHECK( c::keybar_text( search_focused ).find( "F1" ) != std::string::npos );
    CHECK( c::keybar_text( help_open ).find( "关闭/返回" ) != std::string::npos );
    CHECK( c::keybar_text( help_open ).find( "取消制作" ) == std::string::npos );
    CHECK( c::keybar_text( confirm_open ).find( "键位表" ) == std::string::npos );
    for( const c::key_entry &entry : c::keybar_entries( confirm_open ) ) {
        CHECK( entry.id != c::key_id::help_keys );
        CHECK( entry.id != c::key_id::select_row );
        CHECK( entry.id != c::key_id::queue_selected );
    }

    // The catalog is the single table: at least ten real keys, each explained.
    int explained = 0;
    int handled_in_idle = 0;
    for( const c::key_entry &entry : c::key_catalog() ) {
        if( entry.id == c::key_id::all_bindings ) {
            continue;
        }
        CHECK_FALSE( entry.label.empty() );
        CHECK_FALSE( entry.action.empty() );
        CHECK_FALSE( entry.bar_action.empty() );
        explained++;
        if( c::key_handles( entry.id, idle ) ) {
            handled_in_idle++;
        }
    }
    CHECK( explained >= 10 );
    CHECK( handled_in_idle >= 10 );

    // Enter only selects the focused row; it is never mapped to starting.
    REQUIRE( c::key_for_key( SDLK_RETURN, false, idle ).has_value() );
    CHECK( *c::key_for_key( SDLK_RETURN, false, idle ) == c::key_id::select_row );
    CHECK( c::key_dispatch_effect( c::key_id::select_row, idle ) == c::key_effect::changed );
    CHECK( c::key_dispatch_effect( c::key_id::start_one, idle ) ==
           c::key_effect::confirm_start );
    CHECK( c::key_dispatch_effect( c::key_id::start_n, idle ) ==
           c::key_effect::confirm_start );

    // Tab cycles focus in the documented order and skips unavailable actions.
    c::keybar_context cycle_ctx;
    cycle_ctx.has_rows = true;
    cycle_ctx.has_selection = true;
    cycle_ctx.can_start = true;
    CHECK( c::cycle_focus( c::focus_slot::search, false, cycle_ctx ) ==
           c::focus_slot::only_craftable );
    CHECK( c::cycle_focus( c::focus_slot::only_craftable, false, cycle_ctx ) ==
           c::focus_slot::list );
    CHECK( c::cycle_focus( c::focus_slot::list, false, cycle_ctx ) ==
           c::focus_slot::batch );
    CHECK( c::cycle_focus( c::focus_slot::batch, false, cycle_ctx ) ==
           c::focus_slot::queue_selected );
    CHECK( c::cycle_focus( c::focus_slot::queue_selected, false, cycle_ctx ) ==
           c::focus_slot::start_one );
    CHECK( c::cycle_focus( c::focus_slot::start_one, false, cycle_ctx ) ==
           c::focus_slot::start_n );
    CHECK( c::cycle_focus( c::focus_slot::start_n, false, cycle_ctx ) ==
           c::focus_slot::search );
    CHECK( c::cycle_focus( c::focus_slot::search, true, cycle_ctx ) ==
           c::focus_slot::start_n );

    cycle_ctx.is_crafting = true;
    CHECK( c::cycle_focus( c::focus_slot::start_n, false, cycle_ctx ) ==
           c::focus_slot::cancel_craft );
    CHECK( c::cycle_focus( c::focus_slot::cancel_craft, false, cycle_ctx ) ==
           c::focus_slot::search );

    cycle_ctx.is_crafting = false;
    cycle_ctx.has_selection = false;
    cycle_ctx.can_start = false;
    CHECK( c::cycle_focus( c::focus_slot::batch, false, cycle_ctx ) ==
           c::focus_slot::search );
    CHECK( c::cycle_focus( c::focus_slot::search, true, cycle_ctx ) ==
           c::focus_slot::batch );

    // This panel adds no default binding and leaves the global bindings intact.
    const input_context default_mode( "DEFAULTMODE" );
    CHECK( default_mode.get_desc( "craft", 1 ) == "&" );
    CHECK( default_mode.get_desc( "recraft", 1 ) == "-" );
    CHECK( default_mode.get_desc( "long_craft", 1 ) != "&" );
    CHECK( default_mode.get_desc( "HELP_KEYBINDINGS", 1 ) == "?" );
    CHECK( action_ident( ACTION_CRAFT ) == "craft" );
}

TEST_CASE( "ui2 craft F1 table ends with all bindings and unwinds one layer",
           "[craft][ui]" )
{
    namespace c = ui2::craft;
    clear_all_state();
    ui2::reset_session();

    const c::key_entry footer = c::key_table_all_bindings();
    CHECK( footer.id == c::key_id::all_bindings );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( footer.sdl_key == 0 );
    CHECK( c::key_catalog().back().id == c::key_id::all_bindings );

    c::keybar_context context;
    context.has_rows = true;
    context.has_selection = true;
    context.can_start = true;
    context.focus = c::focus_slot::list;
    CHECK_FALSE( c::key_handles( c::key_id::all_bindings, context ) );
    const std::vector<c::key_entry> bar = c::keybar_entries( context );
    CHECK( std::ranges::find( bar, c::key_id::all_bindings, &c::key_entry::id ) ==
           bar.end() );

    c::set_open( true );
    REQUIRE( c::handle_key( SDLK_F1, false, false ) );
    CHECK( c::keys_help_open() );
    c::activate_key_table_all_bindings();
    CHECK( c::all_bindings_pending() );
    CHECK_FALSE( c::keys_help_open() );
    // Coming back from the legacy global keybindings screen restores the
    // panel's own F1 table, so the next Escape unwinds exactly one layer.
    c::reopen_key_table_after_all_bindings();
    CHECK_FALSE( c::all_bindings_pending() );
    CHECK( c::keys_help_open() );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( c::is_open() );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::is_open() );
    c::reset_session();
}

TEST_CASE( "ui2 craft Enter only selects and Esc never starts or cancels",
           "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();

    c::set_open( true );
    REQUIRE( c::visible_row_count() >= 1 );
    REQUIRE( c::focused_slot() == c::focus_slot::list );
    const int before_row = c::selected_row();
    REQUIRE( before_row >= 0 );

    // Arrow/Page navigation moves the selected recipe and stays in the visible
    // viewport window built by ui2::list.
    if( c::visible_row_count() > 1 ) {
        REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
        CHECK( c::selected_row() == before_row + 1 );
    }
    REQUIRE( c::handle_key( SDLK_END, false, false ) );
    CHECK( c::selected_row() == c::visible_row_count() - 1 );
    REQUIRE( c::handle_key( SDLK_PAGEUP, false, false ) );
    CHECK( c::selected_row() >= 0 );
    CHECK( c::selected_row() < c::visible_row_count() );
    REQUIRE( c::handle_key( SDLK_HOME, false, false ) );
    CHECK( c::selected_row() == 0 );

    const int focused_row = c::selected_row();
    const std::string focused_name = c::selected_recipe_name();
    REQUIRE( c::handle_key( SDLK_RETURN, false, false ) );
    CHECK( c::selected_row() == focused_row );
    CHECK( c::selected_recipe_name() == focused_name );
    CHECK_FALSE( you.activity );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK_FALSE( c::has_deferred_action() );

    // Move to a craftable selection so the confirmation layer can be opened.
    bool found_craftable = false;
    c::keybar_context context = c::keybar_context_now();
    if( context.has_selection && context.can_start ) {
        found_craftable = true;
    } else if( context.has_rows ) {
        for( int step = 0; step < c::visible_row_count(); ++step ) {
            REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
            context = c::keybar_context_now();
            if( context.can_start ) {
                found_craftable = true;
                break;
            }
        }
    }
    REQUIRE( found_craftable );
    const int confirm_row = c::selected_row();

    // Start keys open a confirmation sub-layer; nothing is queued or deducted
    // until the explicit confirmation button/seam accepts it.
    REQUIRE( c::handle_key( SDLK_1, false, false ) );
    CHECK( c::confirm_start_open() );
    CHECK_FALSE( c::has_deferred_action() );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::is_open() );
    CHECK( c::selected_row() == confirm_row );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );

    // F1 opens the table; Escape closes only the table and keeps the panel,
    // selection, search and scroll untouched.
    REQUIRE( c::handle_key( SDLK_F1, false, false ) );
    CHECK( c::keys_help_open() );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( c::is_open() );
    CHECK( c::selected_row() == confirm_row );

    // Start a real craft, then prove Escape closes only sub-layers and the
    // panel without queueing a cancellation or clearing the recipe.
    you.make_craft( recipe_id( "primitive_hammer" ), 1 );
    REQUIRE( you.activity );
    REQUIRE( you.activity->id() == activity_id( "ACT_CRAFT" ) );
    c::set_open( true );
    REQUIRE( c::handle_key( SDLK_F1, false, false ) );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( c::is_open() );
    CHECK( you.activity );
    CHECK( you.activity->id() == activity_id( "ACT_CRAFT" ) );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( c::take_deferred_cancel() );

    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::is_open() );
    CHECK( you.activity );
    CHECK( you.activity->id() == activity_id( "ACT_CRAFT" ) );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( c::take_deferred_cancel() );

    c::reset_session();
    clear_all_state();
}

TEST_CASE( "ui2 craft keeps selection when only-craftable filter loses the recipe",
           "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    clear_all_state();
    ui2::reset_session();
    tools.push_back( item::spawn( "rock" ) );
    tools.push_back( item::spawn( "rock" ) );
    tools.push_back( item::spawn( "2x4" ) );
    tools.push_back( item::spawn( "thread", calendar::turn, 100 ) );
    prep_craft( recipe_id( "primitive_hammer" ), tools, true );
    set_time( midday );
    avatar &you = get_avatar();
    you.learn_recipe( &recipe_id( "primitive_hammer" ).obj() );
    you.learn_recipe( &recipe_id( "needle_wood" ).obj() );
    you.i_add( item::spawn( "splinter" ) );
    you.i_add( item::spawn( "scissors" ) );
    you.invalidate_crafting_inventory();

    c::set_open( true );
    // Tab backwards from the list reaches the only-craftable checkbox; Space
    // enables the filter through the same dispatch the panel uses.
    REQUIRE( c::handle_key( SDLK_TAB, true, false ) );
    REQUIRE( c::focused_slot() == c::focus_slot::only_craftable );
    REQUIRE( c::handle_key( SDLK_SPACE, false, false ) );
    REQUIRE( c::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( c::focused_slot() == c::focus_slot::list );

    const std::string expected_name =
        recipe_id( "primitive_hammer" ).obj().result_name();
    bool selected_expected = c::selected_recipe_name() == expected_name;
    for( int step = 0; !selected_expected && step < c::visible_row_count(); ++step ) {
        REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
        selected_expected = c::selected_recipe_name() == expected_name;
    }
    REQUIRE( selected_expected );
    REQUIRE( c::selected_row() >= 0 );
    // The wooden needle stays craftable with the splinter/scissors inventory.
    REQUIRE( c::visible_row_count() >= 2 );

    // Spending the stone hammer's components makes it vanish from the
    // only-craftable view while the wooden needle remains listed.
    you.inv_clear();
    you.wear_item( item::spawn( "backpack" ), false );
    you.i_add( item::spawn( "splinter" ) );
    you.i_add( item::spawn( "scissors" ) );
    you.invalidate_crafting_inventory();

    CHECK( c::visible_row_count() > 0 );
    CHECK( c::selected_row() == -1 );
    CHECK( c::selected_recipe_name() == expected_name );
    CHECK( c::keybar_context_now().has_selection );
    CHECK_FALSE( c::keybar_context_now().can_start );

    c::reset_session();
    clear_all_state();
}

TEST_CASE( "ui2 craft start buttons ask confirmation before submitting", "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();

    c::set_open( true );
    REQUIRE( select_ui2_craftable_recipe() );
    REQUIRE( c::request_start( 1 ) );
    CHECK( c::confirm_start_open() );
    CHECK( c::confirm_start_batch() == 1 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );

    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::is_open() );
    CHECK_FALSE( you.activity );
    CHECK_FALSE( c::has_deferred_action() );

    REQUIRE( c::request_start( 1 ) );
    REQUIRE( c::handle_key( SDLK_RETURN, false, false ) );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::has_deferred_action() );
    CHECK_FALSE( you.activity );
    REQUIRE( c::take_deferred_action() );
    REQUIRE( you.activity );
    CHECK( you.activity->id() == activity_id( "ACT_CRAFT" ) );
    CHECK_FALSE( c::is_open() );

    c::reset_session();
    clear_all_state();
}

TEST_CASE( "ui2 craft reopens during active craft and X cancels", "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();

    const bool was_imgui_open = cata_imgui::is_open();
    const bool was_bar_visible = ui2::shell::is_shell_bar_visible();
    const auto restore_ui = on_out_of_scope( [&]() {
        ui2::shell::close_all();
        ui2::reset_session();
        ui2::shell::set_shell_bar_visible( was_bar_visible );
        if( cata_imgui::is_open() != was_imgui_open ) {
            cata_imgui::toggle();
        }
    } );

    CHECK_FALSE( c::reopen_during_craft_activity( "craft", true ) );
    you.make_craft( recipe_id( "primitive_hammer" ), 1 );
    REQUIRE( you.activity );
    REQUIRE( you.activity->id() == activity_id( "ACT_CRAFT" ) );

    CHECK_FALSE( c::reopen_during_craft_activity( "inventory", true ) );
    CHECK_FALSE( c::reopen_during_craft_activity( "craft", false ) );
    REQUIRE( c::reopen_during_craft_activity( "craft", true ) );
    CHECK( c::is_open() );
    CHECK( c::keybar_context_now().is_crafting );
    REQUIRE( c::handle_key( SDLK_X, false, false ) );
    CHECK( c::has_deferred_action() );
    CHECK( c::take_deferred_cancel() );
    CHECK_FALSE( you.activity );

    clear_all_state();
}

TEST_CASE( "ui2 craft canceled start shows a benign notice", "[craft][ui]" )
{
    namespace c = ui2::craft;
    const std::string canceled = c::start_failure_notice( "简易手摇钻", true );
    CHECK( canceled.find( "已取消制作" ) != std::string::npos );
    CHECK( canceled.find( "未能启动制作" ) == std::string::npos );
    CHECK( c::start_failure_notice( "简易手摇钻", false ) ==
           "未能启动制作：简易手摇钻" );
    craft_command command;
    command.execute();
    CHECK_FALSE( command.user_canceled() );
}

TEST_CASE( "ui2 craft requirement selection cancel marks user canceled", "[craft][ui]" )
{
    namespace c = ui2::craft;
    clear_all_state();
    ui2::reset_session();
    set_time( midday );
    avatar &you = get_avatar();
    you.set_mutation( trait_DEBUG_HS );
    const recipe &rec = recipe_id( "survivor_belt_notools" ).obj();
    you.learn_recipe( &rec );
    // DEBUG_HS makes both deduplicated requirement alternatives feasible, so
    // select_requirements opens its picker. In test mode that picker logs two
    // expected errors and returns nullptr, which must count as a user cancel.
    craft_command command( &rec, 1, false, &you );
    const std::string errors = capture_debug_errors_during( [&]() {
        command.execute();
    } );
    CHECK( errors.find( "uilist must not be used in test mode" ) != std::string::npos );
    CHECK( errors.find( "Tried to open UI in test mode" ) != std::string::npos );
    CHECK( command.user_canceled() );
    CHECK_FALSE( you.activity );
    CHECK( c::start_failure_notice( rec.result_name(), command.user_canceled() ).find(
               "已取消制作" ) != std::string::npos );

    c::reset_session();
    clear_all_state();
}

TEST_CASE( "ui2 craft queue pause clears when the queue empties", "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();

    c::set_open( true );
    REQUIRE( select_ui2_craftable_recipe() );
    REQUIRE( c::handle_key( SDLK_Q, false, false ) );
    REQUIRE( c::queue_count() == 1 );

    you.inv_clear();
    you.invalidate_crafting_inventory();
    CHECK( c::take_deferred_action() );
    CHECK( c::queue_count() == 1 );
    CHECK( c::queue_paused() );
    CHECK( c::notice_text() == "队列首项材料不足，队列已暂停。" );

    c::queue_remove( 0 );
    CHECK( c::queue_count() == 0 );
    CHECK_FALSE( c::queue_paused() );
    CHECK( c::notice_text().empty() );

    c::reset_session();
    clear_all_state();
}

TEST_CASE( "ui2 craft cancel pause notice clears on queue remove and move", "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();

    c::set_open( true );
    REQUIRE( select_ui2_craftable_recipe() );
    REQUIRE( c::handle_key( SDLK_Q, false, false ) );
    REQUIRE( c::handle_key( SDLK_Q, false, false ) );
    REQUIRE( c::queue_count() == 2 );

    you.make_craft( recipe_id( "primitive_hammer" ), 1 );
    REQUIRE( you.activity );
    REQUIRE( you.activity->id() == activity_id( "ACT_CRAFT" ) );
    c::request_cancel();
    REQUIRE( c::take_deferred_cancel() );
    REQUIRE( c::queue_paused() );
    REQUIRE( c::notice_text() == "已取消当前制作，队列暂停。" );

    SECTION( "remove clears the pause notice" ) {
        c::queue_remove( 0 );
        CHECK( c::queue_count() == 1 );
        CHECK_FALSE( c::queue_paused() );
        CHECK( c::notice_text().empty() );
    }
    SECTION( "move clears the pause notice" ) {
        c::queue_move_up( 1 );
        CHECK( c::queue_count() == 2 );
        CHECK_FALSE( c::queue_paused() );
        CHECK( c::notice_text().empty() );
    }

    c::reset_session();
    clear_all_state();
}

TEST_CASE( "ui2 craft layout reserves queue rows on default displays", "[craft][ui]" )
{
    namespace c = ui2::craft;
    const c::panel_size full = c::preferred_panel_size( 1920.0f, 1080.0f );
    CHECK( full.width == Approx( 1180.0f ) );
    CHECK( full.height == Approx( 820.0f ) );
    CHECK( full.height <= 1080.0f - 110.0f - 12.0f );

    const c::panel_size small = c::preferred_panel_size( 1366.0f, 768.0f );
    CHECK( small.width <= 1366.0f - 60.0f );
    CHECK( small.height <= 768.0f - 110.0f - 12.0f );
    CHECK( small.height >= 640.0f );

    const float reserved = c::queue_reserved_height( 18.0f, 26.0f, 6.0f );
    CHECK( reserved == Approx( 123.0f ) );
    CHECK( reserved >= 18.0f + 3.0f * 26.0f );

    CHECK( cata_imgui::draw_mouse_must_override_backend( true ) );
    CHECK_FALSE( cata_imgui::draw_mouse_must_override_backend( false ) );
}

TEST_CASE( "ui2 craft confirm popup mouse hover and single clicks",
           "[craft][ui][overlay_kb]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();
    const bool was_imgui_open = cata_imgui::is_open();
    const bool was_bar_visible = ui2::shell::is_shell_bar_visible();
    craft_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const auto restore_ui = on_out_of_scope( [&]() {
        ui2::shell::close_all();
        ui2::reset_session();
        ui2::shell::set_shell_bar_visible( was_bar_visible );
        if( cata_imgui::is_open() != was_imgui_open ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    } );

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    c::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        c::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( c::is_open() );
    REQUIRE( select_ui2_craftable_recipe() );
    frame();

    // Open the draw-driven confirm layer.
    REQUIRE( c::request_start( 1 ) );
    frame();
    frame();
    REQUIRE( c::confirm_start_open() );
    const c::screen_rect yes = c::confirm_button_rect( true );
    const c::screen_rect no = c::confirm_button_rect( false );
    REQUIRE_FALSE( yes.empty() );
    REQUIRE_FALSE( no.empty() );
    // The drawn hit target is tall enough for a normal click, including just
    // above/below the text baseline where the old one-line rect missed.
    CHECK( yes.y1 - yes.y0 >= 28.0f );
    CHECK( no.y1 - no.y0 >= 28.0f );

    // Hovering the drawn cancel button produces a real ImGui hover target in
    // the modal popup, so the button receives its hover highlight.
    const float no_x = ( no.x0 + no.x1 ) * 0.5f;
    const float no_y = ( no.y0 + no.y1 ) * 0.5f;
    io.AddMousePosEvent( no_x, no_y );
    frame();
    ImGuiContext &g = *ImGui::GetCurrentContext();
    REQUIRE( g.HoveredWindow != nullptr );
    CHECK( ( g.HoveredWindow->Flags & ImGuiWindowFlags_Popup ) != 0 );
    CHECK( g.HoveredId != 0 );

    // One click on cancel closes only the confirm popup; the craft panel stays
    // open and no start is queued.
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::is_open() );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );
    CHECK( c::queue_count() == 0 );

    // A single click on confirm submits after release (not on press), queues
    // the deferred start exactly once, and leaves the panel for the caller to
    // finish through take_deferred_action().
    REQUIRE( c::request_start( 1 ) );
    frame();
    frame();
    REQUIRE( c::confirm_start_open() );
    const c::screen_rect yes_now = c::confirm_button_rect( true );
    REQUIRE_FALSE( yes_now.empty() );
    const float yes_x = ( yes_now.x0 + yes_now.x1 ) * 0.5f;
    const float yes_y = ( yes_now.y0 + yes_now.y1 ) * 0.5f;
    io.AddMousePosEvent( yes_x, yes_y );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::is_open() );
    CHECK( c::has_deferred_action() );
    CHECK_FALSE( you.activity );
    REQUIRE( c::take_deferred_action() );
    REQUIRE( you.activity );
    CHECK( you.activity->id() == activity_id( "ACT_CRAFT" ) );
    CHECK_FALSE( c::is_open() );
    you.cancel_activity();
}

TEST_CASE( "ui2 craft enqueue keeps queue rows and never auto-starts while idle",
           "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();
    craft_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const bool was_imgui_open = cata_imgui::is_open();
    const bool was_bar_visible = ui2::shell::is_shell_bar_visible();
    const auto restore_ui = on_out_of_scope( [&]() {
        ui2::shell::close_all();
        ui2::reset_session();
        ui2::shell::set_shell_bar_visible( was_bar_visible );
        if( cata_imgui::is_open() != was_imgui_open ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    } );

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    c::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        c::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( select_ui2_craftable_recipe() );
    frame();

    // Q enqueues through the event layer and must not wake the game loop with
    // an idle-queue deferred action that would start and close the panel.
    REQUIRE( c::handle_key( SDLK_Q, false, false ) );
    CHECK( c::queue_count() == 1 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK( c::is_open() );
    CHECK_FALSE( you.activity );
    REQUIRE( c::handle_key( SDLK_Q, false, false ) );
    CHECK( c::queue_count() == 2 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK( c::is_open() );

    // Clicking the drawn enqueue button has the same retain-only effect.
    frame();
    const c::screen_rect enqueue = c::queue_add_button_rect();
    REQUIRE_FALSE( enqueue.empty() );
    const float ex = ( enqueue.x0 + enqueue.x1 ) * 0.5f;
    const float ey = ( enqueue.y0 + enqueue.y1 ) * 0.5f;
    io.AddMousePosEvent( ex, ey );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK( c::queue_count() == 3 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK( c::is_open() );
    CHECK_FALSE( you.activity );

    // Row editing is operable while the queued entries remain in the panel.
    c::queue_move_up( 2 );
    CHECK( c::queue_count() == 3 );
    c::queue_move_to_front( 2 );
    CHECK( c::queue_count() == 3 );
    c::queue_remove( 0 );
    CHECK( c::queue_count() == 2 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK( c::is_open() );
    CHECK_FALSE( you.activity );

    // With two entries still queued and idle, the explicit start button is
    // visible, enabled, and starts the front entry only when clicked.
    frame();
    const c::screen_rect start_button = c::queue_start_button_rect();
    REQUIRE_FALSE( start_button.empty() );
    CHECK( c::queue_start_button_label() == "开始队列" );
    const float sx = ( start_button.x0 + start_button.x1 ) * 0.5f;
    const float sy = ( start_button.y0 + start_button.y1 ) * 0.5f;
    io.AddMousePosEvent( sx, sy );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK( c::has_deferred_action() );
    CHECK_FALSE( you.activity );
    CHECK( c::queue_count() == 2 );
    REQUIRE( c::take_deferred_action() );
    REQUIRE( you.activity );
    CHECK( you.activity->id() == activity_id( "ACT_CRAFT" ) );
    CHECK( c::queue_count() == 1 );
    CHECK_FALSE( c::is_open() );

    // Cancelling the running craft pauses the remaining queue; reopening the
    // panel shows the enabled resume button and clicking it requests resume.
    c::request_cancel();
    REQUIRE( c::take_deferred_cancel() );
    CHECK_FALSE( you.activity );
    CHECK( c::queue_paused() );
    CHECK( c::notice_text().find( "队列暂停" ) != std::string::npos );
    c::set_open( true );
    frame();
    const c::screen_rect resume_button = c::queue_start_button_rect();
    REQUIRE_FALSE( resume_button.empty() );
    CHECK( c::queue_start_button_label() == "继续队列" );
    const float rx = ( resume_button.x0 + resume_button.x1 ) * 0.5f;
    const float ry = ( resume_button.y0 + resume_button.y1 ) * 0.5f;
    io.AddMousePosEvent( rx, ry );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    CHECK_FALSE( c::queue_paused() );
    CHECK( c::notice_text().empty() );
    CHECK( c::has_deferred_action() );
    CHECK( c::queue_count() == 1 );
}

TEST_CASE( "ui2 craft Escape unwinds one layer per press",
           "[craft][ui][overlay_kb]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    const bool was_imgui_open = cata_imgui::is_open();
    const bool was_bar_visible = ui2::shell::is_shell_bar_visible();
    const auto restore_ui = on_out_of_scope( [&]() {
        ui2::shell::close_all();
        ui2::reset_session();
        ui2::shell::set_shell_bar_visible( was_bar_visible );
        if( cata_imgui::is_open() != was_imgui_open ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    } );
    c::set_open( true );
    REQUIRE( select_ui2_craftable_recipe() );
    const int selected = c::selected_row();
    REQUIRE( selected >= 0 );

    // Confirm layer: Escape closes only the popup and keeps panel + selection.
    REQUIRE( c::request_start( 1 ) );
    REQUIRE( c::confirm_start_open() );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::is_open() );
    CHECK( c::selected_row() == selected );

    // F1 table: Escape closes only the table.
    REQUIRE( c::handle_key( SDLK_F1, false, false ) );
    REQUIRE( c::keys_help_open() );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( c::is_open() );
    CHECK( c::selected_row() == selected );

    // Global bindings handoff returns to the F1 table; the next Escape closes
    // that table, and a later Escape still closes the panel separately.
    REQUIRE( c::handle_key( SDLK_F1, false, false ) );
    REQUIRE( c::keys_help_open() );
    c::activate_key_table_all_bindings();
    CHECK( c::all_bindings_pending() );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( c::is_open() );
    c::reopen_key_table_after_all_bindings();
    REQUIRE( c::keys_help_open() );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( c::is_open() );
    CHECK( c::selected_row() == selected );
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( c::is_open() );
}

TEST_CASE( "ui2 craft queue edits clear pause state through one path",
           "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();
    const bool was_imgui_open = cata_imgui::is_open();
    const bool was_bar_visible = ui2::shell::is_shell_bar_visible();
    const auto restore_ui = on_out_of_scope( [&]() {
        ui2::shell::close_all();
        ui2::reset_session();
        ui2::shell::set_shell_bar_visible( was_bar_visible );
        if( cata_imgui::is_open() != was_imgui_open ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    } );

    c::set_open( true );
    REQUIRE( select_ui2_craftable_recipe() );
    REQUIRE( c::handle_key( SDLK_Q, false, false ) );
    REQUIRE( c::handle_key( SDLK_Q, false, false ) );
    REQUIRE( c::queue_count() == 2 );

    const auto pause_queue = [&]() {
        you.make_craft( recipe_id( "primitive_hammer" ), 1 );
        REQUIRE( you.activity );
        c::request_cancel();
        REQUIRE( c::take_deferred_cancel() );
        REQUIRE( c::queue_paused() );
        REQUIRE_FALSE( c::notice_text().empty() );
    };

    SECTION( "enqueue clears pause flag and pause notice" ) {
        pause_queue();
        REQUIRE( c::handle_key( SDLK_Q, false, false ) );
        CHECK( c::queue_count() == 3 );
        CHECK_FALSE( c::queue_paused() );
        CHECK( c::notice_text().empty() );
    }
    SECTION( "move to front clears pause flag and pause notice" ) {
        pause_queue();
        c::queue_move_to_front( 1 );
        CHECK( c::queue_count() == 2 );
        CHECK_FALSE( c::queue_paused() );
        CHECK( c::notice_text().empty() );
    }
    SECTION( "move up clears pause flag and pause notice" ) {
        pause_queue();
        c::queue_move_up( 1 );
        CHECK( c::queue_count() == 2 );
        CHECK_FALSE( c::queue_paused() );
        CHECK( c::notice_text().empty() );
    }
    SECTION( "remove last entry clears pause state and pending resume" ) {
        pause_queue();
        c::queue_remove( 0 );
        c::queue_remove( 0 );
        CHECK( c::queue_count() == 0 );
        CHECK_FALSE( c::queue_paused() );
        CHECK( c::notice_text().empty() );
        CHECK_FALSE( c::has_deferred_action() );
    }
}

TEST_CASE( "ui2 key repeat guard swallows repeats and release until key up",
           "[craft][ui][overlay_kb]" )
{
    cata_imgui::key_repeat_guard guard;
    // A fresh Enter press is delivered; after the action closes the panel the
    // remainder of the same physical press is swallowed until KEY_UP.
    CHECK_FALSE( guard.on_down( SDL_SCANCODE_RETURN ) );
    guard.arm( SDL_SCANCODE_RETURN );
    CHECK( guard.on_down( SDL_SCANCODE_RETURN ) );
    CHECK( guard.on_down( SDL_SCANCODE_RETURN ) );
    CHECK( guard.on_up( SDL_SCANCODE_RETURN ) );
    // The next fresh press after release works normally.
    CHECK_FALSE( guard.on_down( SDL_SCANCODE_RETURN ) );
    CHECK_FALSE( guard.on_up( SDL_SCANCODE_RETURN ) );

    // Escape held down when the layer closes: every repeat and the release are
    // consumed so they cannot close the next layer or open the main menu.
    CHECK_FALSE( guard.on_down( SDL_SCANCODE_ESCAPE ) );
    guard.arm_held();
    CHECK( guard.on_down( SDL_SCANCODE_ESCAPE ) );
    CHECK( guard.on_up( SDL_SCANCODE_ESCAPE ) );
    CHECK_FALSE( guard.on_down( SDL_SCANCODE_ESCAPE ) );
    CHECK_FALSE( guard.on_up( SDL_SCANCODE_ESCAPE ) );

    // Focus loss clears the guard, otherwise the next fresh F1 press would be
    // swallowed forever after a lost KEY_UP.
    guard.arm( SDL_SCANCODE_F1 );
    guard.clear();
    CHECK_FALSE( guard.on_down( SDL_SCANCODE_F1 ) );
    CHECK_FALSE( guard.on_up( SDL_SCANCODE_F1 ) );
}

TEST_CASE( "ui2 overlay key guard keeps ImGui key state and fresh presses alive",
           "[craft][ui][overlay_kb]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();
    cata_imgui_runtime_fixture runtime;
    REQUIRE( runtime.valid() );
    REQUIRE( cata_imgui::is_open() );
    const auto restore_ui = on_out_of_scope( [&]() {
        c::reset_session();
        ui2::shell::close_all();
        ui2::reset_session();
        clear_all_state();
    } );

    SDL_Window *const window = runtime.window;
    const Uint32 window_id = SDL_GetWindowID( window );
    const auto reopen_craft = [&]() {
        if( !cata_imgui::is_open() ) {
            cata_imgui::toggle();
        }
        c::set_open( false );
        c::reset_session();
        ui2::shell::reset_session();
        ui2::shell::open( ui2::shell::panel::craft );
        REQUIRE( c::is_open() );
        REQUIRE( cata_imgui::is_open() );
    };

    // Esc closes the craft panel and its repeat/release are swallowed from the
    // world, but the backend still gets KEY_UP so ImGui does not latch Esc.
    reopen_craft();
    const SDL_Event esc_down = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE,
                              SDL_SCANCODE_ESCAPE );
    const SDL_Event esc_repeat = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE,
                                SDL_SCANCODE_ESCAPE, true );
    const SDL_Event esc_up = make_key_event( window, SDL_EVENT_KEY_UP, SDLK_ESCAPE,
                            SDL_SCANCODE_ESCAPE );
    CHECK( cata_imgui::process_event( esc_down ) );
    CHECK_FALSE( c::is_open() );
    CHECK( imgui_key_down( ImGuiKey_Escape, window ) );
    CHECK( cata_imgui::process_event( esc_repeat ) );
    CHECK( imgui_key_down( ImGuiKey_Escape, window ) );
    CHECK( cata_imgui::process_event( esc_up ) );
    CHECK_FALSE( imgui_key_down( ImGuiKey_Escape, window ) );

    // A fresh independent Esc works (closes the bare overlay) and its own
    // guarded release still reaches ImGui so the next press can work too.
    const SDL_Event fresh_esc = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE,
                                SDL_SCANCODE_ESCAPE );
    CHECK( cata_imgui::process_event( fresh_esc ) );
    CHECK_FALSE( cata_imgui::is_open() );
    CHECK( imgui_key_down( ImGuiKey_Escape, window ) );
    CHECK( cata_imgui::process_event( esc_up ) );
    CHECK_FALSE( imgui_key_down( ImGuiKey_Escape, window ) );

    // F1: the first press opens the table, the repeat and release are both
    // swallowed from the panel/world, ImGui still releases the key, and the
    // next fresh F1 press closes the table instead of being eaten.
    reopen_craft();
    REQUIRE_FALSE( c::keys_help_open() );
    const SDL_Event f1_down = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_F1,
                             SDL_SCANCODE_F1 );
    const SDL_Event f1_repeat = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_F1,
                               SDL_SCANCODE_F1, true );
    const SDL_Event f1_up = make_key_event( window, SDL_EVENT_KEY_UP, SDLK_F1,
                           SDL_SCANCODE_F1 );
    CHECK( cata_imgui::process_event( f1_down ) );
    CHECK( c::keys_help_open() );
    CHECK( imgui_key_down( ImGuiKey_F1, window ) );
    CHECK( cata_imgui::process_event( f1_repeat ) );
    CHECK( c::keys_help_open() );
    CHECK( cata_imgui::process_event( f1_up ) );
    CHECK( c::keys_help_open() );
    CHECK_FALSE( imgui_key_down( ImGuiKey_F1, window ) );
    const SDL_Event fresh_f1 = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_F1,
                              SDL_SCANCODE_F1 );
    CHECK( cata_imgui::process_event( fresh_f1 ) );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( imgui_key_down( ImGuiKey_F1, window ) );
    CHECK( cata_imgui::process_event( f1_up ) );
    CHECK_FALSE( imgui_key_down( ImGuiKey_F1, window ) );

    // Enter: accepting the confirm layer queues start; its repeat/release are
    // swallowed without leaking to the world or latching ImGui's Enter state,
    // so a fresh Enter can accept a newly opened confirmation again.
    reopen_craft();
    REQUIRE( select_ui2_craftable_recipe() );
    REQUIRE( c::request_start( 1 ) );
    REQUIRE( c::confirm_start_open() );
    const SDL_Event enter_down = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_RETURN,
                                SDL_SCANCODE_RETURN );
    const SDL_Event enter_repeat = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_RETURN,
                                  SDL_SCANCODE_RETURN, true );
    const SDL_Event enter_up = make_key_event( window, SDL_EVENT_KEY_UP, SDLK_RETURN,
                              SDL_SCANCODE_RETURN );
    CHECK( cata_imgui::process_event( enter_down ) );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::has_deferred_action() );
    CHECK( imgui_key_down( ImGuiKey_Enter, window ) );
    CHECK( cata_imgui::process_event( enter_repeat ) );
    CHECK( imgui_key_down( ImGuiKey_Enter, window ) );
    CHECK( cata_imgui::process_event( enter_up ) );
    CHECK_FALSE( imgui_key_down( ImGuiKey_Enter, window ) );
    REQUIRE( c::request_start( 1 ) );
    REQUIRE( c::confirm_start_open() );
    const SDL_Event fresh_enter = make_key_event( window, SDL_EVENT_KEY_DOWN, SDLK_RETURN,
                                 SDL_SCANCODE_RETURN );
    CHECK( cata_imgui::process_event( fresh_enter ) );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( imgui_key_down( ImGuiKey_Enter, window ) );
    CHECK( cata_imgui::process_event( enter_up ) );
    CHECK_FALSE( imgui_key_down( ImGuiKey_Enter, window ) );

    // Focus loss drops the held/repeat state and lets the backend clear its
    // keyboard state; a fresh press afterwards is not swallowed by a stale
    // guard and closes the table the first held F1 opened.
    reopen_craft();
    CHECK( cata_imgui::process_event( f1_down ) );
    CHECK( c::keys_help_open() );
    CHECK( imgui_key_down( ImGuiKey_F1, window ) );
    SDL_Event focus_lost{};
    focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    focus_lost.window.windowID = window_id;
    CHECK_FALSE( cata_imgui::process_event( focus_lost ) );
    CHECK_FALSE( imgui_key_down( ImGuiKey_F1, window ) );
    CHECK( c::keys_help_open() );
    CHECK( cata_imgui::process_event( fresh_f1 ) );
    CHECK_FALSE( c::keys_help_open() );
    CHECK( imgui_key_down( ImGuiKey_F1, window ) );
    CHECK( cata_imgui::process_event( f1_up ) );
    CHECK_FALSE( imgui_key_down( ImGuiKey_F1, window ) );
    CHECK_FALSE( you.activity );
}

TEST_CASE( "ui2 craft panel clamps to the draw space after a window resize",
           "[craft][ui]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    craft_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const bool was_imgui_open = cata_imgui::is_open();
    const bool was_bar_visible = ui2::shell::is_shell_bar_visible();
    const auto restore_ui = on_out_of_scope( [&]() {
        ui2::shell::close_all();
        ui2::reset_session();
        ui2::shell::set_shell_bar_visible( was_bar_visible );
        if( cata_imgui::is_open() != was_imgui_open ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    } );

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    c::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        c::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    ImGuiWindow *panel = ImGui::FindWindowByName( "制作" );
    REQUIRE( panel != nullptr );
    CHECK( panel->Size.x == Approx( 1180.0f ).margin( 1.0f ) );
    CHECK( panel->Size.y == Approx( 820.0f ).margin( 1.0f ) );

    // Shrinking the window to 1366x768 must re-clamp the existing panel (not
    // keep its old FirstUseEver 1180x820 height past the bottom edge).
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    frame();
    frame();
    panel = ImGui::FindWindowByName( "制作" );
    REQUIRE( panel != nullptr );
    const c::panel_size small = c::preferred_panel_size( 1366.0f, 768.0f );
    CHECK( panel->Size.x == Approx( small.width ).margin( 1.0f ) );
    CHECK( panel->Size.y == Approx( small.height ).margin( 1.0f ) );
    CHECK( panel->Pos.y + panel->Size.y <= 768.0f );
    CHECK( panel->Pos.x + panel->Size.x <= 1366.0f );
}

namespace {

void learn_many_ui2_craft_recipes( int count )
{
    avatar &you = get_avatar();
    auto learned = 0;
    for( const auto &entry : recipe_dict ) {
        if( learned >= count ) {
            break;
        }
        const recipe &rec = entry.second;
        if( rec.is_nested() || rec.obsolete || !rec.result().is_valid() ) {
            continue;
        }
        you.learn_recipe( &rec );
        ++learned;
    }
}

struct craft_context_menu_restore {
    bool was_imgui_open = false;
    bool was_bar_visible = false;
    craft_context_menu_restore()
        : was_imgui_open( cata_imgui::is_open() )
        , was_bar_visible( ui2::shell::is_shell_bar_visible() ) {}
    ~craft_context_menu_restore() {
        ui2::shell::close_all();
        ui2::reset_session();
        ui2::shell::set_shell_bar_visible( was_bar_visible );
        if( cata_imgui::is_open() != was_imgui_open ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    }
};

} // namespace

TEST_CASE( "ui2 craft row right-click menu shares actions and never starts directly",
           "[craft][ui][overlay_kb]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    avatar &you = get_avatar();
    craft_imgui_test_context imgui;
    craft_context_menu_restore restore;
    REQUIRE( imgui.valid() );

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    c::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        c::draw();
        ImGui::EndFrame();
    };
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    frame();
    frame();
    REQUIRE( select_ui2_craftable_recipe() );
    frame();
    frame();
    const int selected_before = c::selected_row();
    const std::string recipe_before = c::selected_recipe_name();
    REQUIRE( selected_before >= 0 );
    REQUIRE_FALSE( recipe_before.empty() );
    const auto &rects = c::row_rects_for_test();
    const auto target_it = std::ranges::find( rects, selected_before,
                             &c::craft_row_rect::display_row );
    REQUIRE( target_it != rects.end() );
    const float click_x = ( target_it->rect.x0 + target_it->rect.x1 ) * 0.5f;
    const float click_y = ( target_it->rect.y0 + target_it->rect.y1 ) * 0.5f;
    click_button( ImGuiMouseButton_Right, click_x, click_y );

    REQUIRE( c::context_menu_open() );
    const auto menu = c::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
    CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );
    CHECK( c::selected_row() == selected_before );
    CHECK( c::selected_recipe_name() == recipe_before );
    CHECK( c::queue_count() == 0 );
    CHECK_FALSE( c::confirm_start_open() );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );

    const auto inline_query = c::inline_row_action_query_for_test();
    const auto inline_items = c::inline_row_actions_for_test();
    const auto shared_items = c::context_menu_row_actions( inline_query );
    REQUIRE( inline_items.size() == 2 );
    REQUIRE( shared_items.size() == 2 );
    REQUIRE( menu.items.size() == 2 );
    for( auto i = std::size_t{ 0 }; i < shared_items.size(); ++i ) {
        INFO( "craft context menu item index " << i );
        CHECK( inline_items[i].id == shared_items[i].id );
        CHECK( inline_items[i].action_id == shared_items[i].action_id );
        CHECK( inline_items[i].label == shared_items[i].label );
        CHECK( inline_items[i].enabled == shared_items[i].enabled );
        CHECK( inline_items[i].reason == shared_items[i].reason );
        CHECK( menu.items[i].id == inline_items[i].id );
        CHECK( menu.items[i].action_id == inline_items[i].action_id );
        CHECK( menu.items[i].label == inline_items[i].label );
        CHECK( menu.items[i].enabled == inline_items[i].enabled );
        CHECK( menu.items[i].reason == inline_items[i].reason );
        CHECK( menu.items[i].rect.x1 > menu.items[i].rect.x0 );
        CHECK( menu.items[i].rect.y1 > menu.items[i].rect.y0 );
    }
    CHECK( menu.items[0].id == c::row_action_id::queue_selected );
    CHECK( menu.items[1].id == c::row_action_id::open_confirm );
    CHECK( menu.cancel_visible );
    CHECK( menu.cancel_rect.x1 > menu.cancel_rect.x0 );
    CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );

    // Safety floor: the row menu must never offer a direct start action.
    for( const auto &item : menu.items ) {
        CAPTURE( item.action_id, item.label );
        CHECK( item.label.find( "直接开始制作" ) == std::string::npos );
        CHECK( item.label.find( "直接" ) == std::string::npos );
        CHECK( item.action_id.find( "direct" ) == std::string::npos );
        CHECK( item.action_id.find( "start" ) == std::string::npos );
        const bool allowed_action = item.id == c::row_action_id::queue_selected ||
                                    item.id == c::row_action_id::open_confirm;
        CHECK( allowed_action );
    }

    // Cancel closes only the menu; nothing starts or queues.
    click_button( ImGuiMouseButton_Left,
                  ( menu.cancel_rect.x0 + menu.cancel_rect.x1 ) * 0.5f,
                  ( menu.cancel_rect.y0 + menu.cancel_rect.y1 ) * 0.5f );
    CHECK_FALSE( c::context_menu_open() );
    CHECK_FALSE( c::context_menu_state_for_test().open );
    CHECK( c::is_open() );
    CHECK( c::selected_recipe_name() == recipe_before );
    CHECK( c::queue_count() == 0 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );

    // The queue entry adds to the retained queue and never starts crafting.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    const auto queue_menu = c::context_menu_state_for_test();
    REQUIRE( queue_menu.open );
    REQUIRE( queue_menu.items.size() == 2 );
    REQUIRE( queue_menu.items[0].enabled );
    click_button( ImGuiMouseButton_Left,
                  ( queue_menu.items[0].rect.x0 + queue_menu.items[0].rect.x1 ) * 0.5f,
                  ( queue_menu.items[0].rect.y0 + queue_menu.items[0].rect.y1 ) * 0.5f );
    CHECK_FALSE( c::context_menu_open() );
    CHECK( c::queue_count() == 1 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );
    CHECK_FALSE( c::confirm_start_open() );

    // The confirm entry only opens the explicit confirmation layer; it never
    // starts an activity or queues a deferred start by itself.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    REQUIRE( c::context_menu_open() );
    REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
    frame();
    REQUIRE( c::context_menu_state_for_test().cursor == 1 );
    REQUIRE( c::handle_key( SDLK_RETURN, false, false ) );
    frame();
    frame();
    CHECK_FALSE( c::context_menu_open() );
    REQUIRE( c::confirm_start_open() );
    CHECK( c::confirm_start_batch() == 1 );
    CHECK_FALSE( c::has_deferred_action() );
    CHECK_FALSE( you.activity );
    CHECK( c::queue_count() == 1 );

    // Escape closes only the confirmation layer and preserves selection.
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    CHECK_FALSE( c::confirm_start_open() );
    CHECK( c::is_open() );
    CHECK( c::selected_recipe_name() == recipe_before );
}

TEST_CASE( "ui2 craft context menu blocks shortcuts and Escape closes only the menu",
           "[craft][ui][overlay_kb]" )
{
    namespace c = ui2::craft;
    std::vector<detached_ptr<item>> tools;
    make_ui2_craft_fixture( tools );
    learn_many_ui2_craft_recipes( 40 );
    avatar &you = get_avatar();
    craft_imgui_test_context imgui;
    craft_context_menu_restore restore;
    REQUIRE( imgui.valid() );

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    c::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        c::draw();
        ImGui::EndFrame();
    };
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    frame();
    frame();
    REQUIRE( select_ui2_craftable_recipe() );
    frame();
    for( int step = 0; step < 10; ++step ) {
        REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
    }
    frame();
    frame();
    // Keep the selected row craftable so both menu entries are enabled and
    // Up/Down exercises both action entries before the cancel row.
    REQUIRE( select_ui2_craftable_recipe() );
    frame();
    frame();
    const int selected_before = c::selected_row();
    const std::string recipe_before = c::selected_recipe_name();
    const float scroll_before = c::list_scroll_y();
    REQUIRE( selected_before >= 0 );

    const auto &rects = c::row_rects_for_test();
    const auto target_it = std::ranges::find( rects, selected_before,
                             &c::craft_row_rect::display_row );
    REQUIRE( target_it != rects.end() );
    const float click_x = ( target_it->rect.x0 + target_it->rect.x1 ) * 0.5f;
    const float click_y = ( target_it->rect.y0 + target_it->rect.y1 ) * 0.5f;
    const auto open_menu = [&]() {
        click_button( ImGuiMouseButton_Right, click_x, click_y );
        REQUIRE( c::context_menu_open() );
        REQUIRE( c::context_menu_state_for_test().open );
    };
    const auto state_unchanged = [&]() {
        CHECK( c::is_open() );
        CHECK( c::selected_row() == selected_before );
        CHECK( c::selected_recipe_name() == recipe_before );
        CHECK( c::list_scroll_y() == scroll_before );
        CHECK( c::queue_count() == 0 );
        CHECK_FALSE( c::confirm_start_open() );
        CHECK_FALSE( c::keys_help_open() );
        CHECK_FALSE( c::has_deferred_action() );
        CHECK_FALSE( you.activity );
    };

    open_menu();
    const int blocked_keys[] = {
        SDLK_Q, SDLK_1, SDLK_N, SDLK_X, SDLK_F1, SDLK_TAB, SDLK_SPACE,
        SDLK_HOME, SDLK_END, SDLK_PAGEUP, SDLK_PAGEDOWN,
    };
    for( const int key : blocked_keys ) {
        INFO( "blocked craft menu key " << key );
        CHECK( c::handle_key( key, false, false ) );
        CHECK( c::context_menu_state_for_test().open );
        state_unchanged();
    }
    for( const char *typed : { "Q", "1", "N", "x" } ) {
        INFO( "blocked craft menu text " << typed );
        CHECK( c::handle_text( typed ) );
        CHECK( c::context_menu_state_for_test().open );
        state_unchanged();
    }
    CHECK( c::handle_wheel( -1.0f ) );
    frame();
    CHECK( c::context_menu_state_for_test().open );
    state_unchanged();

    // Up/Down navigate only menu entries; list selection/scroll stay put.
    REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( c::context_menu_state_for_test().cursor == 1 );
    state_unchanged();
    REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( c::context_menu_state_for_test().cursor == 2 );
    REQUIRE( c::handle_key( SDLK_UP, false, false ) );
    frame();
    CHECK( c::context_menu_state_for_test().cursor == 1 );
    REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
    frame();
    REQUIRE( c::context_menu_state_for_test().cursor == 2 );

    // Enter on cancel closes only the menu, never starts crafting.
    REQUIRE( c::handle_key( SDLK_RETURN, false, false ) );
    CHECK( c::handle_text( "\r" ) );
    frame();
    frame();
    CHECK_FALSE( c::context_menu_open() );
    CHECK_FALSE( c::context_menu_state_for_test().open );
    state_unchanged();

    // Escape prioritizes closing only the context menu, preserving selection
    // and scroll while the panel and later navigation stay usable.
    open_menu();
    REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( c::context_menu_open() );
    CHECK_FALSE( c::context_menu_state_for_test().open );
    state_unchanged();
    REQUIRE( c::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( c::selected_row() != selected_before );
    CHECK( c::is_open() );
}

TEST_CASE( "ui2 craft context menu clamps inside 1920x1080 and 1366x768 displays",
           "[craft][ui][overlay_kb]" )
{
    namespace c = ui2::craft;
    const ImVec2 displays[] = { ImVec2( 1920.0f, 1080.0f ), ImVec2( 1366.0f, 768.0f ) };
    for( const ImVec2 display : displays ) {
        std::vector<detached_ptr<item>> tools;
        make_ui2_craft_fixture( tools );
        learn_many_ui2_craft_recipes( 40 );
        craft_imgui_test_context imgui;
        craft_context_menu_restore restore;
        REQUIRE( imgui.valid() );
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = display;
        c::set_open( true );
        const auto frame = []() {
            ImGui::NewFrame();
            c::draw();
            ImGui::EndFrame();
        };
        frame();
        frame();
        REQUIRE( select_ui2_craftable_recipe() );
        frame();
        const c::panel_size panel = c::preferred_panel_size( display.x, display.y );
        ImGui::SetWindowPos( "制作", ImVec2( display.x - panel.width, display.y - panel.height ),
                             ImGuiCond_Always );
        frame();
        frame();
        REQUIRE_FALSE( c::row_rects_for_test().empty() );
        const auto last_it = std::ranges::max_element(
                                 c::row_rects_for_test(), std::less<>{},
                                 []( const c::craft_row_rect & r ) {
            return r.rect.y1;
        } );
        const auto last_row = last_it->rect;
        const float click_x = last_row.x1 - 2.0f;
        const float click_y = last_row.y1 - 2.0f;
        io.AddMousePosEvent( click_x, click_y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();

        const auto menu = c::context_menu_state_for_test();
        INFO( "display " << display.x << "x" << display.y );
        REQUIRE( menu.open );
        REQUIRE( menu.valid );
        CHECK( menu.window.x0 >= 0.0f );
        CHECK( menu.window.y0 >= 0.0f );
        CHECK( menu.window.x1 <= display.x + 0.5f );
        CHECK( menu.window.y1 <= display.y + 0.5f );
        CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
        CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );
        REQUIRE( menu.items.size() == 2 );
        for( auto i = std::size_t{ 0 }; i < menu.items.size(); ++i ) {
            const auto &item = menu.items[i];
            CAPTURE( item.action_id );
            CHECK( item.label.find( "直接开始制作" ) == std::string::npos );
            CHECK( item.rect.x0 >= menu.window.x0 - 0.5f );
            CHECK( item.rect.y0 >= menu.window.y0 - 0.5f );
            CHECK( item.rect.x1 <= menu.window.x1 + 0.5f );
            CHECK( item.rect.y1 <= menu.window.y1 + 0.5f );
            CHECK( item.rect.x1 > item.rect.x0 );
            CHECK( item.rect.y1 > item.rect.y0 );
            CHECK_FALSE( item.label.empty() );
            if( i > 0 ) {
                CHECK( item.rect.y0 >= menu.items[i - 1].rect.y1 - 0.5f );
            }
        }
        CHECK( menu.cancel_visible );
        CHECK( menu.cancel_rect.x0 >= menu.window.x0 - 0.5f );
        CHECK( menu.cancel_rect.x1 <= menu.window.x1 + 0.5f );
        CHECK( menu.cancel_rect.y0 >= menu.items.back().rect.y1 - 0.5f );
        CHECK( menu.cancel_rect.y1 <= menu.window.y1 + 0.5f );
        CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );

        REQUIRE( c::handle_key( SDLK_ESCAPE, false, false ) );
        frame();
        frame();
        CHECK_FALSE( c::context_menu_state_for_test().open );
    }
}
#endif
