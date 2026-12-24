#include <SDL3/SDL_keycode.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "../src/map/map.h"
#include "../src/overmap/overmapbuffer.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_craft.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_trade.h"
#include "catch/catch.hpp"
#include "character.h"
#include "character_id.h"
#include "coordinates.h"
#include "dialogue.h"
#include "effect.h"
#include "faction.h"
#include "game.h"
#include "inventory.h"
#include "item.h"
#include "item_category.h"
#include "map_helpers.h"
#include "mission.h"
#include "npc.h"
#include "npc_favor.h"
#include "npctalk.h"
#include "options_helpers.h"
#include "pimpl.h"
#include "player.h"
#include "player_helpers.h"
#include "skill.h"
#include "state_helpers.h"
#include "string_formatter.h"
#include "string_id.h"
#include "type_id.h"

#include <cstdio>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <vector>

static const efftype_id effect_gave_quest_item("gave_quest_item");
static const efftype_id effect_currently_busy("currently_busy");
static const efftype_id effect_infection("infection");
static const efftype_id effect_infected("infected");

static const trait_id trait_PROF_FED("PROF_FED");
static const trait_id trait_PROF_SWAT("PROF_SWAT");

static auto create_test_talker(const tripoint_bub_ms& talker_pos) -> npc& {
    const string_id<npc_template> test_talker("test_talker");
    const auto model_id = get_map().place_npc(talker_pos, test_talker, true);
    g->load_npcs();

    auto* model_npc = g->find_npc(model_id);
    REQUIRE(model_npc != nullptr);

    for (const trait_id& tr : model_npc->get_mutations()) { model_npc->unset_mutation(tr); }
    model_npc->set_stored_kcal(model_npc->max_stored_kcal());
    model_npc->set_thirst(0);
    model_npc->set_fatigue(0);
    model_npc->remove_effect(efftype_id("sleep"));
    // An ugly hack to prevent NPC falling asleep during testing due to massive fatigue
    model_npc->set_mutation(trait_id("WEB_WEAVER"));

    return *model_npc;
}

static void gen_response_lines(dialogue& d, size_t expected_count) {
    d.gen_responses(d.topic_stack.back());
    for (talk_response& response : d.responses) { response.create_option_line(d, ' '); }
    if (d.responses.size() != expected_count) {
        cata_printf("Test failure in %s\n", d.topic_stack.back().id.c_str());
        for (talk_response& response : d.responses) {
            cata_printf("response: %s\n", response.text.c_str());
        }
    }
    CAPTURE(d.responses);
    REQUIRE(d.responses.size() == expected_count);
}

static auto gen_dynamic_line(dialogue& d) -> std::string {
    std::string challenge = d.dynamic_line(d.topic_stack.back());
    return challenge;
}

static void change_om_type(const std::string& new_type) {
    const auto omt_pos = project_to<coords::omt>(get_player_character().abs_pos());
    ACTIVE_OVERMAP_BUFFER.ter_set(omt_pos, oter_id(new_type));
}

static auto prep_test(dialogue& d) -> npc& {
    clear_vehicles();
    auto& player_character = get_avatar();
    REQUIRE_FALSE(player_character.in_vehicle);

    const auto test_origin =
        tripoint_bub_ms(g_half_mapsize_x, g_half_mapsize_y, player_character.abs_pos().z());
    player_character.setpos(test_origin);

    g->faction_manager_ptr->create_if_needed();

    auto& talker_npc = create_test_talker(player_character.bub_pos() + point(5, 0));

    d.alpha = &player_character;
    d.beta = &talker_npc;

    return talker_npc;
}

TEST_CASE("npc_talk_start", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    d.add_topic("TALK_TEST_START");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
}

TEST_CASE("npc_talk_describe_mission", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    d.add_topic("TALK_DESCRIBE_MISSION");
    std::string d_line = gen_dynamic_line(d);
    CHECK(d_line == "I'm looking for wounded to help.");
}

TEST_CASE("npc_talk_stats", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    avatar& player_character = get_avatar();
    player_character.str_cur = 8;
    player_character.dex_cur = 8;
    player_character.int_cur = 8;
    player_character.per_cur = 8;

    d.add_topic("TALK_TEST_SIMPLE_STATS");
    gen_response_lines(d, 5);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a strength test response.");
    CHECK(d.responses[2].text == "This is a dexterity test response.");
    CHECK(d.responses[3].text == "This is an intelligence test response.");
    CHECK(d.responses[4].text == "This is a perception test response.");
    player_character.str_cur = 6;
    player_character.dex_cur = 6;
    player_character.int_cur = 6;
    player_character.per_cur = 6;
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");

    d.add_topic("TALK_TEST_NEGATED_STATS");
    gen_response_lines(d, 5);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a low strength test response.");
    CHECK(d.responses[2].text == "This is a low dexterity test response.");
    CHECK(d.responses[3].text == "This is a low intelligence test response.");
    CHECK(d.responses[4].text == "This is a low perception test response.");
}

TEST_CASE("npc_talk_skills", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    const skill_id skill("driving");

    avatar& player_character = get_avatar();
    player_character.set_skill_level(skill, 8);

    d.add_topic("TALK_TEST_SIMPLE_SKILLS");
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a driving test response.");

    player_character.set_skill_level(skill, 6);
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");

    d.add_topic("TALK_TEST_NEGATED_SKILLS");
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a low driving test response.");
}

TEST_CASE("npc_talk_wearing_and_trait", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    avatar& player_character = get_avatar();
    for (const trait_id& tr : player_character.get_mutations()) {
        player_character.unset_mutation(tr);
    }

    d.add_topic("TALK_TEST_WEARING_AND_TRAIT");
    gen_response_lines(d, 1);

    CHECK(d.responses[0].text == "This is a basic test response.");
    player_character.toggle_trait(trait_id("ELFA_EARS"));
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a trait test response.");
    CHECK(d.responses[2].text == "This is a short trait test response.");
    player_character.wear_item(item::spawn("badge_marshal"));
    gen_response_lines(d, 4);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a trait test response.");
    CHECK(d.responses[2].text == "This is a short trait test response.");
    CHECK(d.responses[3].text == "This is a wearing test response.");
    talker_npc.toggle_trait(trait_id("ELFA_EARS"));
    gen_response_lines(d, 6);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a trait test response.");
    CHECK(d.responses[2].text == "This is a short trait test response.");
    CHECK(d.responses[3].text == "This is a wearing test response.");
    CHECK(d.responses[4].text == "This is a npc trait test response.");
    CHECK(d.responses[5].text == "This is a npc short trait test response.");
    player_character.toggle_trait(trait_id("ELFA_EARS"));
    talker_npc.toggle_trait(trait_id("ELFA_EARS"));
    player_character.toggle_trait(trait_id("PSYCHOPATH"));
    talker_npc.toggle_trait(trait_id("SAPIOVORE"));
    gen_response_lines(d, 4);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a wearing test response.");
    CHECK(d.responses[2].text == "This is a trait flags test response.");
    CHECK(d.responses[3].text == "This is a npc trait flags test response.");
    player_character.toggle_trait(trait_id("PSYCHOPATH"));
    talker_npc.toggle_trait(trait_id("SAPIOVORE"));
}

TEST_CASE("npc_talk_effect", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    d.add_topic("TALK_TEST_EFFECT");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    talker_npc.add_effect(effect_gave_quest_item, 9999_turns);
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an npc effect test response.");
    player_character.add_effect(effect_gave_quest_item, 9999_turns);
    d.gen_responses(d.topic_stack.back());
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an npc effect test response.");
    CHECK(d.responses[2].text == "This is a player effect test response.");
}

TEST_CASE("npc_talk_service", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    d.add_topic("TALK_TEST_SERVICE");
    player_character.cash = 0;
    talker_npc.add_effect(effect_currently_busy, 9999_turns);
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    player_character.cash = 800;
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a cash test response.");
    talker_npc.remove_effect(effect_currently_busy);
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a cash test response.");
    CHECK(d.responses[2].text == "This is an npc available test response.");
}

TEST_CASE("npc_talk_location", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    change_om_type("pond_swamp_north");
    d.add_topic("TALK_TEST_LOCATION");
    d.gen_responses(d.topic_stack.back());
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    change_om_type("field");
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a om_location_field test response.");
}

TEST_CASE("npc_talk_role", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    d.add_topic("TALK_TEST_NPC_ROLE");
    talker_npc.companion_mission_role_id = "NO_TEST_ROLE";
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    talker_npc.companion_mission_role_id = "TEST_ROLE";
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a nearby role test response.");
}

TEST_CASE("npc_talk_class", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    d.add_topic("TALK_TEST_NPC_CLASS");
    talker_npc.myclass = npc_class_id("NC_NONE");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    talker_npc.myclass = npc_class_id("NC_TEST_CLASS");
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a class test response.");
}

TEST_CASE("npc_talk_allies", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    for (npc* guy : g->allies()) { talk_function::leave(*guy); }
    talk_function::follow(talker_npc);
    d.add_topic("TALK_TEST_NPC_ALLIES");
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a npc allies 1 test response.");
}

TEST_CASE("npc_talk_mind_control_clears_assigned_missions", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    mission* test_mission = nullptr;
    for (const mission_type& some_mission : mission_type::get_all()) {
        if (some_mission.goal == MGOAL_ASSASSINATE) {
            test_mission = mission::reserve_new(some_mission.id, talker_npc.getID());
            break;
        }
    }
    REQUIRE(test_mission != nullptr);

    if (test_mission->get_assigned_player_id() == player_character.getID()) {
        player_character.on_mission_assignment(*test_mission);
    } else {
        test_mission->assign(player_character);
    }
    talker_npc.chatbin.missions_assigned.push_back(test_mission);
    talker_npc.chatbin.mission_selected = test_mission;

    d.add_topic("TALK_MIND_CONTROL");
    CHECK(gen_dynamic_line(d) == "YES, MASTER!");
    CHECK(player_character.get_active_missions().empty());
    CHECK(player_character.get_failed_missions().size() == 1);
    CHECK(player_character.get_failed_missions().front() == test_mission);
    CHECK(talker_npc.chatbin.missions_assigned.empty());
    CHECK(talker_npc.chatbin.mission_selected == nullptr);
    CHECK(talker_npc.is_player_ally());
}

TEST_CASE("npc_talk_rules", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    d.add_topic("TALK_TEST_NPC_RULES");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    talker_npc.rules.engagement = combat_engagement::ALL;
    talker_npc.rules.aim = aim_rule::SPRAY;
    talker_npc.rules.set_flag(ally_rule::use_silent);
    gen_response_lines(d, 4);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a npc engagement rule test response.");
    CHECK(d.responses[2].text == "This is a npc aim rule test response.");
    CHECK(d.responses[3].text == "This is a npc rule test response.");
    talker_npc.rules.clear_flag(ally_rule::use_silent);
}

TEST_CASE("npc_talk_needs", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    d.add_topic("TALK_TEST_NPC_NEEDS");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    talker_npc.set_thirst(90);
    talker_npc.set_stored_kcal(100);
    talker_npc.set_fatigue(static_cast<int>(fatigue_levels::exhausted));
    gen_response_lines(d, 4);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a npc thirst test response.");
    CHECK(d.responses[2].text == "This is a npc hunger test response.");
    CHECK(d.responses[3].text == "This is a npc fatigue test response.");
}

TEST_CASE("npc_talk_mission_goal", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    d.add_topic("TALK_TEST_MISSION_GOAL");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    const std::vector<mission_type>& all_missions = mission_type::get_all();
    bool set_mission = false;
    for (const mission_type& some_mission : all_missions) {
        if (some_mission.goal == MGOAL_ASSASSINATE) {
            mission* assassinate = mission::reserve_new(some_mission.id, talker_npc.getID());
            talker_npc.chatbin.mission_selected = assassinate;
            set_mission = true;
            break;
        }
    }
    CHECK(set_mission);
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a mission goal test response.");
}

TEST_CASE("npc_talk_season", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    const time_point old_calendar = calendar::turn;
    calendar::turn = calendar::start_of_cataclysm;
    d.add_topic("TALK_TEST_SEASON");
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a season spring test response.");
    calendar::turn += calendar::season_length();
    gen_response_lines(d, 4);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a days since Cataclysm 5 test response.");
    CHECK(d.responses[2].text == "This is a season summer test response.");
    CHECK(d.responses[3].text == "This is a days since Cataclysm 20 test response.");
    calendar::turn += calendar::season_length();
    gen_response_lines(d, 6);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a days since Cataclysm 5 test response.");
    CHECK(d.responses[2].text == "This is a days since Cataclysm 20 test response.");
    CHECK(d.responses[3].text == "This is a season autumn test response.");
    CHECK(d.responses[4].text == "This is a days since Cataclysm 35 test response.");
    CHECK(d.responses[5].text == "This is a days since Cataclysm 50 test response.");
    calendar::turn += calendar::season_length();
    gen_response_lines(d, 6);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a days since Cataclysm 5 test response.");
    CHECK(d.responses[2].text == "This is a days since Cataclysm 20 test response.");
    CHECK(d.responses[3].text == "This is a days since Cataclysm 35 test response.");
    CHECK(d.responses[4].text == "This is a season winter test response.");
    CHECK(d.responses[5].text == "This is a days since Cataclysm 50 test response.");
    calendar::turn += calendar::season_length();
    gen_response_lines(d, 6);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a season spring test response.");
    CHECK(d.responses[2].text == "This is a days since Cataclysm 5 test response.");
    CHECK(d.responses[3].text == "This is a days since Cataclysm 20 test response.");
    CHECK(d.responses[4].text == "This is a days since Cataclysm 35 test response.");
    CHECK(d.responses[5].text == "This is a days since Cataclysm 50 test response.");
    calendar::turn = old_calendar;
}

