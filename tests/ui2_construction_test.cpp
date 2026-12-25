#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include "avatar.h"
#include "calendar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_construction.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "construction.h"
#include "construction_group.h"
#include "game.h"
#include "item.h"
#include "language.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mod_manager.h"
#include "options.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "translations.h"
#include "type_id.h"
#include "ui2_runtime_fixture.h"
#include "uistate.h"

namespace
{

namespace con_ui = ui2::construction;

const auto group_build_crate = construction_group_str_id( "build_crate" );
const auto group_nanofab = construction_group_str_id( "place_nanofab_portable" );
const auto cat_furn = construction_category_id( "FURN" );
const auto cat_workshop = construction_category_id( "WORKSHOP" );
const auto skill_fabrication = skill_id( "fabrication" );

struct language_test_scope {
    std::string saved_option;
    std::string saved_effective;

    explicit language_test_scope( const std::string &lang_id )
        : saved_option( get_option<std::string>( "USE_LANG" ) )
        , saved_effective( get_language().id ) {
        get_options().get_option( "USE_LANG" ).setValue( lang_id );
        set_language();
    }

    ~language_test_scope() {
        // The fallback language id "en" is not a selectable option value; use
        // en_US to reload the English catalog before restoring the raw option.
        const std::string restore_lang = saved_effective == "en" ? "en_US" : saved_effective;
        get_options().get_option( "USE_LANG" ).setValue( restore_lang );
        set_language();
        get_options().get_option( "USE_LANG" ).setValue( saved_option );
    }

    language_test_scope( const language_test_scope & ) = delete;
    auto operator=( const language_test_scope & ) -> language_test_scope & = delete;
};

struct construction_test_scope {
    time_point saved_turn;
    std::set<construction_group_str_id> saved_favorites;
    construction_group_str_id saved_last_construction;

    construction_test_scope()
        : saved_turn( calendar::turn )
        , saved_favorites( uistate.favorite_construct_recipes )
        , saved_last_construction( uistate.last_construction ) {
        reset_ui();
        clear_all_state();
        clear_map();
        avatar &you = get_avatar();
        you.setpos( tripoint_bub_ms( 60, 60, 0 ) );
        clear_character( you );
        map &here = get_map();
        for( const tripoint_bub_ms &p : here.points_in_radius( you.bub_pos(), 2 ) ) {
            here.ter_set( p, t_floor );
            here.furn_set( p, f_null );
            here.i_clear( p );
            here.remove_trap( p );
        }
        // Ensure bright daytime and freshly built map/light cache.
        set_time( calendar::turn_zero + 12_hours );
        here.invalidate_map_cache( 0 );
        here.build_map_cache( 0, true );
        you.invalidate_crafting_inventory();
    }

    ~construction_test_scope() {
        reset_ui();
        uistate.favorite_construct_recipes = saved_favorites;
        uistate.last_construction = saved_last_construction;
        set_time( saved_turn );
    }

    static auto reset_ui() -> void {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        con_ui::set_placement_handler_for_test( {} );
        con_ui::set_open( false );
        con_ui::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
    }

    construction_test_scope( const construction_test_scope & ) = delete;
    auto operator=( const construction_test_scope & ) -> construction_test_scope & = delete;
};

auto add_item_to_avatar( const char *id, int count = 1 ) -> void
{
    avatar &you = get_avatar();
    map &here = get_map();
    const auto it_id = itype_id( id );
    if( item::count_by_charges( it_id ) ) {
        here.add_item( you.bub_pos(), item::spawn( it_id, calendar::turn, count ) );
    } else {
        for( auto i = 0; i < count; ++i ) {
            here.add_item( you.bub_pos(), item::spawn( it_id ) );
        }
    }
    you.invalidate_crafting_inventory();
}

auto select_group_in_list( const construction_group_str_id &target ) -> int
{
    const auto groups = con_ui::visible_groups();
    for( auto idx = 0; idx < static_cast<int>( groups.size() ); ++idx ) {
        if( groups[static_cast<std::size_t>( idx )] == target ) {
            while( con_ui::selected_row() < idx ) {
                REQUIRE( con_ui::handle_key( SDLK_DOWN, false, false ) );
            }
            while( con_ui::selected_row() > idx ) {
                REQUIRE( con_ui::handle_key( SDLK_UP, false, false ) );
            }
            REQUIRE( con_ui::selected_group() == target );
            return idx;
        }
    }
    FAIL( "Target construction group not found in visible list: " << target.str() );
    return -1;
}

} // namespace

