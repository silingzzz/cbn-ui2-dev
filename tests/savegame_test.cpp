#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "character_id.h"
#include "craft_command.h"
#include "debug.h"
#include "filesystem.h"
#include "game.h"
#include "recipe.h"
#include "state_helpers.h"
#include "world.h"
#include "worldfactory.h"

#include <filesystem>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

TEST_CASE("failed save load blocks saving over the broken save", "[save][load]") {
    clear_all_state();
    g->clear_failed_load_save_block();
    const auto cleanup = on_out_of_scope([]() {
        clear_all_state();
        g->clear_failed_load_save_block();
    });

    const auto fixture_path = fs::path("tests/data/save/broken_load_save/#QnJva2VuU2F2ZQ==.sav");
    const auto world_path = fs::path(g->get_active_world()->info->folder_path());
    const auto save_path = world_path / "#QnJva2VuU2F2ZQ==.sav";
    CHECK(fs::copy_file(fixture_path, save_path, fs::copy_options::overwrite_existing));

    const auto before_load = read_entire_file(save_path.string());
    auto loaded = true;
    const auto debug_message = capture_debugmsg_during([&]() {
        loaded = g->load(save_t::from_save_id("BrokenSave"));
    });

    CHECK_FALSE(loaded);
    CHECK(debug_message.find("Bad save json") != std::string::npos);
    CHECK_FALSE(g->save(false));
    CHECK(read_entire_file(save_path.string()) == before_load);
}

/// "Craft as last time" crashed after save, quit to the main menu and load (#10083).
/// Set a last craft, save, and load. The save does not store the last craft, so the
/// loaded avatar must have no last craft, recipe, batch size or consumed item.
TEST_CASE("clears the last craft when a save loads", "[save][load][crafting]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto previous_id = you.getID();
    const auto previous_name = you.name;
    const auto previous_save_id = you.get_save_id();
    const auto cleanup = on_out_of_scope([previous_id, previous_name, previous_save_id]() {
        clear_all_state();
        auto& avatar = get_avatar();
        avatar.setID(previous_id, true);
        avatar.name = previous_name;
        avatar.set_save_id(previous_save_id);
        *avatar.last_craft = craft_command();
        avatar.lastrecipe = recipe_id::NULL_ID();
        avatar.last_batch = 0;
        avatar.lastconsumed = itype_id::NULL_ID();
        g->clear_failed_load_save_block();
    });

    const auto& rum = recipe_id("brew_rum").obj();
    *you.last_craft = craft_command(&rum, 1, false, &you);
    you.lastrecipe = rum.ident();
    you.last_batch = 1;
    you.lastconsumed = itype_id("2x4");
    REQUIRE(g->save(false));

    REQUIRE(g->load(save_t::from_save_id(you.get_save_id())));

    CHECK(you.last_craft->empty());
    CHECK(you.lastrecipe.is_empty());
    CHECK(you.last_batch == 0);
    CHECK(you.lastconsumed == itype_id("null"));
}

TEST_CASE("manual combat mode is serialized in save data", "[save]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });

    g->manual_combat_mode = true;

    std::ostringstream save_data;
    g->serialize(save_data);

    CHECK(save_data.str().find(R"("manual_combat_mode": true)") != std::string::npos);
}