TEST_CASE("npc_talk_time", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    const time_point old_calendar = calendar::turn;
    calendar::turn = sunrise(calendar::turn) + 4_hours;
    d.add_topic("TALK_TEST_TIME");
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a is day test response.");
    calendar::turn = sunset(calendar::turn) + 2_hours;
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a is night test response.");
    calendar::turn = old_calendar;
}

TEST_CASE("npc_talk_switch", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);
    avatar& player_character = get_avatar();

    d.add_topic("TALK_TEST_SWITCH");
    player_character.cash = 1000;
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an switch 1 test response.");
    CHECK(d.responses[2].text == "This is another basic test response.");
    player_character.cash = 100;
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an switch 2 test response.");
    CHECK(d.responses[2].text == "This is another basic test response.");
    player_character.cash = 10;
    gen_response_lines(d, 4);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an switch default 1 test response.");
    CHECK(d.responses[2].text == "This is an switch default 2 test response.");
    CHECK(d.responses[3].text == "This is another basic test response.");
    player_character.cash = 0;
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an switch default 2 test response.");
    CHECK(d.responses[2].text == "This is another basic test response.");
}

TEST_CASE("npc_talk_or", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    d.add_topic("TALK_TEST_OR");
    player_character.cash = 0;
    talker_npc.add_effect(effect_currently_busy, 9999_turns);
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    player_character.toggle_trait(trait_id("ELFA_EARS"));
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an or trait test response.");
}

TEST_CASE("npc_talk_and", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    player_character.toggle_trait(trait_id("ELFA_EARS"));
    d.add_topic("TALK_TEST_AND");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    player_character.cash = 800;
    talker_npc.remove_effect(effect_currently_busy);
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is an and cash, available, trait test response.");
}

TEST_CASE("npc_talk_nested", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    d.add_topic("TALK_TEST_NESTED");
    talker_npc.add_effect(effect_currently_busy, 9999_turns);
    player_character.cash = 0;
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    player_character.cash = 800;
    player_character.int_cur = 11;
    gen_response_lines(d, 2);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a complex nested test response.");
}

TEST_CASE("npc_talk_conditionals", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    avatar& player_character = get_avatar();
    prep_test(d);
    player_character.cash = 800;

    d.add_topic("TALK_TEST_TRUE_FALSE_CONDITIONAL");
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a true/false true response.");
    CHECK(d.responses[2].text == "This is a conditional trial response.");
    talk_response& chosen = d.responses[2];
    bool trial_success = chosen.trial.roll(d);
    CHECK(trial_success == true);
    talk_effect_t& trial_effect = trial_success ? chosen.success : chosen.failure;
    CHECK(trial_effect.next_topic.id == "TALK_TEST_TRUE_CONDITION_NEXT");
    player_character.cash = 0;
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a true/false false response.");
    CHECK(d.responses[2].text == "This is a conditional trial response.");
    chosen = d.responses[2];
    trial_success = chosen.trial.roll(d);
    CHECK(trial_success == false);
    trial_effect = trial_success ? chosen.success : chosen.failure;
    CHECK(trial_effect.next_topic.id == "TALK_TEST_FALSE_CONDITION_NEXT");
}

static auto has_item(Character& p, const std::string& id, int count) -> bool {
    item& old_item = *item::spawn_temporary(id);
    if (old_item.count_by_charges()) {
        return p.has_charges(itype_id(id), count);
    } else {
        return p.has_amount(itype_id(id), count);
    }
}

static auto has_beer_bottle(Character& p, int count) -> bool {
    return has_item(p, "bottle_glass", 1) && has_item(p, "beer", count);
}

static void give_item(Character& p, const std::string& id, int count) {
    for (int i = 0; i < count; i++) { p.i_add(item::spawn(id)); }
}

TEST_CASE("npc_talk_effects_advanced", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    player_character.int_cur = 8;
    player_character.cash = 1000;
    player_character.remove_top_items_with([](detached_ptr<item>&& it) {
        return (it->get_category().get_id() == item_category_id("books")
                || it->get_category().get_id() == item_category_id("food")
                || it->get_category().get_id() == item_category_id("drugs")
                || it->typeId() == itype_id("bottle_glass"))
                 ? detached_ptr<item>()
                 : std::move(it);
    });

    SECTION("basic_has_item") {
        d.add_topic("TALK_TEST_HAS_ITEM");
        gen_response_lines(d, 1);
        CHECK(d.responses[0].text == "This is a basic test response.");
    }

    SECTION("basic_item_repeat") {
        d.add_topic("TALK_TEST_ITEM_REPEAT");
        gen_response_lines(d, 1);
        CHECK(d.responses[0].text == "This is a basic test response.");
    }

    SECTION("add_remove_effect") {
        d.add_topic("TALK_TEST_EFFECTS_CHAREFFECTS");
        gen_response_lines(d, 5);
        // add and remove effect
        REQUIRE_FALSE(player_character.has_effect(effect_infection));
        talk_effect_t& effects = d.responses[1].success;
        effects.apply(d);
        CHECK(player_character.has_effect(effect_infection));
        CHECK(player_character.get_effect_dur(effect_infection) == time_duration::from_turns(10));
        REQUIRE_FALSE(talker_npc.has_effect(effect_infection));
        effects = d.responses[2].success;
        effects.apply(d);
        CHECK(talker_npc.has_effect(effect_infection));
        CHECK(talker_npc.get_effect(effect_infection).is_permanent());
        effects = d.responses[3].success;
        effects.apply(d);
        CHECK_FALSE(player_character.has_effect(effect_infection));
        effects = d.responses[4].success;
        effects.apply(d);
        CHECK_FALSE(talker_npc.has_effect(effect_infection));
    }

    SECTION("add_remove_trait") {
        d.add_topic("TALK_TEST_EFFECTS_CHARTRAIT");
        gen_response_lines(d, 5);
        // add and remove trait
        REQUIRE_FALSE(player_character.has_trait(trait_PROF_FED));
        talk_effect_t& effects = d.responses[1].success;
        effects.apply(d);
        CHECK(player_character.has_trait(trait_PROF_FED));
        REQUIRE_FALSE(talker_npc.has_trait(trait_PROF_FED));
        effects = d.responses[2].success;
        effects.apply(d);
        CHECK(talker_npc.has_trait(trait_PROF_FED));
        effects = d.responses[3].success;
        effects.apply(d);
        CHECK_FALSE(player_character.has_trait(trait_PROF_FED));
        effects = d.responses[4].success;
        effects.apply(d);
        CHECK_FALSE(talker_npc.has_trait(trait_PROF_FED));
    }

    SECTION("buy_and_spend") {
        d.add_topic("TALK_TEST_EFFECTS_BUY_SPEND");
        gen_response_lines(d, 4);
        // buying and spending
        talker_npc.op_of_u.owed = 1000;
        REQUIRE_FALSE(has_beer_bottle(player_character, 2));
        REQUIRE(talker_npc.op_of_u.owed == 1000);
        REQUIRE(player_character.cash == 1000);
        talk_effect_t& effects = d.responses[1].success;
        effects.apply(d);
        CHECK(talker_npc.op_of_u.owed == 500);
        CHECK(has_beer_bottle(player_character, 2));
        REQUIRE_FALSE(has_item(player_character, "bottle_plastic", 1));
        effects = d.responses[2].success;
        effects.apply(d);
        CHECK(has_item(player_character, "bottle_plastic", 1));
        // No price specified means gift
        CHECK(talker_npc.op_of_u.owed == 500);
        effects = d.responses[3].success;
        effects.apply(d);
        // Ecash should NOT be used for trade or to settle a debt
        CHECK(player_character.cash == 500);
        CHECK(talker_npc.op_of_u.owed == 500);
    }

    SECTION("effect_chains") {
        d.add_topic("TALK_TEST_EFFECTS_CHAIN");
        gen_response_lines(d, 2);
        // effect chains
        REQUIRE_FALSE(player_character.has_effect(effect_infected));
        REQUIRE_FALSE(talker_npc.has_effect(effect_infected));
        REQUIRE_FALSE(player_character.has_trait(trait_PROF_SWAT));
        REQUIRE_FALSE(talker_npc.has_trait(trait_PROF_SWAT));
        talk_effect_t& effects = d.responses[1].success;
        effects.apply(d);
        CHECK(player_character.has_effect(effect_infected));
        CHECK(player_character.get_effect_dur(effect_infected) == time_duration::from_turns(10));
        CHECK(talker_npc.has_effect(effect_infected));
        CHECK(talker_npc.get_effect(effect_infected).is_permanent());
        CHECK(player_character.has_trait(trait_PROF_SWAT));
        CHECK(talker_npc.has_trait(trait_PROF_SWAT));
        CHECK(talker_npc.op_of_u.owed == 0);
        CHECK(talker_npc.get_attitude() == NPCATT_KILL);
    }

    SECTION("opinion") {
        d.add_topic("TALK_TEST_EFFECTS_OPINION");
        gen_response_lines(d, 2);
        // opinion changes
        talker_npc.op_of_u = npc_opinion();
        REQUIRE_FALSE(talker_npc.op_of_u.trust);
        REQUIRE_FALSE(talker_npc.op_of_u.fear);
        REQUIRE_FALSE(talker_npc.op_of_u.value);
        REQUIRE_FALSE(talker_npc.op_of_u.anger);
        REQUIRE_FALSE(talker_npc.op_of_u.owed);
        talk_effect_t& effects = d.responses[1].success;
        REQUIRE(effects.opinion.trust == 10);
        effects.apply(d);
        CHECK(talker_npc.op_of_u.trust == 10);
        CHECK(talker_npc.op_of_u.fear == 11);
        CHECK(talker_npc.op_of_u.value == 12);
        CHECK(talker_npc.op_of_u.anger == 13);
        CHECK(talker_npc.op_of_u.owed == 14);
    }

    SECTION("has_item") {
        give_item(player_character, "beer", 2);
        give_item(player_character, "bottle_glass", 1);
        give_item(player_character, "manual_speech", 1);
        give_item(player_character, "dnd_handbook", 1);

        d.add_topic("TALK_TEST_HAS_ITEM");
        gen_response_lines(d, 7);
        CHECK(d.responses[0].text == "This is a repeated item manual_speech test response");
        CHECK(d.responses[0].success.next_topic.item_type == itype_id("manual_speech"));
        CHECK(d.responses[1].text == "This is a basic test response.");
        CHECK(d.responses[2].text == "This is a u_has_item beer test response.");
        CHECK(d.responses[3].text == "This is a u_has_item bottle_glass test response.");
        CHECK(d.responses[4].text == "This is a u_has_items beer test response.");
        CHECK(d.responses[5].text == "This is a u_has_item_category books test response.");
        CHECK(d.responses[6].text == "This is a u_has_item_category books count 2 test response.");
    }

    SECTION("item_repeat") {
        give_item(player_character, "beer", 2);
        give_item(player_character, "bottle_glass", 1);
        give_item(player_character, "manual_speech", 1);
        give_item(player_character, "dnd_handbook", 1);

        d.add_topic("TALK_TEST_ITEM_REPEAT");
        gen_response_lines(d, 8);
        CHECK(d.responses[0].text == "This is a repeated category books, food test response");
        CHECK(d.responses[0].success.next_topic.item_type == itype_id("beer"));
        CHECK(d.responses[1].text == "This is a repeated category books, food test response");
        CHECK(d.responses[1].success.next_topic.item_type == itype_id("dnd_handbook"));
        CHECK(d.responses[2].text == "This is a repeated category books, food test response");
        CHECK(d.responses[2].success.next_topic.item_type == itype_id("manual_speech"));
        CHECK(d.responses[3].text == "This is a repeated category books test response");
        CHECK(d.responses[3].success.next_topic.item_type == itype_id("dnd_handbook"));
        CHECK(d.responses[4].text == "This is a repeated category books test response");
        CHECK(d.responses[4].success.next_topic.item_type == itype_id("manual_speech"));
        CHECK(d.responses[5].text == "This is a repeated item beer, bottle_glass test response");
        CHECK(d.responses[5].success.next_topic.item_type == itype_id("bottle_glass"));
        CHECK(d.responses[6].text == "This is a repeated item beer, bottle_glass test response");
        CHECK(d.responses[6].success.next_topic.item_type == itype_id("beer"));
        CHECK(d.responses[7].text == "This is a basic test response.");
    }

    SECTION("sell_and_consume") {
        give_item(player_character, "beer", 2);
        give_item(player_character, "bottle_glass", 1);
        give_item(player_character, "bottle_plastic", 1);

        // test sell and consume
        d.add_topic("TALK_TEST_EFFECTS_SELL_CONSUME");
        gen_response_lines(d, 5);
        REQUIRE(player_character.cash == 1000);
        REQUIRE(has_item(player_character, "bottle_plastic", 1));
        REQUIRE(has_beer_bottle(player_character, 2));
        REQUIRE(player_character.wield(player_character.i_at(
            player_character.inv_position_by_type(itype_id("bottle_glass")))));
        talk_effect_t& effects = d.responses[1].success;
        effects.apply(d);
        CHECK_FALSE(has_item(player_character, "bottle_plastic", 1));
        CHECK_FALSE(has_item(player_character, "beer", 1));
        CHECK(has_item(talker_npc, "bottle_plastic", 1));
        CHECK(has_item(talker_npc, "beer", 2));
        effects = d.responses[2].success;
        effects.apply(d);
        CHECK_FALSE(has_item(talker_npc, "beer", 2));
        CHECK(has_item(talker_npc, "beer", 1));
        effects = d.responses[3].success;
        effects.apply(d);
        CHECK(has_item(player_character, "beer", 1));
        effects = d.responses[4].success;
        effects.apply(d);
        CHECK(has_item(player_character, "beer", 0));
        CHECK_FALSE(has_item(player_character, "beer", 1));
        // Ecash should NOT be used for trade
        REQUIRE(player_character.cash == 1000);
    }
}