TEST_CASE( "ui2 construction category tabs and search filter",
           "[ui][ui2_construction]" )
{
    namespace ranges = std::ranges;
    construction_test_scope scope;
    add_item_to_avatar( "portable_nanofab", 1 );

    con_ui::set_open( true );
    const auto all_tabs = con_ui::tabs();
    REQUIRE( all_tabs.size() >= 5 );
    CHECK( all_tabs[0].kind == con_ui::tab_kind::all );
    CHECK( all_tabs[1].kind == con_ui::tab_kind::only_buildable );
    CHECK( all_tabs[2].kind == con_ui::tab_kind::favorite );
    CHECK( ranges::any_of( all_tabs, []( const con_ui::category_tab & t ) { return t.category_id == cat_furn; } ) );
    CHECK( ranges::any_of( all_tabs, []( const con_ui::category_tab & t ) { return t.category_id == cat_workshop; } ) );

    // Switch to FURN category: contains build_crate, excludes workshop nanofab.
    REQUIRE( con_ui::select_category( cat_furn ) );
    const auto furn_groups = con_ui::visible_groups();
    CHECK( ranges::contains( furn_groups, group_build_crate ) );
    CHECK_FALSE( ranges::contains( furn_groups, group_nanofab ) );

    // Switch to WORKSHOP category: contains place_nanofab_portable, excludes build_crate.
    REQUIRE( con_ui::select_category( cat_workshop ) );
    const auto workshop_groups = con_ui::visible_groups();
    CHECK( ranges::contains( workshop_groups, group_nanofab ) );
    CHECK_FALSE( ranges::contains( workshop_groups, group_build_crate ) );

    // Switch to only-buildable tab: buildable nanofab is shown, unbuildable crate is hidden.
    con_ui::select_tab( 1 );
    CHECK( con_ui::only_buildable() );
    const auto buildable_groups = con_ui::visible_groups();
    CHECK( ranges::contains( buildable_groups, group_nanofab ) );
    CHECK_FALSE( ranges::contains( buildable_groups, group_build_crate ) );

    // Back to All tab clears only-buildable and allows text & prefix filtering.
    con_ui::select_tab( 0 );
    CHECK_FALSE( con_ui::only_buildable() );
    con_ui::set_search_for_test( "build_crate" );
    const auto searched_crate = con_ui::visible_groups();
    CHECK( ranges::contains( searched_crate, group_build_crate ) );
    CHECK_FALSE( ranges::contains( searched_crate, group_nanofab ) );

    // Component prefix filter `c:portable_nanofab`.
    con_ui::set_search_for_test( "c:portable_nanofab" );
    const auto searched_comp = con_ui::visible_groups();
    CHECK( ranges::contains( searched_comp, group_nanofab ) );
    CHECK_FALSE( ranges::contains( searched_comp, group_build_crate ) );

    // Unmatched filter yields empty list cleanly.
    con_ui::set_search_for_test( "no_such_construction_xyz_999" );
    CHECK( con_ui::visible_row_count() == 0 );
    CHECK_FALSE( con_ui::selected_group().has_value() );
}