TEST_CASE("npc_talk_combat_commands", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    d.add_topic("TALK_COMBAT_COMMANDS");
    gen_response_lines(d, 10);
    CHECK(d.responses[0].text == "Change your engagement rules…");
    CHECK(d.responses[1].text == "Change your aiming rules…");
    CHECK(d.responses[2].text == "Stick close to me, no matter what.");
    CHECK(d.responses[3].text == "Follow me about four paces away.");
    CHECK(d.responses[4].text == "Don't use ranged weapons anymore.");
    CHECK(d.responses[5].text == "Use only silent weapons.");
    CHECK(d.responses[6].text == "Don't use grenades anymore.");
    CHECK(d.responses[7].text == "Don't worry about shooting an ally.");
    CHECK(d.responses[8].text == "Hold the line: don't move onto obstacles adjacent to me.");
    CHECK(d.responses[9].text == "Never mind.");
}

TEST_CASE("npc_talk_vars", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    d.add_topic("TALK_TEST_VARS");
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a u_add_var test response.");
    CHECK(d.responses[2].text == "This is a npc_add_var test response.");
    talk_effect_t& effects = d.responses[1].success;
    effects.apply(d);
    effects = d.responses[2].success;
    effects.apply(d);
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a u_has_var, u_remove_var test response.");
    CHECK(d.responses[2].text == "This is a npc_has_var, npc_remove_var test response.");
    effects = d.responses[1].success;
    effects.apply(d);
    effects = d.responses[2].success;
    effects.apply(d);
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a u_add_var test response.");
    CHECK(d.responses[2].text == "This is a npc_add_var test response.");
}

TEST_CASE("npc_talk_adjust_vars", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    prep_test(d);

    d.add_topic("TALK_TEST_ADJUST_VARS");

    // At the starting point, the var hasn't been set or adjusted, so it should default to 0.
    gen_response_lines(d, 11);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a u_adjust_var test response that increments by 1.");
    CHECK(d.responses[2].text == "This is a u_adjust_var test response that decrements by 1.");
    CHECK(d.responses[3].text == "This is a npc_adjust_var test response that increments by 1.");
    CHECK(d.responses[4].text == "This is a npc_adjust_var test response that decrements by 1.");
    CHECK(d.responses[5].text == "This is a u_compare_var test response for == 0.");
    CHECK(d.responses[6].text == "This is a u_compare_var test response for <= 0.");
    CHECK(d.responses[7].text == "This is a u_compare_var test response for >= 0.");
    CHECK(d.responses[8].text == "This is a npc_compare_var test response for == 0.");
    CHECK(d.responses[9].text == "This is a npc_compare_var test response for <= 0.");
    CHECK(d.responses[10].text == "This is a npc_compare_var test response for >= 0.");

    // Increment the u and npc vars by 1, so that it has a value of 1.
    talk_effect_t& effects = d.responses[1].success;
    effects.apply(d);
    effects = d.responses[3].success;
    effects.apply(d);

    // Now we're comparing the var, which should be 1, to our condition value which is 0.
    gen_response_lines(d, 11);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a u_adjust_var test response that increments by 1.");
    CHECK(d.responses[2].text == "This is a u_adjust_var test response that decrements by 1.");
    CHECK(d.responses[3].text == "This is a npc_adjust_var test response that increments by 1.");
    CHECK(d.responses[4].text == "This is a npc_adjust_var test response that decrements by 1.");
    CHECK(d.responses[5].text == "This is a u_compare_var test response for != 0.");
    CHECK(d.responses[6].text == "This is a u_compare_var test response for >= 0.");
    CHECK(d.responses[7].text == "This is a u_compare_var test response for > 0.");
    CHECK(d.responses[8].text == "This is a npc_compare_var test response for != 0.");
    CHECK(d.responses[9].text == "This is a npc_compare_var test response for >= 0.");
    CHECK(d.responses[10].text == "This is a npc_compare_var test response for > 0.");

    // Decrement the u and npc vars by 1 twice, so that it has a value of -1.
    effects = d.responses[2].success;
    effects.apply(d);
    effects.apply(d);
    effects = d.responses[4].success;
    effects.apply(d);
    effects.apply(d);

    // Now we're comparing the var, which should be -1, to our condition value which is 0.
    gen_response_lines(d, 11);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a u_adjust_var test response that increments by 1.");
    CHECK(d.responses[2].text == "This is a u_adjust_var test response that decrements by 1.");
    CHECK(d.responses[3].text == "This is a npc_adjust_var test response that increments by 1.");
    CHECK(d.responses[4].text == "This is a npc_adjust_var test response that decrements by 1.");
    CHECK(d.responses[5].text == "This is a u_compare_var test response for != 0.");
    CHECK(d.responses[6].text == "This is a u_compare_var test response for <= 0.");
    CHECK(d.responses[7].text == "This is a u_compare_var test response for < 0.");
    CHECK(d.responses[8].text == "This is a npc_compare_var test response for != 0.");
    CHECK(d.responses[9].text == "This is a npc_compare_var test response for <= 0.");
    CHECK(d.responses[10].text == "This is a npc_compare_var test response for < 0.");
}

TEST_CASE("npc_talk_bionics", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    player_character.clear_bionics();
    talker_npc.clear_bionics();
    d.add_topic("TALK_TEST_BIONICS");
    gen_response_lines(d, 1);
    CHECK(d.responses[0].text == "This is a basic test response.");
    player_character.add_bionic(bionic_id("bio_ads"));
    talker_npc.add_bionic(bionic_id("bio_power_storage"));
    gen_response_lines(d, 3);
    CHECK(d.responses[0].text == "This is a basic test response.");
    CHECK(d.responses[1].text == "This is a u_has_bionics bio_ads test response.");
    CHECK(d.responses[2].text == "This is a npc_has_bionics ANY response.");
}

TEST_CASE("npc_talk_effects", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);
    avatar& player_character = get_avatar();

    // Speaker effects test use cash for simplicity
    player_character.cash = 10000;
    CHECK(player_character.cash == 10000);

    SECTION("simple") {
        d.add_topic("TALK_TEST_SPEAKER_EFFECT_SIMPLE");
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 9500);
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 9000);

        SECTION("simple_conditional") {
            d.add_topic("TALK_TEST_SPEAKER_EFFECT_SIMPLE_CONDITIONAL");
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 8500);
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 8500);
        }
    }

    SECTION("sentinel") {
        d.add_topic("TALK_TEST_SPEAKER_EFFECT_SENTINEL");
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 9500);
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 9500);

        SECTION("sentinel_conditional") {
            d.add_topic("TALK_TEST_SPEAKER_EFFECT_SENTINEL_CONDITIONAL");
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 9000);
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 9000);
        }
    }

    SECTION("compound") {
        d.add_topic("TALK_TEST_SPEAKER_EFFECT_COMPOUND");
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 9000);
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 8000);

        SECTION("compound_conditional") {
            d.add_topic("TALK_TEST_SPEAKER_EFFECT_COMPOUND_CONDITIONAL");
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 6500);
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 6000);
        }
    }

    SECTION("compound_sentinel") {
        d.add_topic("TALK_TEST_SPEAKER_EFFECT_COMPOUND_SENTINEL");
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 9250);
        d.apply_speaker_effects(d.topic_stack.back());
        REQUIRE(player_character.cash == 8750);

        SECTION("sentinel_conditional") {
            d.add_topic("TALK_TEST_SPEAKER_EFFECT_COMPOUND_SENTINEL_CONDITIONAL");
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 8000);
            d.apply_speaker_effects(d.topic_stack.back());
            REQUIRE(player_character.cash == 8000);
        }
    }

    SECTION("change_npc_class") {
        // test change class
        talker_npc.myclass = npc_class_id("NC_TEST_CLASS");
        d.add_topic("TALK_TEST_EFFECTS_NPC_CLASS");
        gen_response_lines(d, 2);
        talk_effect_t& effects = d.responses[1].success;
        effects.apply(d);
        CHECK(talker_npc.myclass == npc_class_id("NC_NONE"));
    }
}

TEST_CASE("npc_talk_effect_change_first_topic", "[npc_talk]") {
    clear_all_state();
    dialogue d;
    npc& talker_npc = prep_test(d);

    d.add_topic("TALK_TEST_CHANGE_FIRST_TOPIC_1");
    gen_response_lines(d, 2);
    talk_effect_t& effect_1 = d.responses[1].success;
    effect_1.apply(d);
    CHECK(talker_npc.chatbin.first_topic == "TALK_TEST_CHANGE_FIRST_TOPIC_2");
    d.add_topic("TALK_TEST_CHANGE_FIRST_TOPIC_2");
    gen_response_lines(d, 2);
    talk_effect_t& effect_2 = d.responses[1].success;
    effect_2.apply(d);
    CHECK(talker_npc.chatbin.first_topic == "TALK_TEST_CHANGE_FIRST_TOPIC_1");
}

#if defined( TILES )

#include "cata_imgui_ui2_all_bindings.h"

namespace
{

/// Throwaway ImGui context for the trade panel key-table regression, matching
/// the helper the gear and item key-table tests use.
struct trade_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    trade_imgui_test_context() {
        if( context == nullptr ) {
            return;
        }
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( 1280.0f, 800.0f );
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        int atlas_width = 0;
        int atlas_height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &atlas_width, &atlas_height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~trade_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    trade_imgui_test_context( const trade_imgui_test_context & ) = delete;
    auto operator=( const trade_imgui_test_context & ) -> trade_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

} // namespace

TEST_CASE("ui2_npc_legacy_popup_scope_nesting_and_restore", "[ui][npc]") {
    clear_all_state();
    const bool was_open = cata_imgui::is_open();
    if( !was_open ) {
        cata_imgui::toggle();
    }
    REQUIRE( cata_imgui::is_open() );

    // Hostile NPC talk_to_u returns early before entering dialogue_window and
    // must not hide the UI2 overlay.
    dialogue d;
    npc &talker_npc = prep_test( d );
    talker_npc.set_attitude( NPCATT_KILL );
    talker_npc.talk_to_u();
    CHECK( cata_imgui::is_open() );

    // Nested scopes (npc_menu -> uilist / talk_to_u -> trade) keep the overlay
    // hidden until the outermost scope exits.
    {
        cata_imgui::legacy_popup_scope npc_menu_gate;
        CHECK_FALSE( cata_imgui::is_open() );
        {
            cata_imgui::legacy_popup_scope talk_gate;
            CHECK_FALSE( cata_imgui::is_open() );
            {
                cata_imgui::legacy_popup_scope trade_gate;
                CHECK_FALSE( cata_imgui::is_open() );
            }
            CHECK_FALSE( cata_imgui::is_open() );
        }
        CHECK_FALSE( cata_imgui::is_open() );
    }
    CHECK( cata_imgui::is_open() );

    // When the overlay starts closed, nested scopes keep it closed on exit.
    cata_imgui::toggle();
    REQUIRE_FALSE( cata_imgui::is_open() );
    {
        cata_imgui::legacy_popup_scope outer_gate;
        {
            cata_imgui::legacy_popup_scope inner_gate;
            CHECK_FALSE( cata_imgui::is_open() );
        }
        CHECK_FALSE( cata_imgui::is_open() );
    }
    CHECK_FALSE( cata_imgui::is_open() );

    if( cata_imgui::is_open() != was_open ) {
        cata_imgui::toggle();
    }
}

TEST_CASE("ui2_missions_tracking_and_session_reset", "[ui][mission]") {
    clear_all_state();
    ui2::reset_session();

    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();

    mission *m1 = nullptr;
    mission *m2 = nullptr;
    for( const mission_type &mt : mission_type::get_all() ) {
        if( mt.goal == MGOAL_FIND_ITEM || mt.goal == MGOAL_ASSASSINATE ) {
            mission *created = mission::reserve_new( mt.id, talker_npc.getID() );
            if( created != nullptr ) {
                if( m1 == nullptr ) {
                    m1 = created;
                } else {
                    m2 = created;
                    break;
                }
            }
        }
    }
    REQUIRE( m1 != nullptr );
    REQUIRE( m2 != nullptr );
    if( m1->get_assigned_player_id() == you.getID() ) {
        you.on_mission_assignment( *m1 );
    } else {
        m1->assign( you );
    }
    if( m2->get_assigned_player_id() == you.getID() ) {
        you.on_mission_assignment( *m2 );
    } else {
        m2->assign( you );
    }

    ui2::shell::open( ui2::shell::panel::missions );
    CHECK( ui2::missions::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::missions );

    // Switching tracked mission updates avatar state immediately while panel remains open.
    CHECK( ui2::missions::track_mission( m2 ) );
    CHECK( you.get_active_mission() == m2 );
    CHECK( ui2::missions::is_open() );

    CHECK( ui2::missions::track_mission( m1 ) );
    CHECK( you.get_active_mission() == m1 );
    CHECK( ui2::missions::is_open() );

    // Session reset closes the missions panel and resets tab selection.
    ui2::missions::set_tab( ui2::missions::tab_kind::completed );
    CHECK( ui2::missions::current_tab() == ui2::missions::tab_kind::completed );
    ui2::reset_session();
    CHECK_FALSE( ui2::missions::is_open() );
    CHECK( ui2::missions::current_tab() == ui2::missions::tab_kind::active );
}

TEST_CASE("ui2_trade_readonly_preview_and_session_reset", "[ui][trade]") {
    clear_all_state();
    ui2::reset_session();

    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.i_add( item::spawn( "bottle_plastic" ) );
    you.i_add( item::spawn( "knife_combat" ) );

    ui2::shell::open( ui2::shell::panel::trade );
    CHECK( ui2::trade::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::trade );

    const std::vector<npc *> nearby = ui2::trade::collect_nearby_tradable_npcs();
    CHECK( std::find( nearby.begin(), nearby.end(), &talker_npc ) != nearby.end() );

    const int owed_before = talker_npc.op_of_u.owed;
    const npc_trading::trade_state preview = ui2::trade::build_preview( talker_npc );
    CHECK( talker_npc.op_of_u.owed == owed_before );
    CHECK( preview.your_balance == owed_before );

    ui2::trade::set_tab( ui2::trade::list_tab::yours );
    CHECK( ui2::trade::current_tab() == ui2::trade::list_tab::yours );
    ui2::reset_session();
    CHECK_FALSE( ui2::trade::is_open() );
    CHECK( ui2::trade::current_tab() == ui2::trade::list_tab::theirs );
}

TEST_CASE("ui2_character_readonly_overview_and_session_reset", "[ui][character]") {
    clear_all_state();
    ui2::reset_session();

    avatar &you = get_avatar();
    ui2::shell::open( ui2::shell::panel::character );
    CHECK( ui2::character::is_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::character );

    const ui2::character::stats_snapshot snap = ui2::character::read_stats_snapshot();
    CHECK( snap.str == you.get_str() );
    CHECK( snap.str_base == you.get_str_base() );
    CHECK( snap.dex == you.get_dex() );
    CHECK( snap.intel == you.get_int() );
    CHECK( snap.per == you.get_per() );
    CHECK( snap.speed == you.get_speed() );
    CHECK( snap.stamina_max == you.get_stamina_max() );

    ui2::character::set_tab( ui2::character::tab_kind::bionics );
    CHECK( ui2::character::current_tab() == ui2::character::tab_kind::bionics );
    ui2::reset_session();
    CHECK_FALSE( ui2::character::is_open() );
    CHECK( ui2::character::current_tab() == ui2::character::tab_kind::stats );
}

TEST_CASE("ui2_trade_interactive_select_and_commit", "[ui][trade]") {
    clear_all_state();
    ui2::reset_session();

    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    talker_npc.i_add( item::spawn( "bottle_plastic" ) );
    you.i_add( item::spawn( "knife_combat" ) );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );

    npc_trading::trade_state state = ui2::trade::build_preview( talker_npc );
    REQUIRE_FALSE( state.theirs.empty() );
    CHECK_FALSE( ui2::trade::has_selected_items( state ) );
    CHECK_FALSE( ui2::trade::can_commit( state, talker_npc ) );

    const int balance_before = state.your_balance;
    REQUIRE( ui2::trade::set_item_selection( state, talker_npc, true, 0, 1 ) );
    CHECK( ui2::trade::has_selected_items( state ) );
    CHECK( state.your_balance <= balance_before );
    CHECK( ui2::trade::can_commit( state, talker_npc ) );

    REQUIRE( ui2::trade::commit_trade( state, talker_npc ) );
    CHECK( ui2::trade::is_open() );
    CHECK( talker_npc.op_of_u.owed == npc_trading::calc_npc_owes_you( state, talker_npc ) );
}

TEST_CASE("ui2_character_interactive_skill_training", "[ui][character]") {
    clear_all_state();
    ui2::reset_session();

    ui2::shell::open( ui2::shell::panel::character );
    REQUIRE( ui2::character::is_open() );

    const skill_id test_skill( "fabrication" );
    const bool before = ui2::character::is_skill_training( test_skill );
    const bool after = ui2::character::toggle_skill_training( test_skill );
    CHECK( after == !before );
    CHECK( ui2::character::is_skill_training( test_skill ) == after );
    CHECK( get_avatar().get_skill_level_object( test_skill ).isTraining() == after );
    CHECK( ui2::character::is_open() );
}

TEST_CASE("ui2_character_interactive_bionics_and_mutations", "[ui][character]") {
    clear_all_state();
    ui2::reset_session();

    avatar &you = get_avatar();
    you.add_bionic( bionic_id( "bio_power_storage" ) );
    const bionic_id flashlight_id( "bio_flashlight" );
    REQUIRE( flashlight_id.is_valid() );
    you.add_bionic( flashlight_id );
    you.set_power_level( you.get_max_power_level() );

    trait_id active_mut = trait_id::NULL_ID();
    for( const mutation_branch &mb : mutation_branch::get_all() ) {
        if( mb.activated && !mb.starts_active && mb.cost == 0 ) {
            active_mut = mb.id;
            break;
        }
    }
    if( !active_mut.is_valid() ) {
        for( const mutation_branch &mb : mutation_branch::get_all() ) {
            if( mb.activated ) {
                active_mut = mb.id;
                break;
            }
        }
    }
    REQUIRE( active_mut.is_valid() );
    you.toggle_trait( active_mut );
    REQUIRE( you.has_trait( active_mut ) );

    ui2::shell::open( ui2::shell::panel::character );
    REQUIRE( ui2::character::is_open() );

    CHECK( ui2::character::toggle_bionic( flashlight_id ) );
    CHECK( you.has_active_bionic( flashlight_id ) );
    CHECK( ui2::character::toggle_bionic( flashlight_id ) );
    CHECK_FALSE( you.has_active_bionic( flashlight_id ) );

    const bool mut_before = you.has_active_mutation( active_mut );
    CHECK( ui2::character::toggle_mutation( active_mut ) );
    CHECK( you.has_active_mutation( active_mut ) == !mut_before );
    CHECK( ui2::character::is_open() );
}

TEST_CASE("ui2_has_pending_deferred_action_aggregates_modules", "[ui][character]") {
    clear_all_state();
    ui2::reset_session();

    CHECK_FALSE( ui2::has_pending_deferred_action() );
    ui2::craft::request_cancel();
    CHECK( ui2::has_pending_deferred_action() );
    CHECK( ui2::craft::take_deferred_cancel() );
    CHECK_FALSE( ui2::has_pending_deferred_action() );
}

TEST_CASE("ui2_shell_standalone_direct_open_and_reset", "[ui][character]") {
    clear_all_state();
    ui2::reset_session();

    CHECK( ui2::shell::is_shell_bar_visible() );
    ui2::character::set_tab( ui2::character::tab_kind::bionics );
    ui2::shell::open_standalone( ui2::shell::panel::character );
    CHECK( ui2::character::is_open() );
    CHECK( ui2::character::current_tab() == ui2::character::tab_kind::bionics );
    CHECK_FALSE( ui2::shell::is_shell_bar_visible() );

    ui2::reset_session();
    CHECK_FALSE( ui2::character::is_open() );
    CHECK( ui2::shell::is_shell_bar_visible() );
}

// ---------------------------------------------------------------------------
// Trade panel key discovery: the bar, the F1 table and the dispatch read one
// catalog and one gate, exactly like the item, pickup and gear panels.
// ---------------------------------------------------------------------------

TEST_CASE( "trade key bar follows target and row context", "[ui][trade]" )
{
    const auto contains = []( const std::string & text, const char *needle ) {
        return text.find( needle ) != std::string::npos;
    };
    const auto in_order = []( const std::string & text,
                              std::initializer_list<const char *> parts ) {
        std::size_t at = 0;
        for( const char *part : parts ) {
            const std::string needle( part );
            const std::size_t found = text.find( needle, at );
            if( found == std::string::npos ) {
                return false;
            }
            at = found + needle.size();
        }
        return true;
    };

    // No target: navigation and row actions are hidden, the panel keys stay.
    const std::string idle = ui2::trade::keybar_text( {} );
    CHECK( contains( idle, "F1 键位表" ) );
    CHECK( contains( idle, "F10 隐藏界面" ) );
    CHECK_FALSE( contains( idle, "↑ 上移" ) );
    CHECK_FALSE( contains( idle, "Space 勾选" ) );
    CHECK_FALSE( contains( idle, "[ 上清单" ) );
    CHECK_FALSE( contains( idle, "L 完整交易" ) );

    // A target with no visible rows: list/tab/handoff keys appear, row actions
    // stay hidden.
    const std::string no_rows = ui2::trade::keybar_text(
    { .has_target = true } );
    CHECK( contains( no_rows, "[ 上清单" ) );
    CHECK( contains( no_rows, "] 下清单" ) );
    CHECK( contains( no_rows, "L 完整交易" ) );
    CHECK_FALSE( contains( no_rows, "↑ 上移" ) );
    CHECK_FALSE( contains( no_rows, "Space 勾选" ) );

    // A selected row with no quantity yet: Space selects it and + raises the
    // quantity, while - and confirm stay hidden.
    const ui2::trade::keybar_context fresh_row{
        .has_target = true,
        .has_rows = true,
        .has_selected_row = true,
        .can_increase = true,
    };
    const std::string fresh_text = ui2::trade::keybar_text( fresh_row );
    CHECK( in_order( fresh_text, { "↑ 上移", "↓ 下移", "Space 勾选", "+ 加量",
                                  "[ 上清单", "] 下清单", "L 完整交易",
                                  "F1 键位表", "F10 隐藏界面" } ) );
    CHECK_FALSE( contains( fresh_text, "- 减量" ) );
    CHECK_FALSE( contains( fresh_text, "Enter 确认" ) );
    CHECK_FALSE( contains( fresh_text, "R 重置" ) );

    // With a quantity selected and a valid deal: decrease, confirm and reset
    // join the bar.
    const ui2::trade::keybar_context active_row{
        .has_target = true,
        .has_rows = true,
        .has_selected_row = true,
        .row_selected = true,
        .can_decrease = true,
        .can_increase = true,
        .can_commit = true,
        .has_selection = true,
    };
    const std::string active_text = ui2::trade::keybar_text( active_row );
    CHECK( contains( active_text, "- 减量" ) );
    CHECK( contains( active_text, "+ 加量" ) );
    CHECK( contains( active_text, "Enter 确认" ) );
    CHECK( contains( active_text, "R 重置" ) );
    CHECK( contains( active_text, "Space 勾选" ) );

    // At the row maximum, + disappears while - and the row stay listed.
    const ui2::trade::keybar_context max_row{
        .has_target = true,
        .has_rows = true,
        .has_selected_row = true,
        .row_selected = true,
        .can_decrease = true,
        .can_commit = true,
        .has_selection = true,
    };
    const std::string max_text = ui2::trade::keybar_text( max_row );
    CHECK( contains( max_text, "- 减量" ) );
    CHECK_FALSE( contains( max_text, "+ 加量" ) );
    CHECK( contains( max_text, "Enter 确认" ) );

    // The open F1 table owns the keyboard: only its own keys remain.
    const std::string help_text = ui2::trade::keybar_text(
    { .has_target = true, .has_rows = true, .has_selected_row = true,
      .row_selected = true, .can_decrease = true, .can_commit = true,
      .has_selection = true, .help_open = true } );
    CHECK( contains( help_text, "F1 键位表" ) );
    CHECK( contains( help_text, "Esc 关闭键位表" ) );
    CHECK_FALSE( contains( help_text, "↑ 上移" ) );
    CHECK_FALSE( contains( help_text, "Space 勾选" ) );
    CHECK_FALSE( contains( help_text, "Enter 确认" ) );

    // A focused text field (the filter box) owns the keys, so only the panel
    // keys remain; F1 stays advertised and dispatched so it really opens the
    // table while the filter has focus.
    const ui2::trade::keybar_context typing_ctx{
        .has_target = true,
        .has_rows = true,
        .has_selected_row = true,
        .row_selected = true,
        .can_decrease = true,
        .can_commit = true,
        .has_selection = true,
        .text_input_focused = true,
    };
    const std::string typing_text = ui2::trade::keybar_text( typing_ctx );
    CHECK( contains( typing_text, "F1 键位表" ) );
    CHECK( contains( typing_text, "F10 隐藏界面" ) );
    CHECK_FALSE( contains( typing_text, "↑ 上移" ) );
    CHECK_FALSE( contains( typing_text, "[ 上清单" ) );
    CHECK_FALSE( contains( typing_text, "Space 勾选" ) );
    CHECK( ui2::trade::key_handles( ui2::trade::key_id::help_keys, typing_ctx ) );
    CHECK( ui2::trade::key_dispatch_effect( ui2::trade::key_id::help_keys, typing_ctx ) ==
           ui2::trade::key_effect::help );
    CHECK_FALSE( ui2::trade::key_handles( ui2::trade::key_id::dismiss, typing_ctx ) );
    CHECK_FALSE( ui2::trade::key_handles( ui2::trade::key_id::item_toggle, typing_ctx ) );
    CHECK_FALSE( ui2::trade::key_handles( ui2::trade::key_id::open_legacy, typing_ctx ) );

    // A focused button or checkbox owns Enter/Space: the bar hides the two
    // activation keys while keeping the rest of the row actions.
    const std::string focused_text = ui2::trade::keybar_text(
    { .has_target = true, .has_rows = true, .has_selected_row = true,
      .row_selected = true, .can_decrease = true, .can_commit = true,
      .has_selection = true, .any_item_focused = true } );
    CHECK( contains( focused_text, "F1 键位表" ) );
    CHECK( contains( focused_text, "- 减量" ) );
    CHECK_FALSE( contains( focused_text, "Space 勾选" ) );
    CHECK_FALSE( contains( focused_text, "Enter 确认" ) );

    // Group order is fixed: every shown entry keeps its catalog position, so a
    // context change can only add or remove rows, never re-shuffle them.
    const std::vector<ui2::trade::key_entry> catalog = ui2::trade::key_catalog();
    std::size_t previous = 0;
    for( const ui2::trade::key_entry &shown : ui2::trade::keybar_entries( active_row ) ) {
        const auto found = std::ranges::find( catalog, shown.id,
                                              &ui2::trade::key_entry::id );
        REQUIRE( found != catalog.end() );
        const auto position = static_cast<std::size_t>(
                                  std::distance( catalog.begin(), found ) );
        CHECK( position >= previous );
        previous = position;
    }
}