TEST_CASE( "ui2 construction build status, disabled reasons, and detail breakdown",
           "[ui][ui2_construction]" )
{
    namespace ranges = std::ranges;
    construction_test_scope scope;
    avatar &you = get_avatar();

    // 1. Insufficient skill (build_crate requires fabrication 1).
    you.set_skill_level( skill_fabrication, 0 );
    const auto status_skill = con_ui::evaluate_group_status( group_build_crate );
    CHECK( status_skill.status == con_ui::build_status::insufficient_skill );
    CHECK_FALSE( status_skill.can_build() );
    CHECK_FALSE( status_skill.reason.empty() );

    // 2. Skill met, missing tools (requires HAMMER 2 and SAW_W 2).
    you.set_skill_level( skill_fabrication, 2 );
    const auto status_tools = con_ui::evaluate_group_status( group_build_crate );
    CHECK( status_tools.status == con_ui::build_status::missing_tools );
    CHECK_FALSE( status_tools.can_build() );
    CHECK_FALSE( status_tools.reason.empty() );

    // 3. Tools met, partial materials (10 of 24 nails -> missing 14).
    add_item_to_avatar( "hammer", 1 );
    add_item_to_avatar( "saw", 1 );
    add_item_to_avatar( "wood_sheet", 2 );
    add_item_to_avatar( "2x4", 4 );
    add_item_to_avatar( "nail", 10 );
    const auto status_mat = con_ui::evaluate_group_status( group_build_crate );
    CHECK( status_mat.status == con_ui::build_status::missing_materials );
    CHECK_FALSE( status_mat.can_build() );
    CHECK_FALSE( status_mat.reason.empty() );

    const auto detail_missing = con_ui::detail_snapshot_for( group_build_crate );
    REQUIRE( !detail_missing.stages.empty() );
    const auto &stage_missing = detail_missing.stages.front();
    CHECK_FALSE( stage_missing.time_text.empty() );
    CHECK( ranges::all_of( stage_missing.skills, &con_ui::skill_requirement_entry::satisfied ) );
    CHECK( ranges::all_of( stage_missing.qualities, &con_ui::quality_requirement_entry::satisfied ) );
    REQUIRE_FALSE( stage_missing.qualities.empty() );
    CHECK( stage_missing.qualities.front().name ==
           con_ui::quality_display_name( quality_id( "HAMMER" ) ) );
    CHECK( stage_missing.qualities.front().required_level == 2 );
    auto saw_partial_nail = false;
    for( const auto &grp : stage_missing.components ) {
        for( const auto &choice : grp.choices ) {
            if( choice.required == 24 && choice.owned == 10 && choice.missing == 14 ) {
                saw_partial_nail = true;
                CHECK_FALSE( choice.satisfied );
            }
        }
    }
    CHECK( saw_partial_nail );

    // 4. All materials met -> buildable.
    add_item_to_avatar( "nail", 14 );
    const auto status_ok = con_ui::evaluate_group_status( group_build_crate );
    CHECK( status_ok.status == con_ui::build_status::buildable );
    CHECK( status_ok.can_build() );
    CHECK( status_ok.reason.empty() );

    const auto detail_ok = con_ui::detail_snapshot_for( group_build_crate );
    REQUIRE( !detail_ok.stages.empty() );
    CHECK( ranges::all_of( detail_ok.stages.front().components,
                           &con_ui::requirement_group_entry::satisfied ) );
}