TEST_CASE( "trade F1 key table keeps selection quantity and scroll", "[ui][trade]" )
{
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_all_state();
    ui2::reset_session();
    const override_option keybar( "UI2_KEYBAR", "true" );
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    // Forty distinct stacks (two small papers each) so navigation scrolls the
    // list and the selected row still has a quantity above one.
    for( int i = 0; i < 40; ++i ) {
        for( int copy = 0; copy < 2; ++copy ) {
            auto fresh = item::spawn( "paper" );
            fresh->set_var( "trade_kbd_tag", std::to_string( i ) );
            fresh->set_owner( talker_npc );
            talker_npc.i_add( std::move( fresh ) );
        }
    }
    REQUIRE( talker_npc.get_inv().size() >= 26 );
    const npc_trading::trade_state preview = ui2::trade::build_preview( talker_npc );
    REQUIRE( preview.theirs.size() >= 26 );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( ui2::trade::selected_row() == 0 );

    // Navigate far enough that the list really scrolls, otherwise "unchanged"
    // would pass even if the table had reset the view to the top.
    for( int i = 0; i < 25; ++i ) {
        REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    }
    frame();
    frame();
    frame();
    const int selected_before = ui2::trade::selected_row();
    const float scroll_before = ui2::trade::list_scroll_y();
    REQUIRE( selected_before == 25 );
    REQUIRE( scroll_before > 0.0f );
    REQUIRE_FALSE( ui2::trade::keybar_shown_text().empty() );

    // Enter a quantity on the selected row (Space selects up to the row max).
    REQUIRE( ui2::trade::handle_key( SDLK_SPACE, false, false ) );
    const int quantity_before = ui2::trade::selected_quantity();
    REQUIRE( quantity_before > 0 );
    // The keypad aliases adjust the same quantity as the catalog keys.
    REQUIRE( ui2::trade::handle_key( SDLK_KP_MINUS, false, false ) );
    CHECK( ui2::trade::selected_quantity() == quantity_before - 1 );
    REQUIRE( ui2::trade::handle_key( SDLK_KP_PLUS, false, false ) );
    CHECK( ui2::trade::selected_quantity() == quantity_before );
    frame();
    frame();

    // F1 opens the table without touching the selected row, its quantity or
    // the list scroll.
    REQUIRE( ui2::trade::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    CHECK( ui2::trade::keys_help_open() );
    CHECK( ui2::trade::keybar_shown_text().find( "Esc 关闭键位表" ) !=
           std::string::npos );
    CHECK( ui2::trade::selected_row() == selected_before );
    CHECK( ui2::trade::selected_quantity() == quantity_before );
    CHECK( ui2::trade::list_scroll_y() == scroll_before );

    // Esc closes only the table; the panel state survives.
    REQUIRE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::trade::keys_help_open() );
    CHECK( ui2::trade::selected_row() == selected_before );
    CHECK( ui2::trade::selected_quantity() == quantity_before );
    CHECK( ui2::trade::list_scroll_y() == scroll_before );

    // The shared footer row closes the table, then the returning legacy screen
    // raises it again one layer back; drawing consumes the reopen request.
    ui2::trade::activate_key_table_all_bindings();
    CHECK( ui2::trade::all_bindings_pending() );
    frame();
    CHECK_FALSE( ui2::trade::keys_help_open() );
    ui2::trade::reopen_key_table_after_all_bindings();
    CHECK_FALSE( ui2::trade::all_bindings_pending() );
    frame();
    frame();
    CHECK( ui2::trade::keys_help_open() );
    CHECK( ui2::trade::selected_row() == selected_before );
    CHECK( ui2::trade::selected_quantity() == quantity_before );
    CHECK( ui2::trade::list_scroll_y() == scroll_before );
    REQUIRE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::trade::keys_help_open() );

    ui2::trade::set_open( false );
    ui2::shell::close_all();
    ui2::reset_session();
}

TEST_CASE( "trade key bar and dispatch share one predicate", "[ui][trade]" )
{
    ui2::all_bindings::abandon_request();
    const std::vector<ui2::trade::key_entry> catalog = ui2::trade::key_catalog();
    // 13 real keys plus the table-only all-bindings row.
    CHECK( catalog.size() == 14 );
    CHECK( catalog.back().id == ui2::trade::key_id::all_bindings );
    const auto real_keys = static_cast<std::size_t>( std::ranges::count_if(
                               catalog, []( const ui2::trade::key_entry & entry ) {
        return entry.id != ui2::trade::key_id::all_bindings;
    } ) );
    CHECK( real_keys == 13 );

    // The catalog is also the event-layer key map: every real key has one
    // distinct SDL key, and the table-only row has none.
    std::vector<int> sdl_keys;
    for( const ui2::trade::key_entry &entry : catalog ) {
        if( entry.id == ui2::trade::key_id::all_bindings ) {
            CHECK( entry.sdl_key == 0 );
            continue;
        }
        CHECK( entry.sdl_key != 0 );
        CHECK( std::ranges::find( sdl_keys, entry.sdl_key ) == sdl_keys.end() );
        sdl_keys.push_back( entry.sdl_key );
    }
    CHECK( sdl_keys.size() == real_keys );

    const ui2::trade::key_entry footer = ui2::trade::key_table_all_bindings();
    CHECK( footer.id == ui2::trade::key_id::all_bindings );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );

    const ui2::trade::keybar_context contexts[] = {
        {},
        { .has_target = true },
        { .has_target = true, .has_rows = true },
        { .has_target = true, .has_rows = true, .has_selected_row = true,
          .can_increase = true },
        { .has_target = true, .has_rows = true, .has_selected_row = true,
          .row_selected = true, .can_decrease = true, .can_increase = true,
          .can_commit = true, .has_selection = true },
        { .has_target = true, .has_rows = true, .has_selected_row = true,
          .row_selected = true, .can_decrease = true, .can_increase = true,
          .can_commit = true, .has_selection = true, .help_open = true },
        { .has_target = true, .has_rows = true, .has_selected_row = true,
          .row_selected = true, .can_decrease = true, .can_increase = true,
          .can_commit = true, .has_selection = true, .text_input_focused = true },
        { .has_target = true, .has_rows = true, .has_selected_row = true,
          .row_selected = true, .can_decrease = true, .can_increase = true,
          .can_commit = true, .has_selection = true, .any_item_focused = true },
    };
    for( const ui2::trade::keybar_context &context : contexts ) {
        const std::vector<ui2::trade::key_entry> bar =
            ui2::trade::keybar_entries( context );
        for( const ui2::trade::key_entry &entry : catalog ) {
            const bool listed = std::ranges::any_of( bar,
            [&entry]( const ui2::trade::key_entry & shown ) {
                return shown.id == entry.id;
            } );
            // The bar, the gate and the dispatch agree for every catalog row in
            // every context: no second key list can drift from the dispatch.
            CHECK( listed == ui2::trade::key_handles( entry.id, context ) );
            CHECK( listed == ( ui2::trade::key_dispatch_effect( entry.id, context ) !=
                               ui2::trade::key_effect::none ) );
        }
        // The all-bindings row is table-only in every context.
        CHECK( std::ranges::find( bar, ui2::trade::key_id::all_bindings,
                                  &ui2::trade::key_entry::id ) == bar.end() );
    }

    // Closed panel: no key is dispatched.
    ui2::trade::reset_session();
    CHECK_FALSE( ui2::trade::handle_key( SDLK_F1, false, false ) );
    // Open panel: F1 is advertised and dispatched; Esc without the table open
    // is left to the shell.
    ui2::trade::set_open( true );
    CHECK( ui2::trade::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );
    ui2::trade::set_open( false );

    // The footer goes through the shared request; abandoning it clears the
    // pending state without leaving a stale reopen request behind.
    ui2::trade::reset_session();
    ui2::trade::activate_key_table_all_bindings();
    CHECK( ui2::trade::all_bindings_pending() );
    ui2::all_bindings::abandon_request();
    CHECK_FALSE( ui2::trade::all_bindings_pending() );
    ui2::trade::reset_session();
}

TEST_CASE( "trade F1 reaches the panel while the filter owns text input",
           "[ui][trade]" )
{
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_all_state();
    ui2::reset_session();
    const override_option keybar( "UI2_KEYBAR", "true" );
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    auto fresh = item::spawn( "paper" );
    fresh->set_owner( talker_npc );
    talker_npc.i_add( std::move( fresh ) );
    REQUIRE_FALSE( ui2::trade::build_preview( talker_npc ).theirs.empty() );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( ui2::trade::handle_key( SDLK_SPACE, false, false ) );
    const int quantity_before = ui2::trade::selected_quantity();
    REQUIRE( quantity_before > 0 );
    frame();
    frame();

    // Tab to the filter box. This is the real WantTextInput state the event
    // layer sees, not a hand-set flag.
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const auto press_key = [&]( ImGuiKey key ) {
        io.AddKeyEvent( key, true );
        frame();
        io.AddKeyEvent( key, false );
        frame();
    };
    for( int step = 0; step < 32 && !io.WantTextInput; ++step ) {
        press_key( ImGuiKey_Tab );
    }
    REQUIRE( io.WantTextInput );
    const ui2::trade::keybar_context typing = ui2::trade::keybar_context_now();
    CHECK( typing.text_input_focused );
    CHECK( ui2::trade::keybar_shown_text().find( "F1 键位表" ) != std::string::npos );
    CHECK( ui2::trade::keybar_shown_text().find( "Space 勾选" ) == std::string::npos );

    // A letter belongs to the text field, not to the panel's row/action keys.
    CHECK_FALSE( ui2::trade::handle_key( SDLK_R, false, false ) );
    CHECK( ui2::trade::selected_quantity() == quantity_before );
    // Closed-table Esc stays with the field/shell instead of closing the panel.
    CHECK_FALSE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );

    // The event layer now forwards F1 even with WantTextInput set; the
    // panel's own gate dispatches it and opens the table.
    REQUIRE( ui2::trade::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    CHECK( ui2::trade::keys_help_open() );
    CHECK( ui2::trade::keybar_shown_text().find( "Esc 关闭键位表" ) !=
           std::string::npos );
    CHECK( ui2::trade::selected_quantity() == quantity_before );

    ui2::trade::set_open( false );
    ui2::shell::close_all();
    ui2::reset_session();
}

TEST_CASE( "trade Enter and Space defer to focused widgets", "[ui][trade]" )
{
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_all_state();
    ui2::reset_session();
    const override_option keybar( "UI2_KEYBAR", "true" );
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    auto fresh = item::spawn( "paper" );
    fresh->set_owner( talker_npc );
    talker_npc.i_add( std::move( fresh ) );
    REQUIRE_FALSE( ui2::trade::build_preview( talker_npc ).theirs.empty() );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( ui2::trade::handle_key( SDLK_SPACE, false, false ) );
    const int quantity_before = ui2::trade::selected_quantity();
    REQUIRE( quantity_before > 0 );
    frame();
    frame();
    const ui2::trade::keybar_context ready = ui2::trade::keybar_context_now();
    REQUIRE( ready.can_commit );
    REQUIRE_FALSE( ready.any_item_focused );

    // Tab focus onto any real widget (button, selectable, checkbox, tab).
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const auto press_key = [&]( ImGuiKey key ) {
        io.AddKeyEvent( key, true );
        frame();
        io.AddKeyEvent( key, false );
        frame();
    };
    for( int step = 0; step < 64 &&
         !( ImGui::IsAnyItemFocused() && !io.WantTextInput ); ++step ) {
        press_key( ImGuiKey_Tab );
    }
    REQUIRE( ImGui::IsAnyItemFocused() );
    REQUIRE_FALSE( io.WantTextInput );

    const ui2::trade::keybar_context focused = ui2::trade::keybar_context_now();
    CHECK( focused.any_item_focused );
    CHECK_FALSE( ui2::trade::key_handles( ui2::trade::key_id::confirm_trade, focused ) );
    CHECK_FALSE( ui2::trade::key_handles( ui2::trade::key_id::item_toggle, focused ) );
    CHECK( ui2::trade::keybar_shown_text().find( "Enter 确认" ) == std::string::npos );
    CHECK( ui2::trade::keybar_shown_text().find( "Space 勾选" ) == std::string::npos );

    // The keys are left to ImGui so the focused widget activates once, and the
    // panel's selected quantity is not toggled a second time.
    CHECK_FALSE( ui2::trade::handle_key( SDLK_RETURN, false, false ) );
    CHECK_FALSE( ui2::trade::handle_key( SDLK_SPACE, false, false ) );
    CHECK( ui2::trade::selected_quantity() == quantity_before );

    ui2::trade::set_open( false );
    ui2::shell::close_all();
    ui2::reset_session();
}

TEST_CASE( "trade empty list prompt wraps inside the left column", "[ui][trade]" )
{
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_all_state();
    ui2::reset_session();
    const override_option keybar( "UI2_KEYBAR", "false" );

    // Blow up the synthetic test font so the prompt cannot fit on one 240 px
    // line; an unwrapped TextDisabled would extend past the child's right edge.
    ImGui::GetStyle().FontScaleMain = 3.0f;
    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    REQUIRE( ui2::trade::collect_nearby_tradable_npcs().empty() );

    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    ImGuiWindow *list = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window->ParentWindow != nullptr &&
            std::string( window->Name ).find( "trade_npc_list" ) != std::string::npos ) {
            list = window;
            break;
        }
    }
    REQUIRE( list != nullptr );
    CHECK( list->DC.CursorMaxPos.x <= list->WorkRect.Max.x + 1.0f );

    ui2::trade::set_open( false );
    ui2::shell::close_all();
    ui2::reset_session();
}

TEST_CASE( "trade row action catalog is shared by inline controls and context menu",
           "[ui][trade]" )
{
    struct trade_row_action_cleanup {
        ~trade_row_action_cleanup() {
            ui2::trade::set_open( false );
            ui2::shell::close_all();
            ui2::reset_session();
        }
    } cleanup;
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_all_state();
    ui2::reset_session();
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    for( int copy = 0; copy < 2; ++copy ) {
        auto fresh = item::spawn( "paper" );
        fresh->set_var( "trade_row_action_tag", "pair" );
        fresh->set_owner( talker_npc );
        talker_npc.i_add( std::move( fresh ) );
    }
    // Keep the list multi-row so the focused-row snapshot is tested against a
    // non-last row, not just the loop's last iteration.
    auto trailing = item::spawn( "rag" );
    trailing->set_var( "trade_row_action_tag", "tail" );
    trailing->set_owner( talker_npc );
    talker_npc.i_add( std::move( trailing ) );

    int pair_index = -1;
    int pair_visible_index = -1;
    int first_visible_index = -1;
    int last_visible_index = -1;
    int visible_before = 0;
    const npc_trading::trade_state preview = ui2::trade::build_preview( talker_npc );
    for( std::size_t i = 0; i < preview.theirs.size(); ++i ) {
        const item_pricing &ip = preview.theirs[i];
        const int max_qty = ip.charges > 0 ? ip.charges : std::max( ip.count, 1 );
        if( max_qty >= 2 ) {
            pair_index = static_cast<int>( i );
            pair_visible_index = visible_before;
        }
        if( !ip.locs.empty() && ip.locs.front() != nullptr ) {
            if( first_visible_index < 0 ) {
                first_visible_index = static_cast<int>( i );
            }
            last_visible_index = static_cast<int>( i );
            ++visible_before;
        }
    }
    REQUIRE( pair_index >= 0 );
    REQUIRE( pair_visible_index >= 0 );
    REQUIRE( visible_before >= 2 );
    REQUIRE( first_visible_index >= 0 );
    REQUIRE( first_visible_index < last_visible_index );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    const auto check_same_source = []( const std::vector<ui2::trade::row_action_item> &inline_items,
    const std::vector<ui2::trade::row_action_item> &menu_items ) {
        REQUIRE( inline_items.size() == menu_items.size() );
        for( std::size_t i = 0; i < inline_items.size(); ++i ) {
            INFO( "trade row action index " << i );
            CHECK( inline_items[i].id == menu_items[i].id );
            CHECK( inline_items[i].action_id == menu_items[i].action_id );
            CHECK( inline_items[i].label == menu_items[i].label );
            CHECK( inline_items[i].enabled == menu_items[i].enabled );
            CHECK( inline_items[i].reason == menu_items[i].reason );
        }
    };
    frame();
    frame();
    REQUIRE( ui2::trade::selected_row() == 0 );
    const ui2::trade::row_action_query first_query =
        ui2::trade::inline_row_action_query_for_test();
    REQUIRE( first_query.has_row );
    CHECK( first_query.item_index == static_cast<std::size_t>( first_visible_index ) );
    CHECK( first_query.item_index != static_cast<std::size_t>( last_visible_index ) );

    for( int step = 0; step < pair_visible_index; ++step ) {
        REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    }
    frame();
    REQUIRE( ui2::trade::selected_row() == pair_visible_index );
    const ui2::trade::row_action_query zero_query =
        ui2::trade::inline_row_action_query_for_test();
    REQUIRE( zero_query.has_row );
    CHECK( zero_query.item_index == static_cast<std::size_t>( pair_index ) );
    REQUIRE( zero_query.max_quantity >= 2 );
    REQUIRE( zero_query.quantity == 0 );
    const std::vector<ui2::trade::row_action_item> zero_inline =
        ui2::trade::inline_row_actions_for_test();
    const std::vector<ui2::trade::row_action_item> zero_menu =
        ui2::trade::context_menu_row_actions( zero_query );
    check_same_source( zero_inline, zero_menu );
    REQUIRE( zero_inline.size() == 3 );
    CHECK( zero_inline[0].id == ui2::trade::row_action_id::item_toggle );
    CHECK( zero_inline[0].action_id == "item_toggle" );
    CHECK( zero_inline[0].enabled );
    CHECK( zero_inline[1].id == ui2::trade::row_action_id::qty_minus );
    CHECK( zero_inline[1].label == "-" );
    CHECK_FALSE( zero_inline[1].enabled );
    CHECK_FALSE( zero_inline[1].reason.empty() );
    CHECK( zero_inline[2].id == ui2::trade::row_action_id::qty_plus );
    CHECK( zero_inline[2].label == "+" );
    CHECK( zero_inline[2].enabled );

    REQUIRE( ui2::trade::handle_key( SDLK_SPACE, false, false ) );
    frame();
    const ui2::trade::row_action_query max_query =
        ui2::trade::inline_row_action_query_for_test();
    REQUIRE( max_query.quantity == max_query.max_quantity );
    const std::vector<ui2::trade::row_action_item> max_inline =
        ui2::trade::inline_row_actions_for_test();
    const std::vector<ui2::trade::row_action_item> max_menu =
        ui2::trade::context_menu_row_actions( max_query );
    check_same_source( max_inline, max_menu );
    CHECK( max_inline[1].enabled );
    CHECK_FALSE( max_inline[2].enabled );
    CHECK_FALSE( max_inline[2].reason.empty() );

    // The same activation API used by inline controls changes the selection
    // exactly like the old buttons did.
    npc_trading::trade_state state = ui2::trade::build_preview( talker_npc );
    const auto make_query = [&]() {
        return ui2::trade::make_row_action_query( {
            .state = &state,
            .target = &talker_npc,
            .is_theirs = true,
            .item_index = static_cast<std::size_t>( pair_index ),
        } );
    };
    const ui2::trade::row_action_query fresh = make_query();
    REQUIRE( fresh.has_row );
    REQUIRE( fresh.quantity == 0 );
    REQUIRE( ui2::trade::activate_row_action( fresh,
            ui2::trade::row_action_id::item_toggle ) );
    const ui2::trade::row_action_query selected = make_query();
    CHECK( selected.quantity == selected.max_quantity );
    REQUIRE( ui2::trade::activate_row_action( selected,
            ui2::trade::row_action_id::qty_minus ) );
    const ui2::trade::row_action_query decreased = make_query();
    CHECK( decreased.quantity == selected.quantity - 1 );
    REQUIRE( ui2::trade::activate_row_action( decreased,
            ui2::trade::row_action_id::qty_plus ) );
    const ui2::trade::row_action_query restored = make_query();
    CHECK( restored.quantity == selected.quantity );
}

TEST_CASE( "trade row right-click menu shares inline actions and never commits",
           "[ui][trade]" )
{
    struct trade_context_menu_cleanup {
        ~trade_context_menu_cleanup() {
            ui2::trade::set_open( false );
            ui2::shell::close_all();
            ui2::reset_session();
            clear_all_state();
        }
    } cleanup;
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_all_state();
    ui2::reset_session();
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;

    // Give the NPC both a single non-splittable item and a splittable pair, and
    // give the avatar a splittable pair so both tabs can be exercised.
    auto single = item::spawn( "rag" );
    single->set_var( "trade_ctx_tag", "npc_single" );
    single->set_owner( talker_npc );
    talker_npc.i_add( std::move( single ) );
    for( auto copy = 0; copy < 3; ++copy ) {
        auto fresh = item::spawn( "paper" );
        fresh->set_var( "trade_ctx_tag", "npc_pair" );
        fresh->set_owner( talker_npc );
        talker_npc.i_add( std::move( fresh ) );
    }
    for( auto copy = 0; copy < 2; ++copy ) {
        auto ours = item::spawn( "rag" );
        ours->set_var( "trade_ctx_tag", "you_pair" );
        ours->set_owner( you );
        you.i_add( std::move( ours ) );
    }

    const auto count_tagged = []( const Character &who, const std::string &tag ) -> int {
        const auto matches = who.items_with( [&tag]( const item & it ) {
            return it.get_var( "trade_ctx_tag" ) == tag;
        } );
        auto total = 0;
        for( const auto *it : matches ) {
            total += it->count();
        }
        return total;
    };
    const auto npc_single_before = count_tagged( talker_npc, "npc_single" );
    const auto npc_pair_before = count_tagged( talker_npc, "npc_pair" );
    const auto you_pair_before = count_tagged( you, "you_pair" );
    REQUIRE( npc_single_before == 1 );
    REQUIRE( npc_pair_before >= 3 );
    REQUIRE( you_pair_before == 2 );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    auto &io = ImGui::GetIO();
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    const auto find_row_rect = []( int visible_row ) -> ui2::trade::trade_row_rect {
        const auto &rects = ui2::trade::row_rects_for_test();
        const auto found = std::ranges::find( rects, visible_row,
                                              &ui2::trade::trade_row_rect::visible_row );
        REQUIRE( found != rects.end() );
        return *found;
    };
    const auto check_menu_matches_inline = []( const ui2::trade::trade_context_menu_state &menu ) {
        const auto inline_query = ui2::trade::inline_row_action_query_for_test();
        REQUIRE( inline_query.has_row );
        const auto inline_items = ui2::trade::inline_row_actions_for_test();
        const auto shared_items = ui2::trade::context_menu_row_actions( inline_query );
        REQUIRE( menu.items.size() == inline_items.size() );
        REQUIRE( inline_items.size() == shared_items.size() );
        REQUIRE( menu.items.size() == 3 );
        for( auto i = std::size_t{ 0 }; i < inline_items.size(); ++i ) {
            INFO( "trade context menu item index " << i );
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
        CHECK( menu.cancel_visible );
        CHECK( menu.cancel_rect.x1 > menu.cancel_rect.x0 );
        CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );
    };

    frame();
    frame();
    REQUIRE( ui2::trade::selected_row() == 0 );

    // Locate the splittable row in the live visible list so we right-click a
    // non-first row whenever possible.
    auto splittable_row = -1;
    auto single_row = -1;
    const auto preview = ui2::trade::build_preview( talker_npc );
    for( const auto &r : ui2::trade::row_rects_for_test() ) {
        REQUIRE( r.item_index < preview.theirs.size() );
        const auto &ip = preview.theirs[r.item_index];
        const auto max_qty = ip.charges > 0 ? ip.charges : std::max( ip.count, 1 );
        if( max_qty >= 2 && splittable_row < 0 ) {
            splittable_row = r.visible_row;
        } else if( max_qty == 1 && single_row < 0 ) {
            single_row = r.visible_row;
        }
    }
    REQUIRE( splittable_row >= 0 );
    REQUIRE( single_row >= 0 );

    // Move selection away from the splittable row so right click must switch
    // selection first.
    if( ui2::trade::selected_row() == splittable_row ) {
        REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
        frame();
    }
    REQUIRE( ui2::trade::selected_row() != splittable_row );

    const auto split_geom = find_row_rect( splittable_row );
    const auto click_x = ( split_geom.text_rect.x0 + split_geom.text_rect.x1 ) * 0.5f;
    const auto click_y = ( split_geom.text_rect.y0 + split_geom.text_rect.y1 ) * 0.5f;
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    REQUIRE( ui2::trade::selected_row() == splittable_row );
    CHECK( ui2::trade::selected_quantity() == 0 );
    REQUIRE( ui2::trade::context_menu_open() );
    const auto menu = ui2::trade::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
    CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );
    check_menu_matches_inline( menu );
    // Disabled qty_minus stays visible with its shared refusal reason.
    CHECK( menu.items[0].id == ui2::trade::row_action_id::item_toggle );
    CHECK( menu.items[0].enabled );
    CHECK( menu.items[1].id == ui2::trade::row_action_id::qty_minus );
    CHECK_FALSE( menu.items[1].enabled );
    CHECK_FALSE( menu.items[1].reason.empty() );
    CHECK( menu.items[2].id == ui2::trade::row_action_id::qty_plus );
    CHECK( menu.items[2].enabled );

    // Clicking the disabled qty_minus entry has no effect and does not commit.
    click_button( ImGuiMouseButton_Left,
                  ( menu.items[1].rect.x0 + menu.items[1].rect.x1 ) * 0.5f,
                  ( menu.items[1].rect.y0 + menu.items[1].rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_quantity() == 0 );
    CHECK( count_tagged( talker_npc, "npc_pair" ) == npc_pair_before );

    // Clicking the trailing cancel entry closes the menu without changing state.
    click_button( ImGuiMouseButton_Left,
                  ( menu.cancel_rect.x0 + menu.cancel_rect.x1 ) * 0.5f,
                  ( menu.cancel_rect.y0 + menu.cancel_rect.y1 ) * 0.5f );
    CHECK_FALSE( ui2::trade::context_menu_open() );
    CHECK_FALSE( ui2::trade::context_menu_state_for_test().open );
    CHECK( ui2::trade::selected_row() == splittable_row );
    CHECK( ui2::trade::selected_quantity() == 0 );

    // Reopen and click qty_plus: updates quantity, closes menu, never commits.
    click_button( ImGuiMouseButton_Right, click_x, click_y );
    const auto reopened = ui2::trade::context_menu_state_for_test();
    REQUIRE( reopened.open );
    REQUIRE( reopened.items.size() == 3 );
    REQUIRE( reopened.items[2].enabled );
    click_button( ImGuiMouseButton_Left,
                  ( reopened.items[2].rect.x0 + reopened.items[2].rect.x1 ) * 0.5f,
                  ( reopened.items[2].rect.y0 + reopened.items[2].rect.y1 ) * 0.5f );
    CHECK_FALSE( ui2::trade::context_menu_open() );
    CHECK( ui2::trade::selected_quantity() == 1 );
    CHECK( ui2::trade::keybar_context_now().can_commit );
    CHECK( count_tagged( talker_npc, "npc_pair" ) == npc_pair_before );
    CHECK( count_tagged( talker_npc, "npc_single" ) == npc_single_before );

    // Right-clicking the non-splittable row exposes both qty_minus and qty_plus
    // disabled with their refusal reasons, and clicking outside closes cleanly.
    const auto single_geom = find_row_rect( single_row );
    click_button( ImGuiMouseButton_Right,
                  ( single_geom.text_rect.x0 + single_geom.text_rect.x1 ) * 0.5f,
                  ( single_geom.text_rect.y0 + single_geom.text_rect.y1 ) * 0.5f );
    REQUIRE( ui2::trade::selected_row() == single_row );
    const auto single_menu = ui2::trade::context_menu_state_for_test();
    REQUIRE( single_menu.open );
    check_menu_matches_inline( single_menu );
    CHECK( single_menu.items[0].enabled );
    CHECK_FALSE( single_menu.items[1].enabled );
    CHECK_FALSE( single_menu.items[1].reason.empty() );
    CHECK_FALSE( single_menu.items[2].enabled );
    CHECK_FALSE( single_menu.items[2].reason.empty() );
    click_button( ImGuiMouseButton_Left, 4.0f, 4.0f );
    CHECK_FALSE( ui2::trade::context_menu_open() );
    CHECK( ui2::trade::selected_row() == single_row );
    CHECK( count_tagged( talker_npc, "npc_pair" ) == npc_pair_before );
    CHECK( count_tagged( talker_npc, "npc_single" ) == npc_single_before );

    // Switch to the avatar's tab and confirm right click shares the same source.
    ui2::trade::set_tab( ui2::trade::list_tab::yours );
    frame();
    frame();
    REQUIRE_FALSE( ui2::trade::row_rects_for_test().empty() );
    const auto yours_geom = ui2::trade::row_rects_for_test().front();
    click_button( ImGuiMouseButton_Right,
                  ( yours_geom.text_rect.x0 + yours_geom.text_rect.x1 ) * 0.5f,
                  ( yours_geom.text_rect.y0 + yours_geom.text_rect.y1 ) * 0.5f );
    const auto yours_menu = ui2::trade::context_menu_state_for_test();
    REQUIRE( yours_menu.open );
    check_menu_matches_inline( yours_menu );
    CHECK( count_tagged( you, "you_pair" ) == you_pair_before );
}