TEST_CASE( "ui2 construction right-click menu, button confirm, and placement handoff",
           "[ui][ui2_construction][overlay_kb]" )
{
    construction_test_scope scope;
    override_option opt_ui2( "IMGUI_PROTOTYPE", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );

    add_item_to_avatar( "portable_nanofab", 1 );

    // Open via standalone shell entry just like pressing '*'.
    ui2::shell::open_standalone( ui2::shell::panel::construction );
    REQUIRE( con_ui::is_open() );
    REQUIRE( cata_imgui::is_open() );

    // Filter to unbuildable build_crate and verify disabled context menu entry & reason.
    con_ui::set_search_for_test( "build_crate" );
    const auto crate_row = select_group_in_list( group_build_crate );
    runtime.render();
    REQUIRE( con_ui::open_context_menu_for_test( crate_row ) );
    runtime.render();
    REQUIRE( con_ui::context_menu_open() );

    const auto &menu_disabled = con_ui::context_menu_state_for_test();
    REQUIRE( menu_disabled.valid );
    REQUIRE( menu_disabled.open );
    REQUIRE( menu_disabled.items.size() == 2 );
    CHECK( menu_disabled.items[0].id == con_ui::row_action_id::select_and_place );
    CHECK_FALSE( menu_disabled.items[0].enabled );
    CHECK_FALSE( menu_disabled.items[0].reason.empty() );
    CHECK( menu_disabled.items[1].id == con_ui::row_action_id::toggle_only_buildable );
    CHECK( menu_disabled.items[1].enabled );
    CHECK( menu_disabled.cancel_visible );

    // Inline row actions share the exact same catalog and availability.
    const auto inline_actions = con_ui::inline_row_actions_for_test();
    REQUIRE( inline_actions.size() == 2 );
    CHECK( inline_actions[0].id == menu_disabled.items[0].id );
    CHECK( inline_actions[0].enabled == menu_disabled.items[0].enabled );
    CHECK( inline_actions[0].reason == menu_disabled.items[0].reason );

    // Activating disabled select_and_place refuses cleanly without closing panel.
    CHECK_FALSE( con_ui::activate_row_action( con_ui::inline_row_action_query_for_test(),
                                              con_ui::row_action_id::select_and_place ) );
    CHECK( con_ui::is_open() );
    CHECK_FALSE( con_ui::pending_placement_group().has_value() );

    // Toggle only_buildable via context menu item (cursor starts on first enabled item = index 1).
    CHECK( menu_disabled.cursor == 1 );
    REQUIRE( con_ui::handle_key( SDLK_RETURN, false, false ) );
    runtime.render();
    CHECK_FALSE( con_ui::context_menu_open() );
    CHECK( con_ui::only_buildable() );

    // Now select buildable portable_nanofab and confirm via right-click menu.
    con_ui::set_search_for_test( "place_nanofab_portable" );
    const auto nano_row = select_group_in_list( group_nanofab );
    runtime.render();
    REQUIRE( con_ui::open_context_menu_for_test( nano_row ) );
    runtime.render();
    REQUIRE( con_ui::context_menu_open() );
    const auto &menu_enabled = con_ui::context_menu_state_for_test();
    REQUIRE( menu_enabled.items.size() == 2 );
    CHECK( menu_enabled.items[0].enabled );
    CHECK( menu_enabled.cursor == 0 );

    auto handed_off = std::optional<construction_group_str_id>();
    auto overlay_open_during_place = true;
    con_ui::set_placement_handler_for_test( [&]( const construction_group_str_id & grp ) {
        handed_off = grp;
        overlay_open_during_place = cata_imgui::is_open();
    } );

    REQUIRE( con_ui::handle_key( SDLK_RETURN, false, false ) );
    CHECK_FALSE( con_ui::is_open() );
    CHECK_FALSE( cata_imgui::is_open() );
    CHECK( con_ui::pending_placement_group() == group_nanofab );
    CHECK( ui2::has_pending_deferred_action() );

    REQUIRE( con_ui::take_deferred_action() );
    CHECK( handed_off == group_nanofab );
    CHECK_FALSE( overlay_open_during_place );
    CHECK_FALSE( con_ui::has_deferred_action() );
    CHECK_FALSE( cata_imgui::is_open() );

    // Also verify direct detail button / Enter confirm path works identically.
    handed_off.reset();
    ui2::shell::open_standalone( ui2::shell::panel::construction );
    con_ui::set_search_for_test( "place_nanofab_portable" );
    select_group_in_list( group_nanofab );
    runtime.render();
    CHECK_FALSE( con_ui::detail_build_button_rect_for_test().empty() );
    REQUIRE( con_ui::handle_key( SDLK_RETURN, false, false ) );
    CHECK_FALSE( con_ui::is_open() );
    CHECK( con_ui::pending_placement_group() == group_nanofab );
    REQUIRE( con_ui::take_deferred_action() );
    CHECK( handed_off == group_nanofab );
}