TEST_CASE( "trade context menu blocks shortcuts and confirm key without committing",
           "[ui][trade]" )
{
    struct trade_context_menu_cleanup {
        ~trade_context_menu_cleanup() {
            ui2::trade::set_open( false );
            ui2::shell::close_all();
            ui2::reset_session();
            clear_all_state();
        }
    } cleanup;
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_all_state();
    ui2::reset_session();
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    // Create 35 distinct rows (each with 2 stacked items so qty_minus/qty_plus
    // can both be exercised) so the list has real scroll offset.
    for( auto i = 0; i < 35; ++i ) {
        for( auto copy = 0; copy < 2; ++copy ) {
            auto fresh = item::spawn( "paper" );
            fresh->set_var( "trade_scroll_row", std::to_string( i ) );
            fresh->set_owner( talker_npc );
            talker_npc.i_add( std::move( fresh ) );
        }
    }
    const auto count_npc_papers = [&]() -> int {
        const auto matches = talker_npc.items_with( []( const item & it ) {
            return !it.get_var( "trade_scroll_row" ).empty();
        } );
        auto total = 0;
        for( const auto *it : matches ) {
            total += it->count();
        }
        return total;
    };
    const auto count_you_papers = [&]() -> int {
        const auto matches = you.items_with( []( const item & it ) {
            return !it.get_var( "trade_scroll_row" ).empty();
        } );
        auto total = 0;
        for( const auto *it : matches ) {
            total += it->count();
        }
        return total;
    };
    const auto npc_papers_before = count_npc_papers();
    const auto you_papers_before = count_you_papers();
    REQUIRE( npc_papers_before >= 70 );
    REQUIRE( you_papers_before == 0 );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    // Scroll down to row 25 and select 1 unit so can_commit is true while both
    // qty_minus and qty_plus remain enabled.
    for( auto i = 0; i < 25; ++i ) {
        REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    }
    frame();
    frame();
    frame();
    const auto selected_before = ui2::trade::selected_row();
    const auto scroll_before = ui2::trade::list_scroll_y();
    REQUIRE( selected_before == 25 );
    REQUIRE( scroll_before > 0.0f );
    REQUIRE( ui2::trade::handle_key( SDLK_EQUALS, false, false ) );
    frame();
    const auto qty_before = ui2::trade::selected_quantity();
    REQUIRE( qty_before == 1 );
    REQUIRE( ui2::trade::keybar_context_now().can_commit );

    const auto &rects = ui2::trade::row_rects_for_test();
    const auto selected_rect = std::ranges::find( rects, selected_before,
                               &ui2::trade::trade_row_rect::visible_row );
    REQUIRE( selected_rect != rects.end() );
    auto &io = ImGui::GetIO();
    const auto click_x = ( selected_rect->text_rect.x0 + selected_rect->text_rect.x1 ) * 0.5f;
    const auto click_y = ( selected_rect->text_rect.y0 + selected_rect->text_rect.y1 ) * 0.5f;
    const auto open_menu = [&]() {
        io.AddMousePosEvent( click_x, click_y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();
        REQUIRE( ui2::trade::context_menu_open() );
        REQUIRE( ui2::trade::context_menu_state_for_test().open );
    };

    open_menu();
    REQUIRE( ui2::trade::context_menu_state_for_test().cursor == 0 );

    // Every letter shortcut and panel action key is swallowed while the menu is
    // open: no commit, no reset, no legacy handoff, no F1 table, no list motion.
    const int blocked_keys[] = {
        SDLK_E, SDLK_W, SDLK_T, SDLK_C, SDLK_D, SDLK_R, SDLK_L,
        SDLK_SPACE, SDLK_MINUS, SDLK_EQUALS, SDLK_KP_MINUS, SDLK_KP_PLUS,
        SDLK_LEFTBRACKET, SDLK_RIGHTBRACKET, SDLK_F1,
    };
    for( const auto key : blocked_keys ) {
        INFO( "blocked trade menu key " << key );
        CHECK( ui2::trade::handle_key( key, false, false ) );
        CHECK( ui2::trade::context_menu_state_for_test().open );
        CHECK( ui2::trade::selected_row() == selected_before );
        CHECK( ui2::trade::selected_quantity() == qty_before );
        CHECK( ui2::trade::list_scroll_y() == scroll_before );
        CHECK_FALSE( ui2::trade::keys_help_open() );
        CHECK_FALSE( ui2::trade::has_deferred_action() );
        CHECK( count_npc_papers() == npc_papers_before );
        CHECK( count_you_papers() == you_papers_before );
    }
    const char *blocked_texts[] = { "E", "e", "W", "T", "C", "D", "r", "l", "a", "1" };
    for( const auto *typed : blocked_texts ) {
        INFO( "blocked trade menu text " << typed );
        CHECK( ui2::trade::handle_text( typed ) );
        CHECK( ui2::trade::context_menu_state_for_test().open );
        CHECK( ui2::trade::selected_row() == selected_before );
        CHECK( ui2::trade::selected_quantity() == qty_before );
        CHECK( ui2::trade::list_scroll_y() == scroll_before );
        CHECK( count_npc_papers() == npc_papers_before );
        CHECK( count_you_papers() == you_papers_before );
    }
    CHECK( ui2::trade::handle_wheel( -1.0f ) );
    CHECK( ui2::trade::context_menu_state_for_test().open );
    CHECK( ui2::trade::selected_row() == selected_before );
    CHECK( ui2::trade::list_scroll_y() == scroll_before );
    frame();

    // Up/Down navigate only menu items (0 -> 1 -> 2 -> 3 cancel) without moving
    // the trade list or scrolling it.
    REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::trade::context_menu_state_for_test().cursor == 1 );
    CHECK( ui2::trade::selected_row() == selected_before );
    CHECK( ui2::trade::list_scroll_y() == scroll_before );
    REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::trade::context_menu_state_for_test().cursor == 2 );
    REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::trade::context_menu_state_for_test().cursor == 3 );
    REQUIRE( ui2::trade::handle_key( SDLK_UP, false, false ) );
    frame();
    CHECK( ui2::trade::context_menu_state_for_test().cursor == 2 );
    REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::trade::context_menu_state_for_test().cursor == 3 );

    // Confirming Enter on the cancel entry closes only the menu and NEVER
    // triggers trade commit even though can_commit is true.
    REQUIRE( ui2::trade::handle_key( SDLK_RETURN, false, false ) );
    CHECK( ui2::trade::handle_text( "\r" ) );
    frame();
    frame();
    CHECK_FALSE( ui2::trade::context_menu_open() );
    CHECK( ui2::trade::is_open() );
    CHECK( ui2::trade::selected_row() == selected_before );
    CHECK( ui2::trade::selected_quantity() == qty_before );
    CHECK( ui2::trade::list_scroll_y() == scroll_before );
    CHECK( count_npc_papers() == npc_papers_before );
    CHECK( count_you_papers() == you_papers_before );

    // Confirming KP_ENTER on a row action (qty_plus) executes only the row
    // action and still never commits the trade.
    open_menu();
    REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    frame();
    REQUIRE( ui2::trade::context_menu_state_for_test().cursor == 2 );
    REQUIRE( ui2::trade::handle_key( SDLK_KP_ENTER, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::trade::context_menu_open() );
    CHECK( ui2::trade::selected_quantity() == qty_before + 1 );
    CHECK( count_npc_papers() == npc_papers_before );
    CHECK( count_you_papers() == you_papers_before );

    // Escape prioritizes closing only the context menu and preserves selection,
    // quantity and scroll position without closing the trade panel.
    open_menu();
    REQUIRE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::trade::context_menu_open() );
    CHECK_FALSE( ui2::trade::context_menu_state_for_test().open );
    CHECK( ui2::trade::is_open() );
    CHECK( ui2::trade::selected_row() == selected_before );
    CHECK( ui2::trade::selected_quantity() == qty_before + 1 );
    CHECK( ui2::trade::list_scroll_y() == scroll_before );
    CHECK( count_npc_papers() == npc_papers_before );
    CHECK( count_you_papers() == you_papers_before );

    // Once closed, normal list navigation resumes.
    REQUIRE( ui2::trade::handle_key( SDLK_DOWN, false, false ) );
    frame();
    CHECK( ui2::trade::selected_row() == selected_before + 1 );
}