TEST_CASE( "ui2 construction inline build button click confirms buildable row safely across multi-row list",
           "[ui][ui2_construction][overlay_kb]" )
{
    construction_test_scope scope;
    override_option opt_ui2( "IMGUI_PROTOTYPE", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );

    const auto click_at = [&]( float x, float y ) {
        auto motion = ui2_test::make_mouse_motion( runtime.window, x, y );
        auto down = ui2_test::make_mouse_button( runtime.window, true, x, y, SDL_BUTTON_LEFT );
        auto up = ui2_test::make_mouse_button( runtime.window, false, x, y, SDL_BUTTON_LEFT );
        cata_imgui::process_event( motion );
        cata_imgui::process_event( down );
        runtime.render();
        cata_imgui::process_event( up );
        runtime.render();
    };

    const auto find_row_rect = []( int display_row ) -> std::optional<con_ui::construction_row_rect> {
        for( const auto &entry : con_ui::row_rects_for_test() ) {
            if( entry.display_row == display_row ) {
                return entry;
            }
        }
        return std::nullopt;
    };

    add_item_to_avatar( "portable_nanofab", 1 );

    // 1. Multi-row WORKSHOP list: click inline "建造…" button on buildable row.
    ui2::shell::open_standalone( ui2::shell::panel::construction );
    REQUIRE( con_ui::select_category( cat_workshop ) );
    REQUIRE( con_ui::visible_row_count() >= 2 );
    const auto nano_row = select_group_in_list( group_nanofab );
    runtime.render();

    const auto nano_entry = find_row_rect( nano_row );
    REQUIRE( nano_entry.has_value() );
    REQUIRE_FALSE( nano_entry->build_button_rect.empty() );

    auto handed_off = std::optional<construction_group_str_id>();
    auto overlay_open_during_place = true;
    con_ui::set_placement_handler_for_test( [&]( const construction_group_str_id & grp ) {
        handed_off = grp;
        overlay_open_during_place = cata_imgui::is_open();
    } );

    const auto btn = nano_entry->build_button_rect;
    click_at( ( btn.x0 + btn.x1 ) * 0.5f, ( btn.y0 + btn.y1 ) * 0.5f );

    CHECK_FALSE( con_ui::is_open() );
    CHECK_FALSE( cata_imgui::is_open() );
    CHECK( con_ui::pending_placement_group() == group_nanofab );
    CHECK( ui2::has_pending_deferred_action() );

    REQUIRE( con_ui::take_deferred_action() );
    CHECK( handed_off == group_nanofab );
    CHECK_FALSE( overlay_open_during_place );
    CHECK_FALSE( con_ui::has_deferred_action() );
    CHECK_FALSE( cata_imgui::is_open() );

    // 2. Multi-row FURN list: click disabled inline "建造…" button on unbuildable row.
    handed_off.reset();
    ui2::shell::open_standalone( ui2::shell::panel::construction );
    REQUIRE( con_ui::select_category( cat_furn ) );
    REQUIRE( con_ui::visible_row_count() >= 2 );
    const auto crate_row = select_group_in_list( group_build_crate );
    runtime.render();

    const auto crate_entry = find_row_rect( crate_row );
    REQUIRE( crate_entry.has_value() );
    REQUIRE_FALSE( crate_entry->build_button_rect.empty() );

    const auto disabled_btn = crate_entry->build_button_rect;
    click_at( ( disabled_btn.x0 + disabled_btn.x1 ) * 0.5f,
              ( disabled_btn.y0 + disabled_btn.y1 ) * 0.5f );

    CHECK( con_ui::is_open() );
    CHECK( cata_imgui::is_open() );
    CHECK_FALSE( con_ui::pending_placement_group().has_value() );
    CHECK_FALSE( con_ui::has_deferred_action() );
}