TEST_CASE( "trade context menu clamps inside 1920x1080 and 1366x768 displays",
           "[ui][trade]" )
{
    struct trade_context_menu_cleanup {
        ~trade_context_menu_cleanup() {
            ui2::trade::set_open( false );
            ui2::shell::close_all();
            ui2::reset_session();
            clear_all_state();
        }
    } cleanup;

    const ImVec2 displays[] = { ImVec2( 1920.0f, 1080.0f ), ImVec2( 1366.0f, 768.0f ) };
    for( const auto display : displays ) {
        trade_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        auto &io = ImGui::GetIO();
        io.DisplaySize = display;

        clear_all_state();
        ui2::reset_session();
        dialogue d;
        npc &talker_npc = prep_test( d );
        avatar &you = get_avatar();
        talker_npc.setpos( you.bub_pos() + tripoint_east );
        talker_npc.op_of_u.owed = 100000;
        for( auto i = 0; i < 30; ++i ) {
            auto fresh = item::spawn( "paper" );
            fresh->set_var( "trade_bounds_row", std::to_string( i ) );
            fresh->set_owner( talker_npc );
            talker_npc.i_add( std::move( fresh ) );
        }

        ui2::shell::open( ui2::shell::panel::trade );
        REQUIRE( ui2::trade::is_open() );
        const auto frame = []() {
            ImGui::NewFrame();
            ui2::trade::draw();
            ImGui::EndFrame();
        };
        frame();
        frame();

        // Pin the trade window flush with the bottom-right display corner so
        // right-clicking the last visible row's right edge forces clamping on
        // both axes.
        ImGui::SetWindowPos( "交易 (实时交互)###ui2_trade_window",
                             ImVec2( display.x - 940.0f, display.y - 560.0f ),
                             ImGuiCond_Always );
        frame();
        frame();

        REQUIRE_FALSE( ui2::trade::row_rects_for_test().empty() );
        const auto last_row = ui2::trade::row_rects_for_test().back().rect;
        const auto click_x = last_row.x1 - 2.0f;
        const auto click_y = last_row.y1 - 2.0f;
        io.AddMousePosEvent( click_x, click_y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();

        const auto menu = ui2::trade::context_menu_state_for_test();
        INFO( "display " << display.x << "x" << display.y );
        REQUIRE( menu.open );
        REQUIRE( menu.valid );
        CHECK( menu.window.x0 >= 0.0f );
        CHECK( menu.window.y0 >= 0.0f );
        CHECK( menu.window.x1 <= display.x + 0.5f );
        CHECK( menu.window.y1 <= display.y + 0.5f );
        CHECK( menu.pointer.x0 == Approx( click_x ).margin( 1.0f ) );
        CHECK( menu.pointer.y0 == Approx( click_y ).margin( 1.0f ) );
        REQUIRE( menu.items.size() == 3 );
        for( auto i = std::size_t{ 0 }; i < menu.items.size(); ++i ) {
            const auto &item = menu.items[i];
            CAPTURE( item.action_id );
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

        REQUIRE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );
        frame();
        frame();
        CHECK_FALSE( ui2::trade::context_menu_state_for_test().open );
    }
}

TEST_CASE( "trade right-click menu preserves left-click selection and quantity controls",
           "[ui][trade]" )
{
    struct trade_context_menu_cleanup {
        ~trade_context_menu_cleanup() {
            ui2::trade::set_open( false );
            ui2::shell::close_all();
            ui2::reset_session();
            clear_all_state();
        }
    } cleanup;
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    clear_all_state();
    ui2::reset_session();
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    for( auto row = 0; row < 3; ++row ) {
        for( auto copy = 0; copy < 3; ++copy ) {
            auto fresh = item::spawn( "paper" );
            fresh->set_var( "trade_left_row", std::to_string( row ) );
            fresh->set_owner( talker_npc );
            talker_npc.i_add( std::move( fresh ) );
        }
    }

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    auto &io = ImGui::GetIO();
    const auto click_button = [&]( ImGuiMouseButton button, float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( button, true );
        frame();
        io.AddMouseButtonEvent( button, false );
        frame();
    };
    const auto find_row_rect = []( int visible_row ) -> ui2::trade::trade_row_rect {
        const auto &rects = ui2::trade::row_rects_for_test();
        const auto found = std::ranges::find( rects, visible_row,
                                              &ui2::trade::trade_row_rect::visible_row );
        REQUIRE( found != rects.end() );
        return *found;
    };

    frame();
    frame();
    REQUIRE( ui2::trade::selected_row() == 0 );
    REQUIRE( ui2::trade::row_rects_for_test().size() >= 3 );

    // Plain left click selects row 2 without opening the menu or changing qty.
    const auto row_two = find_row_rect( 2 );
    click_button( ImGuiMouseButton_Left,
                  ( row_two.text_rect.x0 + row_two.text_rect.x1 ) * 0.5f,
                  ( row_two.text_rect.y0 + row_two.text_rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_row() == 2 );
    CHECK( ui2::trade::selected_quantity() == 0 );
    CHECK_FALSE( ui2::trade::context_menu_open() );

    // Double click selects row 1 without opening the menu or changing qty.
    const auto row_one = find_row_rect( 1 );
    const auto row_one_x = ( row_one.text_rect.x0 + row_one.text_rect.x1 ) * 0.5f;
    const auto row_one_y = ( row_one.text_rect.y0 + row_one.text_rect.y1 ) * 0.5f;
    click_button( ImGuiMouseButton_Left, row_one_x, row_one_y );
    click_button( ImGuiMouseButton_Left, row_one_x, row_one_y );
    CHECK( ui2::trade::selected_row() == 1 );
    CHECK( ui2::trade::selected_quantity() == 0 );
    CHECK_FALSE( ui2::trade::context_menu_open() );

    // Inline + / - buttons and checkbox continue to adjust quantity directly.
    const auto preview = ui2::trade::build_preview( talker_npc );
    const auto split_it = std::ranges::find_if( ui2::trade::row_rects_for_test(),
    []( const ui2::trade::trade_row_rect & r ) {
        return r.plus_rect.x1 > r.plus_rect.x0 && r.minus_rect.x1 > r.minus_rect.x0;
    } );
    REQUIRE( split_it != ui2::trade::row_rects_for_test().end() );
    const auto split_row = *split_it;
    REQUIRE( split_row.item_index < preview.theirs.size() );
    const auto &split_ip = preview.theirs[split_row.item_index];
    const auto expected_max = split_ip.charges > 0 ? split_ip.charges :
                              std::max( split_ip.count, 1 );
    REQUIRE( expected_max >= 2 );
    REQUIRE( split_row.checkbox_rect.x1 > split_row.checkbox_rect.x0 );
    click_button( ImGuiMouseButton_Left,
                  ( split_row.plus_rect.x0 + split_row.plus_rect.x1 ) * 0.5f,
                  ( split_row.plus_rect.y0 + split_row.plus_rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_row() == split_row.visible_row );
    CHECK( ui2::trade::selected_quantity() == 1 );
    CHECK_FALSE( ui2::trade::context_menu_open() );

    click_button( ImGuiMouseButton_Left,
                  ( split_row.plus_rect.x0 + split_row.plus_rect.x1 ) * 0.5f,
                  ( split_row.plus_rect.y0 + split_row.plus_rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_quantity() == 2 );

    click_button( ImGuiMouseButton_Left,
                  ( split_row.minus_rect.x0 + split_row.minus_rect.x1 ) * 0.5f,
                  ( split_row.minus_rect.y0 + split_row.minus_rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_quantity() == 1 );

    // Checkbox toggles the row off (qty -> 0) and back to max.
    click_button( ImGuiMouseButton_Left,
                  ( split_row.checkbox_rect.x0 + split_row.checkbox_rect.x1 ) * 0.5f,
                  ( split_row.checkbox_rect.y0 + split_row.checkbox_rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_quantity() == 0 );
    click_button( ImGuiMouseButton_Left,
                  ( split_row.checkbox_rect.x0 + split_row.checkbox_rect.x1 ) * 0.5f,
                  ( split_row.checkbox_rect.y0 + split_row.checkbox_rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_quantity() == expected_max );

    // Right click opens the menu and Escape returns cleanly to left-click use.
    const auto row_zero = find_row_rect( 0 );
    click_button( ImGuiMouseButton_Right,
                  ( row_zero.text_rect.x0 + row_zero.text_rect.x1 ) * 0.5f,
                  ( row_zero.text_rect.y0 + row_zero.text_rect.y1 ) * 0.5f );
    REQUIRE( ui2::trade::context_menu_open() );
    CHECK( ui2::trade::selected_row() == 0 );
    REQUIRE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( ui2::trade::context_menu_open() );
    click_button( ImGuiMouseButton_Left,
                  ( row_two.text_rect.x0 + row_two.text_rect.x1 ) * 0.5f,
                  ( row_two.text_rect.y0 + row_two.text_rect.y1 ) * 0.5f );
    CHECK( ui2::trade::selected_row() == 2 );
    CHECK_FALSE( ui2::trade::context_menu_open() );
}

TEST_CASE( "trade frame right click row across child panes renders context menu",
           "[ui][trade]" )
{
    struct trade_pane_cleanup {
        ~trade_pane_cleanup() {
            ui2::trade::set_legacy_trade_opener_for_test( nullptr );
            ui2::trade::set_open( false );
            ui2::shell::close_all();
            ui2::reset_session();
            clear_all_state();
        }
    } cleanup;
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_all_state();
    ui2::reset_session();
    const override_option keybar( "UI2_KEYBAR", "true" );
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    for( int row = 0; row < 3; ++row ) {
        for( int copy = 0; copy < 2; ++copy ) {
            auto fresh = item::spawn( "paper" );
            fresh->set_var( "trade_pane_row", std::to_string( row ) );
            fresh->set_owner( talker_npc );
            talker_npc.i_add( std::move( fresh ) );
        }
    }
    for( int copy = 0; copy < 2; ++copy ) {
        auto ours = item::spawn( "rag" );
        ours->set_var( "trade_pane_ours", "pair" );
        ours->set_owner( you );
        you.i_add( std::move( ours ) );
    }

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    const auto find_window = []( const char *needle ) {
        if( ImGui::GetCurrentContext() == nullptr ) {
            return false;
        }
        for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
            if( window != nullptr &&
                std::string( window->Name ).find( needle ) != std::string::npos ) {
                return true;
            }
        }
        return false;
    };
    frame();
    frame();
    REQUIRE( find_window( "trade_npc_list" ) );
    REQUIRE( find_window( "trade_detail" ) );
    REQUIRE( ui2::trade::row_rects_for_test().size() >= 2 );
    REQUIRE( ui2::trade::selected_row() == 0 );

    auto &io = ImGui::GetIO();
    const auto click_right = [&]( float x, float y ) {
        io.AddMousePosEvent( x, y );
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
        frame();
        io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );
        frame();
        frame();
    };
    const ui2::trade::trade_row_rect row = ui2::trade::row_rects_for_test()[1];
    REQUIRE( row.visible_row == 1 );
    click_right( ( row.text_rect.x0 + row.text_rect.x1 ) * 0.5f,
                 ( row.text_rect.y0 + row.text_rect.y1 ) * 0.5f );
    REQUIRE( ui2::trade::selected_row() == row.visible_row );
    REQUIRE( ui2::trade::context_menu_open() );
    const ui2::trade::trade_context_menu_state &menu =
        ui2::trade::context_menu_state_for_test();
    REQUIRE( menu.open );
    REQUIRE( menu.valid );
    REQUIRE( menu.items.size() == 3 );
    CHECK( menu.window.x1 > menu.window.x0 );
    CHECK( menu.window.y1 > menu.window.y0 );
    CHECK( menu.cancel_visible );
    CHECK( menu.cancel_rect.x1 > menu.cancel_rect.x0 );
    CHECK( menu.cancel_rect.y1 > menu.cancel_rect.y0 );
    for( const ui2::trade::context_menu_item_state &item : menu.items ) {
        CHECK_FALSE( item.label.empty() );
        CHECK( item.rect.x1 > item.rect.x0 );
        CHECK( item.rect.y1 > item.rect.y0 );
    }

    // Escape closes the first menu cleanly, then switch to the avatar tab,
    // redraw both panes and repeat the right-click.
    REQUIRE( ui2::trade::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    REQUIRE_FALSE( ui2::trade::context_menu_open() );
    ui2::trade::set_tab( ui2::trade::list_tab::yours );
    frame();
    frame();
    REQUIRE_FALSE( ui2::trade::row_rects_for_test().empty() );
    const ui2::trade::trade_row_rect yours = ui2::trade::row_rects_for_test().front();
    click_right( ( yours.text_rect.x0 + yours.text_rect.x1 ) * 0.5f,
                 ( yours.text_rect.y0 + yours.text_rect.y1 ) * 0.5f );
    REQUIRE( ui2::trade::context_menu_open() );
    const ui2::trade::trade_context_menu_state &yours_menu =
        ui2::trade::context_menu_state_for_test();
    REQUIRE( yours_menu.open );
    REQUIRE( yours_menu.items.size() == 3 );
    CHECK( yours_menu.cancel_rect.x1 > yours_menu.cancel_rect.x0 );
}

TEST_CASE( "trade open legacy button click enters deferred legacy path",
           "[ui][trade]" )
{
    struct trade_legacy_button_cleanup {
        ~trade_legacy_button_cleanup() {
            ui2::trade::set_legacy_trade_opener_for_test( nullptr );
            ui2::trade::set_open( false );
            ui2::shell::close_all();
            ui2::reset_session();
            clear_all_state();
        }
    } cleanup;
    trade_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    clear_all_state();
    ui2::reset_session();
    const override_option keybar( "UI2_KEYBAR", "true" );
    dialogue d;
    npc &talker_npc = prep_test( d );
    avatar &you = get_avatar();
    talker_npc.setpos( you.bub_pos() + tripoint_east );
    talker_npc.op_of_u.owed = 100000;
    auto fresh = item::spawn( "paper" );
    fresh->set_owner( talker_npc );
    talker_npc.i_add( std::move( fresh ) );

    ui2::shell::open( ui2::shell::panel::trade );
    REQUIRE( ui2::trade::is_open() );
    const auto frame = []() {
        ImGui::NewFrame();
        ui2::trade::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    const ui2::trade::context_menu_rect button =
        ui2::trade::open_legacy_button_rect_for_test();
    REQUIRE( button.x1 > button.x0 );
    REQUIRE( button.y1 > button.y0 );
    auto &io = ImGui::GetIO();
    io.AddMousePosEvent( ( button.x0 + button.x1 ) * 0.5f,
                         ( button.y0 + button.y1 ) * 0.5f );
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, true );
    frame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Left, false );
    frame();
    frame();
    REQUIRE( ui2::trade::has_deferred_action() );
    CHECK( ui2::trade::is_open() );
    CHECK_FALSE( ui2::trade::context_menu_open() );

    static int opened = 0;
    opened = 0;
    ui2::trade::set_legacy_trade_opener_for_test( []() {
        ++opened;
    } );
    REQUIRE( ui2::trade::take_deferred_action() );
    CHECK( opened == 1 );
    CHECK_FALSE( ui2::trade::has_deferred_action() );
    CHECK( ui2::trade::is_open() );
}
#endif