TEST_CASE( "ui2 construction layered escape, tab focus ring, keybar, and F1 help table",
           "[ui][ui2_construction][overlay_kb]" )
{
    construction_test_scope scope;
    override_option opt_ui2( "IMGUI_PROTOTYPE", "true" );
    override_option opt_kb( "UI2_KEYBAR", "true" );
    ui2_test::cata_imgui_runtime_fixture runtime( 1366, 768 );
    REQUIRE( runtime.valid() );

    // Single-source F1 catalog checks.
    const auto catalog = con_ui::key_catalog();
    REQUIRE( !catalog.empty() );
    CHECK( catalog.back().id == con_ui::key_id::all_bindings );
    CHECK( catalog.back().action == ui2::all_bindings::action_text() );
    const auto footer = con_ui::key_table_all_bindings();
    CHECK( footer.id == con_ui::key_id::all_bindings );
    CHECK_FALSE( con_ui::key_handles( con_ui::key_id::all_bindings, con_ui::keybar_context{} ) );

    add_item_to_avatar( "portable_nanofab", 1 );
    ui2::shell::open_standalone( ui2::shell::panel::construction );
    con_ui::set_search_for_test( "place_nanofab_portable" );
    select_group_in_list( group_nanofab );
    runtime.render();

    // 0-step contextual keybar and visible focus ring.
    CHECK_FALSE( con_ui::keybar_shown_text().empty() );
    CHECK( con_ui::focus_ring_visible() );
    CHECK( con_ui::focused_slot() == con_ui::focus_slot::list );
    CHECK_FALSE( con_ui::native_nav_allowed() );

    // Tab / Shift+Tab walks focus ring and visits build_button when buildable.
    REQUIRE( con_ui::handle_key( SDLK_TAB, false, false ) );
    CHECK( con_ui::focused_slot() == con_ui::focus_slot::build_button );
    REQUIRE( con_ui::handle_key( SDLK_TAB, true, false ) );
    CHECK( con_ui::focused_slot() == con_ui::focus_slot::list );

    // Focus search box and verify keybar adapts while letters stay uncaptured by nav.
    REQUIRE( con_ui::handle_key( SDLK_TAB, true, false ) );
    CHECK( con_ui::focused_slot() == con_ui::focus_slot::only_buildable );
    REQUIRE( con_ui::handle_key( SDLK_TAB, true, false ) );
    CHECK( con_ui::focused_slot() == con_ui::focus_slot::search );
    runtime.render();
    CHECK( con_ui::keybar_shown_text().find( "Esc" ) != std::string::npos );

    // F1 opens help table; native nav turns on; all_bindings round-trip reopens F1.
    REQUIRE( con_ui::handle_key( SDLK_F1, false, false ) );
    runtime.render();
    CHECK( con_ui::keys_help_open() );
    CHECK( con_ui::native_nav_allowed() );

    con_ui::activate_key_table_all_bindings();
    CHECK( con_ui::all_bindings_pending() );
    CHECK_FALSE( con_ui::keys_help_open() );
    con_ui::reopen_key_table_after_all_bindings();
    runtime.render();
    CHECK( con_ui::keys_help_open() );
    CHECK_FALSE( con_ui::all_bindings_pending() );

    // Layered Escape unwind:
    // 1) F1 open -> closes F1 only (search focus & search text & panel stay).
    REQUIRE( con_ui::handle_key( SDLK_ESCAPE, false, false ) );
    runtime.render();
    CHECK_FALSE( con_ui::keys_help_open() );
    CHECK( con_ui::focused_slot() == con_ui::focus_slot::search );
    CHECK( con_ui::search_text() == "place_nanofab_portable" );
    CHECK( con_ui::is_open() );

    // 2) Search focused -> exits search focus to list (filter text & panel stay).
    REQUIRE( con_ui::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( con_ui::focused_slot() == con_ui::focus_slot::list );
    CHECK( con_ui::search_text() == "place_nanofab_portable" );
    CHECK( con_ui::is_open() );

    // 3) Active search filter -> clears search filter (panel stays open).
    REQUIRE( con_ui::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( con_ui::search_text().empty() );
    CHECK( con_ui::is_open() );

    // 4) Open context menu -> Escape closes menu only (panel stays open).
    REQUIRE( con_ui::open_context_menu_for_test( 0 ) );
    runtime.render();
    REQUIRE( con_ui::context_menu_open() );
    REQUIRE( con_ui::handle_key( SDLK_ESCAPE, false, false ) );
    runtime.render();
    CHECK_FALSE( con_ui::context_menu_open() );
    CHECK( con_ui::is_open() );

    // 5) No sub-layer and no filter -> Escape closes construction panel & overlay.
    REQUIRE( con_ui::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( con_ui::is_open() );
    CHECK_FALSE( cata_imgui::is_open() );
}

TEST_CASE( "ui2 construction falls back to legacy menu when IMGUI_PROTOTYPE is false or runtime unavailable",
           "[ui][ui2_construction]" )
{
    construction_test_scope scope;

    // Pure gate predicate matrix.
    CHECK_FALSE( con_ui::should_use_ui2( false, false ) );
    CHECK_FALSE( con_ui::should_use_ui2( false, true ) );
    CHECK_FALSE( con_ui::should_use_ui2( true, false ) );
    CHECK( con_ui::should_use_ui2( true, true ) );

    // Without ImGui runtime initialized, even IMGUI_PROTOTYPE=true falls back.
    {
        override_option opt_on( "IMGUI_PROTOTYPE", "true" );
        REQUIRE_FALSE( cata_imgui::initialized() );
        CHECK_FALSE( con_ui::should_use_ui2() );
    }

    // With ImGui runtime active: IMGUI_PROTOTYPE=true routes construction_menu(false) to UI2;
    // IMGUI_PROTOTYPE=false disables UI2 routing and falls back to legacy ASCII.
    {
        ui2_test::cata_imgui_runtime_fixture runtime( 1280, 720 );
        REQUIRE( runtime.valid() );
        {
            override_option opt_off( "IMGUI_PROTOTYPE", "false" );
            CHECK_FALSE( con_ui::should_use_ui2() );
        }
        {
            override_option opt_on( "IMGUI_PROTOTYPE", "true" );
            CHECK( con_ui::should_use_ui2() );
            const auto ret = construction_menu( false );
            CHECK_FALSE( ret.has_value() );
            CHECK( con_ui::is_open() );
            CHECK( cata_imgui::is_open() );
            ui2::shell::return_to_game();
            CHECK_FALSE( con_ui::is_open() );
        }
    }
}

TEST_CASE( "ui2 construction row and detail titles use localized construction_group::name",
           "[ui][ui2_construction]" )
{
    construction_test_scope scope;
    con_ui::set_open( true );
    const auto groups = {
        construction_group_str_id( "build_bathtub" ),
        construction_group_str_id( "build_shower" ),
        construction_group_str_id( "build_sink" ),
        construction_group_str_id( "place_nanofab_portable" ),
    };
    for( const auto &group : groups ) {
        REQUIRE( group.is_valid() );
        const auto expected = group->name();
        REQUIRE_FALSE( expected.empty() );
        const auto row_idx = select_group_in_list( group );
        const auto row = con_ui::row_snapshot_at( row_idx );
        REQUIRE( row.has_value() );
        CHECK( row->name == expected );
        const auto detail = con_ui::detail_snapshot_for( group );
        CHECK( detail.name == expected );
    }
}

TEST_CASE( "ui2 construction detail snapshot strips color tags from source names",
           "[ui][ui2_construction]" )
{
    construction_test_scope scope;

    // The Pride Flags mod name is wrapped in per-letter <color_*> markup; make
    // test_data carry the same kind of tags and point a recipe's post furniture
    // at it so the real detail snapshot path sees a tagged source name.
    auto &mod_info = const_cast<MOD_INFORMATION &>( mod_id( "test_data" ).obj() );
    const std::string saved_name = mod_info.name_raw();
    const std::string saved_description = mod_info.description();
    const std::string saved_path = mod_info.path;
    auto restore_mod = on_out_of_scope( [&]() {
        mod_info.set_translatable_info( translatable_mod_info(
                                            saved_name, saved_description, saved_path ) );
    } );
    mod_info.set_translatable_info( translatable_mod_info(
                                        "<color_red>B</color><color_pink>N</color> <color_yellow>Pride</color>",
                                        saved_description, saved_path ) );

    auto &crate_furn = const_cast<furn_t &>( furn_str_id( "f_crate_o" ).obj() );
    const auto saved_src = crate_furn.src;
    auto restore_src = on_out_of_scope( [&]() { crate_furn.src = saved_src; } );
    crate_furn.src = { { furn_str_id( "f_crate_o" ), mod_id( "test_data" ) } };

    const con_ui::detail_snapshot snapshot = con_ui::detail_snapshot_for( group_build_crate );
    CHECK( snapshot.origin == "'BN Pride'" );
    CHECK( snapshot.origin.find( "<color_" ) == std::string::npos );
    CHECK( snapshot.origin.find( "</color>" ) == std::string::npos );
}

TEST_CASE( "ui2 construction quality names use localized quality name in zh_CN",
           "[ui][ui2_construction]" )
{
    construction_test_scope scope;
    const quality_id hammer( "HAMMER" );
    if( !translations_exists_for_lang( "zh_CN" ) ) {
        WARN( "Skipped (translation files not found for lang 'zh_CN')" );
        return;
    }

    {
        const language_test_scope lang( "zh_CN" );
        CHECK( con_ui::quality_display_name( hammer ) == "锤击" );
        CHECK( con_ui::quality_display_name( hammer ) != "hammering" );

        add_item_to_avatar( "hammer", 1 );
        add_item_to_avatar( "saw", 1 );
        add_item_to_avatar( "wood_sheet", 2 );
        add_item_to_avatar( "2x4", 4 );
        add_item_to_avatar( "nail", 24 );
        const con_ui::detail_snapshot snapshot = con_ui::detail_snapshot_for( group_build_crate );
        REQUIRE_FALSE( snapshot.stages.empty() );
        REQUIRE_FALSE( snapshot.stages.front().qualities.empty() );
        CHECK( snapshot.stages.front().qualities.front().name == "锤击" );
        CHECK( snapshot.stages.front().qualities.front().required_level == 2 );
    }
}

TEST_CASE( "ui2 construction localizes pre_flags instead of exposing raw uppercase tags",
           "[ui][ui2_construction]" )
{
    namespace ranges = std::ranges;
    construction_test_scope scope;

    const auto group_reinforce_door = construction_group_str_id( "reinforce_wood_door" );
    REQUIRE( group_reinforce_door.is_valid() );

    // Unknown/mod flags fall back to lowercase readable words instead of ALL_CAPS.
    CHECK( con_ui::pre_flag_display_name( "CUSTOM_MOD_FLAG" ) == "custom mod flag" );

    if( !translations_exists_for_lang( "zh_CN" ) ) {
        CHECK( con_ui::pre_flag_display_name( "BARRICADABLE_DOOR" ) == "barricadable door" );
        CHECK( con_ui::pre_flag_display_name( "SUPPORTS_ROOF" ) == "roof-supporting structure" );
        CHECK( con_ui::pre_flag_display_name( "FLAT" ) == "flat ground" );
        CHECK( con_ui::pre_flag_display_name( "DIGGABLE" ) == "diggable ground" );
        CHECK( con_ui::pre_flag_display_name( "MINEABLE" ) == "mineable rock" );
        CHECK( con_ui::pre_flag_display_name( "MOUNTABLE" ) == "mountable surface" );
        CHECK( con_ui::pre_flag_display_name( "TRANSPARENT" ) == "transparent terrain" );

        const auto snapshot = con_ui::detail_snapshot_for( group_reinforce_door );
        REQUIRE_FALSE( snapshot.stages.empty() );
        const auto &flags = snapshot.stages.front().pre_flags;
        REQUIRE_FALSE( flags.empty() );
        CHECK( ranges::contains( flags, std::string( "barricadable door" ) ) );
        CHECK_FALSE( ranges::contains( flags, std::string( "BARRICADABLE_DOOR" ) ) );

        WARN( "Skipped zh_CN pre_flags check (translation files not found for lang 'zh_CN')" );
        return;
    }

    {
        const language_test_scope lang( "zh_CN" );
        CHECK( con_ui::pre_flag_display_name( "BARRICADABLE_DOOR" ) == "可加固门" );
        CHECK( con_ui::pre_flag_display_name( "SUPPORTS_ROOF" ) == "可承重屋顶结构" );
        CHECK( con_ui::pre_flag_display_name( "FLAT" ) == "平坦地面" );
        CHECK( con_ui::pre_flag_display_name( "DIGGABLE" ) == "可挖掘地面" );
        CHECK( con_ui::pre_flag_display_name( "MINEABLE" ) == "可开采岩体" );
        CHECK( con_ui::pre_flag_display_name( "MOUNTABLE" ) == "可攀爬表面" );
        CHECK( con_ui::pre_flag_display_name( "TRANSPARENT" ) == "透光地形" );

        const auto snapshot = con_ui::detail_snapshot_for( group_reinforce_door );
        REQUIRE_FALSE( snapshot.stages.empty() );
        const auto &flags = snapshot.stages.front().pre_flags;
        REQUIRE_FALSE( flags.empty() );
        CHECK( ranges::contains( flags, std::string( "可加固门" ) ) );
        CHECK_FALSE( ranges::contains( flags, std::string( "BARRICADABLE_DOOR" ) ) );
    }
}

#endif // TILES
