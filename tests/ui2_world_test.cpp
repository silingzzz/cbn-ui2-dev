#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "action.h"
#include "activity_actor_definitions.h"
#include "avatar.h"
#include "avatar_action.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_imgui.h"
#include "cata_utility.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_map.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_world.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "gamemode.h"
#include "input.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "memory_fast.h"
#include "monster.h"
#include "npc.h"
#include "options_helpers.h"
#include "pickup.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "ui2_runtime_fixture.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <string>
#include <vector>

extern int fontwidth;
extern int fontheight;
extern int scaling_factor;

/// Friend of game (see src/game.h): drives one real game::handle_action() so
/// queued world requests execute through the production dispatcher.
struct game_action_input_probe {
    static auto handle_action( game &g ) -> bool {
        if( !g.gamemode ) {
            g.gamemode = get_special_game( special_game_type::NONE );
        }
        return g.handle_action();
    }
};

namespace
{

namespace w = ui2::world;
namespace mv = ui2::mapview;

struct world_test_scope {
    bool was_overlay = cata_imgui::is_open();

    world_test_scope() {
        reset_ui();
        clear_all_state();
        get_avatar().setpos( tripoint_bub_ms( 60, 60, 0 ) );
        g->reset_light_level();
        get_map().build_map_cache( 0 );
    }

    ~world_test_scope() {
        ui2::list::set_row_draw_observer_for_test( nullptr );
        reset_ui();
        if( cata_imgui::is_open() != was_overlay ) {
            cata_imgui::toggle();
        }
        clear_all_state();
    }

    static auto reset_ui() -> void {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        mv::clear_hover();
        w::set_open( false );
        w::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
    }

    world_test_scope( const world_test_scope & ) = delete;
    auto operator=( const world_test_scope & ) -> world_test_scope & = delete;
};

struct world_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    world_imgui_test_context() {
        if( context == nullptr ) {
            return;
        }
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        int atlas_width = 0;
        int atlas_height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &atlas_width, &atlas_height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~world_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    world_imgui_test_context( const world_imgui_test_context & ) = delete;
    auto operator=( const world_imgui_test_context & ) -> world_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

/// Headless tests have no terrain window; give game::handle_action() a small
/// virtual terrain so input_context::get_coordinates() can resolve a real map
/// tile from a mouse pixel. Restores every global it touches on scope exit.
struct terrain_window_scope {
    catacurses::window saved_terrain;
    tripoint_bub_ms saved_view;
    bool saved_use_tiles;
    int saved_fontwidth;
    int saved_fontheight;
    int saved_scaling;

    terrain_window_scope( int rows, int cols, point begin, const tripoint_bub_ms &view )
        : saved_terrain( g->w_terrain ), saved_view( g->ter_view_p ),
          saved_use_tiles( use_tiles ), saved_fontwidth( fontwidth ),
          saved_fontheight( fontheight ), saved_scaling( scaling_factor ) {
        use_tiles = false;
        fontwidth = 8;
        fontheight = 16;
        scaling_factor = 1;
        g->ter_view_p = view;
        g->w_terrain = catacurses::newwin( rows, cols, begin );
    }

    ~terrain_window_scope() {
        g->w_terrain = saved_terrain;
        g->ter_view_p = saved_view;
        use_tiles = saved_use_tiles;
        fontwidth = saved_fontwidth;
        fontheight = saved_fontheight;
        scaling_factor = saved_scaling;
    }

    terrain_window_scope( const terrain_window_scope & ) = delete;
    auto operator=( const terrain_window_scope & ) -> terrain_window_scope & = delete;
};

auto find_active_window( const char *needle ) -> ImGuiWindow *
{
    if( ImGui::GetCurrentContext() == nullptr ) {
        return nullptr;
    }
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window != nullptr && window->Active &&
            std::string( window->Name ).find( needle ) != std::string::npos ) {
            return window;
        }
    }
    return nullptr;
}

auto rect_contains( const w::layout_rect &outer, const w::layout_rect &inner ) -> bool
{
    constexpr float tolerance = 0.5f;
    return inner.x >= outer.x - tolerance &&
           inner.y >= outer.y - tolerance &&
           inner.x + inner.width <= outer.x + outer.width + tolerance &&
           inner.y + inner.height <= outer.y + outer.height + tolerance;
}

auto prepare_test_tiles( const tripoint_bub_ms &origin ) -> void
{
    calendar::turn = calendar::turn_zero + 12_hours;
    map &here = get_map();
    for( int dx = -2; dx <= 4; ++dx ) {
        for( int dy = -2; dy <= 2; ++dy ) {
            const tripoint_bub_ms p = origin + tripoint_rel_ms( dx, dy, 0 );
            here.ter_set( p, ter_id( "t_grass" ) );
            here.furn_set( p, f_null );
            here.i_clear( p );
        }
    }
    // Adjacent east tile: outdoor tile with a pickupable item.
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    here.add_item_or_charges( east, item::spawn( "bottle_plastic" ) );
    // Adjacent north tile: closed door.
    const tripoint_bub_ms north = origin + tripoint_rel_ms::north();
    here.ter_set( north, ter_id( "t_door_c" ) );

    set_time( calendar::turn_zero + 12_hours );
    get_avatar().recalc_sight_limits();
}

int g_list_draw_count = 0;

auto count_list_row_draw( const ui2::list::row_layout & /*layout*/ ) -> void
{
    ++g_list_draw_count;
}

} // namespace

TEST_CASE( "ui2 world key catalog is single source for keybar, F1 table and dispatch",
           "[ui][ui2_world]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );

    const std::vector<w::key_entry> catalog = w::key_catalog();
    const std::vector<w::key_entry> table = w::key_table_entries();
    CHECK( table == catalog );
    CHECK( catalog.size() == 18 );

    const w::key_entry &footer = catalog.back();
    CHECK( footer.id == w::key_id::all_bindings );
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( footer.sdl_key == 0 );
    CHECK( footer.label.empty() );
    CHECK( w::key_table_all_bindings() == footer );
    CHECK( std::ranges::count( catalog, w::key_id::all_bindings, &w::key_entry::id ) == 1 );

    const std::vector<w::keybar_context> contexts = {
        { .world_ready = false, .has_selection = false, .has_hover = false,
          .has_result = false, .context_menu_open = false, .help_open = false },
        { .world_ready = true, .has_selection = false, .has_hover = true,
          .has_result = false, .context_menu_open = false, .help_open = false },
        { .world_ready = true, .has_selection = true, .has_hover = false,
          .has_result = false, .context_menu_open = false, .help_open = false },
        { .world_ready = true, .has_selection = true, .has_hover = false,
          .has_result = false, .context_menu_open = true, .help_open = false },
        { .world_ready = true, .has_selection = true, .has_hover = false,
          .has_result = false, .context_menu_open = false, .help_open = true },
    };

    for( const w::keybar_context &context : contexts ) {
        const std::vector<w::key_entry> bar = w::keybar_entries( context );
        for( const w::key_entry &entry : bar ) {
            CHECK( w::key_handles( entry.id, context ) );
            const auto found = std::ranges::find( catalog, entry.id, &w::key_entry::id );
            REQUIRE( found != catalog.end() );
            CHECK( *found == entry );
        }
        for( const w::key_entry &entry : catalog ) {
            const bool handled = w::key_handles( entry.id, context );
            const bool in_bar =
                std::ranges::find( bar, entry.id, &w::key_entry::id ) != bar.end();
            CHECK( in_bar == handled );
            if( entry.id == w::key_id::all_bindings ) {
                CHECK_FALSE( handled );
                CHECK( w::key_dispatch_effect( entry.id, context ) == w::key_effect::none );
                CHECK_FALSE( w::key_for_key( 0, false, context ).has_value() );
                continue;
            }
            if( handled ) {
                CHECK( w::key_for_key( entry.sdl_key, entry.require_shift, context ) == entry.id );
                if( entry.require_shift ) {
                    CHECK_FALSE( w::key_for_key( entry.sdl_key, false, context ).has_value() );
                }
                CHECK( w::key_dispatch_effect( entry.id, context ) != w::key_effect::none );
            } else {
                CHECK( w::key_dispatch_effect( entry.id, context ) == w::key_effect::none );
                const std::optional<w::key_id> mapped =
                    w::key_for_key( entry.sdl_key, entry.require_shift, context );
                CHECK( ( !mapped.has_value() || *mapped != entry.id ) );
            }
        }
        CHECK_FALSE( w::keybar_text( context ).empty() );
    }

    // Context-sensitive bar transitions: no-selection vs selection vs menu vs F1.
    const std::string idle_bar = w::keybar_text( contexts[1] );
    CHECK( idle_bar.find( "↑ 上移" ) != std::string::npos );
    CHECK( idle_bar.find( "F1 键位表" ) != std::string::npos );
    CHECK( idle_bar.find( "Esc 关闭面板" ) != std::string::npos );
    CHECK( idle_bar.find( "E 查看" ) == std::string::npos );

    const std::string sel_bar = w::keybar_text( contexts[2] );
    CHECK( sel_bar.find( "E 查看" ) != std::string::npos );
    CHECK( sel_bar.find( "G 拾取" ) != std::string::npos );
    CHECK( sel_bar.find( "O 打开" ) != std::string::npos );
    CHECK( sel_bar.find( "C 关闭" ) != std::string::npos );
    CHECK( sel_bar.find( "W 走到" ) != std::string::npos );
    CHECK( sel_bar.find( "Esc 清除选格" ) != std::string::npos );

    const std::string menu_bar = w::keybar_text( contexts[3] );
    CHECK( menu_bar.find( "↑ 上项" ) != std::string::npos );
    CHECK( menu_bar.find( "Enter 执行" ) != std::string::npos );
    CHECK( menu_bar.find( "Esc 关闭菜单" ) != std::string::npos );
    CHECK( menu_bar.find( "E 查看" ) == std::string::npos );

    const std::string help_bar = w::keybar_text( contexts[4] );
    CHECK( help_bar.find( "F1 键位表" ) != std::string::npos );
    CHECK( help_bar.find( "Esc 关闭键位表" ) != std::string::npos );
    CHECK( help_bar.find( "↑ 上移" ) == std::string::npos );

    // Live dispatch and F1 -> "全部键位…" -> reopen F1 cycle.
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    w::set_open( true );
    w::on_left_click( east );
    REQUIRE( w::selected_tile() == east );

    REQUIRE( w::handle_key( SDLK_F1, false ) );
    CHECK( w::keys_help_open() );
    CHECK( w::selected_tile() == east );

    w::activate_key_table_all_bindings();
    CHECK( w::all_bindings_pending() );
    CHECK_FALSE( w::keys_help_open() );
    CHECK( w::has_request() );
    CHECK( w::selected_tile() == east );

    w::reopen_key_table_after_all_bindings();
    CHECK_FALSE( w::all_bindings_pending() );
    CHECK( w::keys_help_open() );
    CHECK_FALSE( w::has_request() );
    CHECK( w::selected_tile() == east );

    REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
    CHECK_FALSE( w::keys_help_open() );
    CHECK( w::selected_tile() == east );
    CHECK( w::is_open() );

    // Action shortcut dispatches the queued request for the selected tile.
    REQUIRE( w::handle_key( 'g', false ) );
    w::request req;
    REQUIRE( w::take_request( req ) );
    CHECK( req.kind == w::action_kind::pickup );
    CHECK( req.target == east );
}

TEST_CASE( "ui2 world hover directory, inline buttons and right-click menu share one action source",
           "[ui][ui2_world]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );

    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    const tripoint_bub_ms north = origin + tripoint_rel_ms::north();
    const tripoint_bub_ms far_east = origin + tripoint_rel_ms::east() * 3;

    world_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );

    const auto frame = []() {
        ImGui::NewFrame();
        w::draw();
        ImGui::EndFrame();
    };

    w::set_open( true );

    // Hover state reads the same tile_actions_for() directory.
    w::set_hover( east );
    frame();
    frame();
    CHECK( w::hover_actions_for_test() == w::tile_actions_for( east ) );

    // Check 3 distinct tile profiles: adjacent item tile, adjacent closed door, far floor.
    for( const tripoint_bub_ms &tile : { east, north, far_east } ) {
        const std::vector<w::tile_action_item> expected = w::tile_actions_for( tile );
        REQUIRE( expected.size() == 5 );

        w::on_left_click( tile );
        frame();
        frame();
        const std::vector<w::tile_action_item> inline_items = w::inline_actions_for_test();
        CHECK( inline_items == expected );

        io.MousePos = ImVec2( 400.0f, 300.0f );
        w::on_right_click( tile );
        frame();
        frame();
        REQUIRE( w::context_menu_open() );
        const w::world_context_menu_state &menu = w::context_menu_state_for_test();
        REQUIRE( menu.valid );
        CHECK( menu.open );
        CHECK( menu.cancel_visible );
        REQUIRE( menu.items.size() == inline_items.size() );
        for( size_t i = 0; i < inline_items.size(); ++i ) {
            CHECK( menu.items[i].kind == inline_items[i].kind );
            CHECK( menu.items[i].action_id == inline_items[i].action_id );
            CHECK( menu.items[i].label == inline_items[i].label );
            CHECK( menu.items[i].key_label == inline_items[i].key_label );
            CHECK( menu.items[i].enabled == inline_items[i].enabled );
            CHECK( menu.items[i].reason == inline_items[i].reason );
        }

        // While the menu is open, letter shortcuts must not fire tile actions.
        CHECK( w::handle_key( 'w', false ) );
        CHECK_FALSE( w::has_request() );
        CHECK( w::selected_tile() == tile );

        // Esc closes only the menu and keeps selection intact.
        CHECK( w::handle_key( SDLK_ESCAPE, false ) );
        frame();
        frame();
        CHECK_FALSE( w::context_menu_open() );
        CHECK( w::selected_tile() == tile );

        // Clear selection before moving to next fixture tile.
        CHECK( w::handle_key( SDLK_ESCAPE, false ) );
        CHECK_FALSE( w::selected_tile().has_value() );
    }

    // Dynamic door label check + keyboard activation inside right-click menu.
    const std::vector<w::tile_action_item> north_actions = w::tile_actions_for( north );
    CHECK( north_actions[2].action_id == "open" );
    CHECK( north_actions[2].label == "开门" );
    CHECK( north_actions[2].enabled );
    CHECK( north_actions[3].action_id == "close" );
    CHECK( north_actions[3].label == "关门" );
    CHECK_FALSE( north_actions[3].enabled );

    // Far visible tile: examine/pickup/open/close disabled (not adjacent), walk_to enabled.
    const std::vector<w::tile_action_item> far_actions = w::tile_actions_for( far_east );
    REQUIRE( far_actions.size() == 5 );
    CHECK_FALSE( far_actions[0].enabled );
    CHECK_FALSE( far_actions[1].enabled );
    CHECK_FALSE( far_actions[2].enabled );
    CHECK_FALSE( far_actions[3].enabled );
    CHECK( far_actions[4].action_id == "walk_to" );
    CHECK( far_actions[4].enabled );

    io.MousePos = ImVec2( 400.0f, 300.0f );
    w::on_right_click( far_east );
    frame();
    frame();
    REQUIRE( w::context_menu_open() );
    // On far_east only walk_to is enabled, so the initial cursor lands on walk_to.
    REQUIRE( w::handle_key( SDLK_RETURN, false ) );
    frame();
    frame();
    CHECK_FALSE( w::context_menu_open() );
    w::request req;
    REQUIRE( w::take_request( req ) );
    CHECK( req.kind == w::action_kind::walk_to );
    CHECK( req.target == far_east );
}

TEST_CASE( "ui2 world Escape unwinds F1 and context menu without dropping tile selection",
           "[ui][ui2_world][overlay_kb]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open( ui2::shell::panel::world );
    REQUIRE( cata_imgui::is_open() );
    REQUIRE( w::is_open() );

    world_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );

    const auto frame = []() {
        ImGui::NewFrame();
        w::draw();
        ImGui::EndFrame();
    };

    w::on_left_click( east );
    frame();
    frame();
    REQUIRE( w::selected_tile() == east );

    // Layer 1: F1 open -> Esc closes F1 ONLY, keeping selection and panel open.
    REQUIRE( w::handle_key( SDLK_F1, false ) );
    frame();
    frame();
    REQUIRE( w::keys_help_open() );
    CHECK( find_active_window( "键位表" ) != nullptr );
    CHECK( w::selected_tile() == east );

    REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
    frame();
    frame();
    CHECK_FALSE( w::keys_help_open() );
    CHECK( find_active_window( "键位表" ) == nullptr );
    CHECK( w::selected_tile() == east );
    CHECK( w::is_open() );

    // Layer 2: Right-click menu open -> Esc closes menu ONLY, keeping selection.
    io.MousePos = ImVec2( 360.0f, 260.0f );
    w::on_right_click( east );
    frame();
    frame();
    REQUIRE( w::context_menu_open() );
    CHECK( w::selected_tile() == east );

    REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
    frame();
    frame();
    CHECK_FALSE( w::context_menu_open() );
    CHECK( w::selected_tile() == east );
    CHECK( w::is_open() );

    // Layer 3: Selection present -> Esc clears selection ONLY, keeping panel open.
    REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
    frame();
    CHECK_FALSE( w::selected_tile().has_value() );
    CHECK( w::is_open() );

    // Layer 4: No selection / no result -> Esc closes the world companion panel.
    REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
    CHECK_FALSE( w::is_open() );
}

TEST_CASE( "ui2 world and map hover card fit 1920x1080 and 1366x768 without clipping or swallowing map clicks",
           "[ui][ui2_world][overlay_kb]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    // Add several items so both panels render realistic tall content.
    map &here = get_map();
    for( int i = 0; i < 6; ++i ) {
        here.add_item_or_charges( east, item::spawn( "rock" ) );
    }

    world_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }

    for( const ImVec2 display : { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) } ) {
        INFO( "display " << display.x << "x" << display.y );
        io.DisplaySize = display;
        io.WantCaptureMouse = false;

        // --- Part 1: World companion panel ---
        ui2::shell::open( ui2::shell::panel::world );
        w::on_left_click( east );
        const auto draw_world = []() {
            ImGui::NewFrame();
            w::draw();
            ImGui::EndFrame();
        };
        draw_world();
        draw_world();

        ImGuiWindow *panel = find_active_window( "##world_inspect" );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.x >= 0.0f );
        CHECK( panel->Pos.y >= 0.0f );
        CHECK( panel->Pos.x + panel->Size.x <= display.x + 0.5f );
        CHECK( panel->Pos.y + panel->Size.y <= display.y + 0.5f );
        CHECK( panel->ContentSize.x <= panel->Size.x + 1.0f );
        CHECK( panel->ContentSize.y <= panel->Size.y + 1.0f );

        const w::panel_layout layout = w::last_layout();
        REQUIRE( layout.panel.valid() );
        REQUIRE( layout.body.valid() );
        REQUIRE( layout.actions.valid() );
        REQUIRE( layout.keybar.valid() );
        CHECK( rect_contains( layout.panel, layout.body ) );
        CHECK( rect_contains( layout.panel, layout.keybar ) );
        CHECK_FALSE( layout.body.intersects( layout.keybar ) );
        CHECK( w::keybar_shown_text() == w::keybar_text( w::keybar_context_now() ) );

        // Companion panel must not steal map clicks outside its own rectangle.
        const float inside_x = layout.panel.x + layout.panel.width * 0.5f;
        const float inside_y = layout.panel.y + layout.panel.height * 0.5f;
        CHECK( w::mouse_over_panel( inside_x, inside_y ) );
        const float outside_x = 8.0f;
        const float outside_y = display.y - 8.0f;
        CHECK_FALSE( w::mouse_over_panel( outside_x, outside_y ) );
        CHECK_FALSE( cata_imgui::want_capture_mouse( false ) );

        // Right-click menu opened at bottom-right corner clamps inside viewport.
        io.MousePos = ImVec2( display.x - 4.0f, display.y - 4.0f );
        w::on_right_click( east );
        draw_world();
        draw_world();
        const w::world_context_menu_state &menu = w::context_menu_state_for_test();
        REQUIRE( menu.valid );
        CHECK( menu.window.x >= -0.5f );
        CHECK( menu.window.y >= -0.5f );
        CHECK( menu.window.x + menu.window.width <= display.x + 0.5f );
        CHECK( menu.window.y + menu.window.height <= display.y + 0.5f );
        REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
        draw_world();
        draw_world();
        CHECK_FALSE( w::context_menu_open() );

        // F1 key table modal fits within viewport without clipping.
        REQUIRE( w::handle_key( SDLK_F1, false ) );
        draw_world();
        draw_world();
        ImGuiWindow *table = find_active_window( "键位表" );
        REQUIRE( table != nullptr );
        CHECK( table->Pos.x >= -0.5f );
        CHECK( table->Pos.y >= -0.5f );
        CHECK( table->Pos.x + table->Size.x <= display.x + 0.5f );
        CHECK( table->Pos.y + table->Size.y <= display.y + 0.5f );
        CHECK( table->ContentSize.x <= table->Size.x + 1.0f );
        CHECK( table->ContentSize.y <= table->Size.y + 1.0f );
        REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
        draw_world();
        draw_world();
        CHECK_FALSE( w::keys_help_open() );

        // --- Part 2: Map hover card (0.8-5) ---
        ui2::shell::close_all();
        REQUIRE_FALSE( w::is_open() );
        mv::set_hover( east );
        io.MousePos = ImVec2( 100.0f, 100.0f );
        const auto draw_map_card = []() {
            ImGui::NewFrame();
            mv::draw();
            ImGui::EndFrame();
        };
        draw_map_card();
        draw_map_card();

        ImGuiWindow *hover_win = find_active_window( "##map_hover" );
        REQUIRE( hover_win != nullptr );
        CHECK( hover_win->Pos.x >= 0.0f );
        CHECK( hover_win->Pos.y >= 0.0f );
        CHECK( hover_win->Pos.x + hover_win->Size.x <= display.x + 0.5f );
        CHECK( hover_win->Pos.y + hover_win->Size.y <= display.y + 0.5f );
        CHECK( ( hover_win->Flags & ImGuiWindowFlags_NoInputs ) != 0 );

        const mv::card_rect card = mv::last_card_rect();
        REQUIRE( card.valid() );
        CHECK( card.x >= 0.0f );
        CHECK( card.y >= 0.0f );
        CHECK( card.x + card.width <= display.x + 0.5f );
        CHECK( card.y + card.height <= display.y + 0.5f );
        CHECK( ( mv::last_card_flags() & ImGuiWindowFlags_NoInputs ) != 0 );

        // Moving pointer directly over the hover card must NOT capture mouse clicks.
        io.MousePos = ImVec2( card.x + card.width * 0.5f, card.y + card.height * 0.5f );
        draw_map_card();
        CHECK_FALSE( io.WantCaptureMouse );
        mv::clear_hover();
    }
}

TEST_CASE( "ui2 map hover card stays exempt from keybar, F1, context menu and ui2::list",
           "[ui][ui2_world][ui2_list]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();

    world_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );

    g_list_draw_count = 0;
    ui2::list::set_row_draw_observer_for_test( count_list_row_draw );

    // Map hover card renders pure tile readout with NoInputs and no popups/list.
    mv::set_hover( east );
    io.MousePos = ImVec2( 120.0f, 120.0f );
    ImGui::NewFrame();
    mv::draw();
    CHECK_FALSE( ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                     ImGuiPopupFlags_AnyPopupLevel ) );
    ImGui::EndFrame();

    const mv::card_rect card = mv::last_card_rect();
    REQUIRE( card.valid() );
    CHECK( ( mv::last_card_flags() & ImGuiWindowFlags_NoInputs ) != 0 );
    CHECK( g_list_draw_count == 0 );

    // Right-clicking over the map hover card opens no popup and does not capture clicks.
    io.MousePos = ImVec2( card.x + card.width * 0.5f, card.y + card.height * 0.5f );
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, true );
    ImGui::NewFrame();
    mv::draw();
    CHECK_FALSE( ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                     ImGuiPopupFlags_AnyPopupLevel ) );
    CHECK_FALSE( io.WantCaptureMouse );
    ImGui::EndFrame();
    io.AddMouseButtonEvent( ImGuiMouseButton_Right, false );

    // While the world companion panel is open, the map hover card yields cleanly,
    // and neither surface forces ui2::list.
    w::set_open( true );
    w::on_left_click( east );
    ImGui::NewFrame();
    w::draw();
    mv::draw();
    ImGui::EndFrame();
    CHECK_FALSE( mv::last_card_rect().valid() );
    CHECK( g_list_draw_count == 0 );
}

TEST_CASE( "ui2 world catalog labels every curtain and window layer and closes terrain and curtain layers in one order",
           "[ui][ui2_world][map]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    // The avatar must be inside a roofed interior so OPENCLOSE_INSIDE curtains
    // can be opened and closed from the world catalog.
    for( int dx = -5; dx <= 5; ++dx ) {
        for( int dy = -5; dy <= 5; ++dy ) {
            here.ter_set( origin + tripoint_rel_ms( dx, dy, 1 ), ter_id( "t_floor" ) );
            if( dx >= -4 && dx <= 4 && dy >= -4 && dy <= 4 ) {
                here.ter_set( origin + tripoint_rel_ms( dx, dy, 0 ), ter_id( "t_floor" ) );
            }
        }
    }
    here.invalidate_map_cache( 0 );
    here.build_map_cache( 0, true );
    REQUIRE_FALSE( here.is_outside( origin ) );
    here.i_clear( east );
    here.furn_set( east, f_null );
    here.ter_set( east, ter_id( "t_curtains" ) );

    const auto action_of = []( const std::vector<w::tile_action_item> &items,
                               w::action_kind kind ) -> const w::tile_action_item * {
        const auto found = std::ranges::find( items, kind, &w::tile_action_item::kind );
        return found == items.end() ? nullptr : &*found;
    };

    auto items = w::world_tile_action_catalog( east );
    REQUIRE( action_of( items, w::action_kind::open ) != nullptr );
    REQUIRE( action_of( items, w::action_kind::close ) != nullptr );
    CHECK( action_of( items, w::action_kind::open )->label == "拉开窗帘" );
    CHECK( action_of( items, w::action_kind::open )->enabled );
    CHECK_FALSE( action_of( items, w::action_kind::close )->enabled );

    REQUIRE( here.open_door( &get_avatar(), east, true ) );
    CHECK( here.ter( east ) == ter_id( "t_window_domestic" ) );
    items = w::world_tile_action_catalog( east );
    CHECK( action_of( items, w::action_kind::open )->label == "打开窗户" );
    CHECK( action_of( items, w::action_kind::open )->enabled );
    CHECK( action_of( items, w::action_kind::close )->label == "拉上窗帘" );
    CHECK( action_of( items, w::action_kind::close )->enabled );

    REQUIRE( here.open_door( &get_avatar(), east, true ) );
    CHECK( here.ter( east ) == ter_id( "t_window_open" ) );
    items = w::world_tile_action_catalog( east );
    CHECK( action_of( items, w::action_kind::open )->label == "打开窗户" );
    CHECK_FALSE( action_of( items, w::action_kind::open )->enabled );
    CHECK( action_of( items, w::action_kind::close )->label == "关闭窗户" );
    CHECK( action_of( items, w::action_kind::close )->enabled );

    REQUIRE( here.close_door( east, true, false ) );
    CHECK( here.ter( east ) == ter_id( "t_window_domestic" ) );
    items = w::world_tile_action_catalog( east );
    CHECK( action_of( items, w::action_kind::close )->label == "拉上窗帘" );
    CHECK( action_of( items, w::action_kind::close )->enabled );

    REQUIRE( here.close_door( east, true, false ) );
    CHECK( here.ter( east ) == ter_id( "t_curtains" ) );
    items = w::world_tile_action_catalog( east );
    CHECK( action_of( items, w::action_kind::open )->label == "拉开窗帘" );
    CHECK( action_of( items, w::action_kind::open )->enabled );

    // Double curtain overlay: terrain open/close order is terrain first, so
    // opening and closing walk the terrain window cycle without the furniture
    // curtain swallowing the close step. The furniture closes once terrain has
    // no close link left.
    here.ter_set( east, ter_id( "t_window_domestic" ) );
    here.furn_set( east, furn_id( "f_curtain_open" ) );
    REQUIRE( here.open_door( &get_avatar(), east, true ) );
    CHECK( here.ter( east ) == ter_id( "t_window_open" ) );
    CHECK( here.furn( east ) == furn_id( "f_curtain_open" ) );
    REQUIRE( here.close_door( east, true, false ) );
    CHECK( here.ter( east ) == ter_id( "t_window_domestic" ) );
    CHECK( here.furn( east ) == furn_id( "f_curtain_open" ) );
    REQUIRE( here.close_door( east, true, false ) );
    CHECK( here.ter( east ) == ter_id( "t_curtains" ) );
    CHECK( here.furn( east ) == furn_id( "f_curtain_open" ) );
    REQUIRE( here.close_door( east, true, false ) );
    CHECK( here.ter( east ) == ter_id( "t_curtains" ) );
    CHECK( here.furn( east ) == furn_id( "f_curtain" ) );
}

TEST_CASE( "ui2 world catalog prechecks vehicle door and curtain close and runs open-close state",
           "[ui][ui2_world][map][vehicle]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    const auto action_of = []( const std::vector<w::tile_action_item> &items,
                               w::action_kind kind ) -> const w::tile_action_item * {
        const auto found = std::ranges::find( items, kind, &w::tile_action_item::kind );
        return found == items.end() ? nullptr : &*found;
    };

    SECTION( "vehicle door" ) {
        here.i_clear( east );
        vehicle *veh = here.add_vehicle( vproto_id( "none" ), east, 0_degrees, 0, 0 );
        REQUIRE( veh != nullptr );
        REQUIRE( veh->install_part( tripoint_mnt_veh::zero(), vpart_id( "frame_vertical" ), true ) >= 0 );
        const int door = veh->install_part( tripoint_mnt_veh::zero(), vpart_id( "door" ), true );
        REQUIRE( door >= 0 );
        here.add_vehicle_to_cache( veh );
        REQUIRE_FALSE( veh->is_open( door ) );

        auto items = w::world_tile_action_catalog( east );
        REQUIRE( action_of( items, w::action_kind::open ) != nullptr );
        REQUIRE( action_of( items, w::action_kind::close ) != nullptr );
        CHECK( action_of( items, w::action_kind::open )->enabled );
        CHECK_FALSE( action_of( items, w::action_kind::close )->enabled );

        veh->open( door );
        REQUIRE( veh->is_open( door ) );
        items = w::world_tile_action_catalog( east );
        CHECK( action_of( items, w::action_kind::close )->enabled );
        CHECK( w::default_action_for( east ) == w::action_kind::close );

        veh->close( door );
        CHECK_FALSE( veh->is_open( door ) );
        items = w::world_tile_action_catalog( east );
        CHECK_FALSE( action_of( items, w::action_kind::close )->enabled );
    }

    SECTION( "vehicle curtain" ) {
        here.i_clear( east );
        vehicle *veh = here.add_vehicle( vproto_id( "none" ), east, 0_degrees, 0, 0 );
        REQUIRE( veh != nullptr );
        REQUIRE( veh->install_part( tripoint_mnt_veh::zero(), vpart_id( "frame_vertical" ), true ) >= 0 );
        const int curtain = veh->install_part( tripoint_mnt_veh::zero(), vpart_id( "v_curtain" ), true );
        REQUIRE( curtain >= 0 );
        here.add_vehicle_to_cache( veh );
        // The curtain is OPENCLOSE_INSIDE, so the avatar shares its vehicle.
        get_avatar().setpos( east );
        REQUIRE( here.veh_at( east ).has_value() );

        veh->open( curtain );
        REQUIRE( veh->is_open( curtain ) );
        const auto items = w::world_tile_action_catalog( east );
        REQUIRE( action_of( items, w::action_kind::close ) != nullptr );
        CHECK( action_of( items, w::action_kind::close )->enabled );

        veh->close( curtain );
        CHECK_FALSE( veh->is_open( curtain ) );
        const auto closed_items = w::world_tile_action_catalog( east );
        CHECK_FALSE( action_of( closed_items, w::action_kind::close )->enabled );
    }
}

TEST_CASE( "ui2 world catalog adds contextual map actions only when their target exists",
           "[ui][ui2_world]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    avatar &you = get_avatar();
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    const auto action_of = []( const std::vector<w::tile_action_item> &items,
                               const std::string &action_id ) -> const w::tile_action_item * {
        const auto found = std::ranges::find( items, action_id, &w::tile_action_item::action_id );
        return found == items.end() ? nullptr : &*found;
    };

    SECTION( "locked door offers pry or unlock" ) {
        here.i_clear( east );
        here.ter_set( east, ter_id( "t_door_locked" ) );
        const auto items = w::world_tile_action_catalog( east );
        const w::tile_action_item *unlock = action_of( items, "unlock" );
        REQUIRE( unlock != nullptr );
        CHECK( unlock->label == "撬锁/解锁" );
        CHECK( unlock->enabled );
    }

    SECTION( "stairs offer up and down only on their own tile" ) {
        here.ter_set( origin, ter_id( "t_stairs_up" ) );
        auto items = w::world_tile_action_catalog( origin );
        const w::tile_action_item *up = action_of( items, "move_up" );
        REQUIRE( up != nullptr );
        CHECK( up->label == "上楼" );
        CHECK( up->enabled );
        CHECK( action_of( items, "move_down" ) == nullptr );

        here.ter_set( origin, ter_id( "t_stairs_down" ) );
        items = w::world_tile_action_catalog( origin );
        const w::tile_action_item *down = action_of( items, "move_down" );
        REQUIRE( down != nullptr );
        CHECK( down->label == "下楼" );
        CHECK( down->enabled );
        CHECK( action_of( items, "move_up" ) == nullptr );
    }

    SECTION( "corpse offers butcher when a tool is wielded" ) {
        here.ter_set( origin, ter_id( "t_floor" ) );
        here.i_clear( origin );
        here.add_item_or_charges( origin,
                                  item::make_corpse( mtype_id( "mon_zombie" ), calendar::turn, "" ) );
        you.wield( item::spawn( "knife_combat" ) );
        REQUIRE( you.is_armed() );
        const auto items = w::world_tile_action_catalog( origin );
        const w::tile_action_item *butcher = action_of( items, "butcher" );
        REQUIRE( butcher != nullptr );
        CHECK( butcher->label == "屠宰" );
        CHECK( butcher->enabled );
    }

    SECTION( "non-hostile npc offers talk and trade" ) {
        here.i_clear( east );
        spawn_npc( east, "test_talker" );
        const auto items = w::world_tile_action_catalog( east );
        const w::tile_action_item *talk = action_of( items, "talk_trade" );
        REQUIRE( talk != nullptr );
        CHECK( talk->label == "对话 / 交易" );
        CHECK( talk->enabled );
    }

    SECTION( "vehicle tile with controls in reach offers drive" ) {
        here.i_clear( east );
        vehicle *veh = here.add_vehicle( vproto_id( "none" ), east, 0_degrees, 0, 0 );
        REQUIRE( veh != nullptr );
        REQUIRE( veh->install_part( tripoint_mnt_veh::zero(), vpart_id( "frame_vertical" ), true ) >= 0 );
        REQUIRE( veh->install_part( tripoint_mnt_veh::zero(), vpart_id( "controls" ), true ) >= 0 );
        here.add_vehicle_to_cache( veh );
        const auto items = w::world_tile_action_catalog( east );
        const w::tile_action_item *drive = action_of( items, "control_vehicle" );
        REQUIRE( drive != nullptr );
        CHECK( drive->label == "控制/驾驶车辆" );
        CHECK( drive->enabled );
    }

    SECTION( "vehicle trunk tile disables drive when controls are out of reach" ) {
        here.i_clear( east );
        vehicle *veh = here.add_vehicle( vproto_id( "none" ), east, 0_degrees, 0, 0 );
        REQUIRE( veh != nullptr );
        REQUIRE( veh->install_part( tripoint_mnt_veh::zero(), vpart_id( "frame_vertical" ), true ) >= 0 );
        REQUIRE( veh->install_part( tripoint_mnt_veh( 2, 0, 0 ), vpart_id( "controls" ), true ) >= 0 );
        here.add_vehicle_to_cache( veh );
        const auto items = w::world_tile_action_catalog( east );
        const w::tile_action_item *drive = action_of( items, "control_vehicle" );
        REQUIRE( drive != nullptr );
        CHECK_FALSE( drive->enabled );
        CHECK( drive->reason == "够不到这辆载具的控制装置" );
    }

    SECTION( "hostile monster offers fire only while holding a ranged weapon" ) {
        here.i_clear( east );
        monster *mon = g->place_critter_at( mtype_id( "mon_zombie" ), east );
        REQUIRE( mon != nullptr );
        REQUIRE( mon->attitude_to( you ) == Attitude::A_HOSTILE );
        auto items = w::world_tile_action_catalog( east );
        CHECK( action_of( items, "fire" ) == nullptr );

        you.wield( item::spawn( "glock_19" ) );
        REQUIRE( you.primary_weapon().is_gun() );
        items = w::world_tile_action_catalog( east );
        const w::tile_action_item *fire = action_of( items, "fire" );
        REQUIRE( fire != nullptr );
        CHECK( fire->label == "瞄准 / 射击" );
        CHECK( fire->enabled );
    }

    SECTION( "two item stacks offer pickup all while one stack keeps the base catalog" ) {
        here.i_clear( east );
        here.add_item_or_charges( east, item::spawn( "bottle_plastic" ) );
        CHECK( w::world_tile_action_catalog( east ).size() == 5 );
        here.add_item_or_charges( east, item::spawn( "rock" ) );
        const auto items = w::world_tile_action_catalog( east );
        const w::tile_action_item *pick_all = action_of( items, "pickup_all" );
        REQUIRE( pick_all != nullptr );
        CHECK( pick_all->label == "全部拾取" );
        CHECK( pick_all->enabled );
    }

    SECTION( "vehicle cargo shares pickup and pickup all eligibility criteria" ) {
        here.i_clear( east );
        vehicle *cart = here.add_vehicle( vproto_id( "shopping_cart" ), east, 0_degrees, 0, 0 );
        REQUIRE( cart != nullptr );
        const std::optional<vpart_reference> cargo =
            here.veh_at( east ).part_with_feature( "CARGO", true );
        REQUIRE( cargo.has_value() );
        cargo->vehicle().get_items( cargo->part_index() ).clear();
        REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "bottle_plastic" ) ) );
        auto items = w::world_tile_action_catalog( east );
        REQUIRE( action_of( items, "pickup" ) != nullptr );
        CHECK( action_of( items, "pickup" )->enabled );
        CHECK( action_of( items, "pickup_all" ) == nullptr );

        REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "rock" ) ) );
        items = w::world_tile_action_catalog( east );
        const w::tile_action_item *pick_all = action_of( items, "pickup_all" );
        REQUIRE( pick_all != nullptr );
        CHECK( pick_all->enabled );
    }
}

TEST_CASE( "ui2 world shell-only map clicks share the catalog menu and left default",
           "[ui][ui2_world]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();

    world_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    const auto frame = []() {
        ImGui::NewFrame();
        w::draw();
        ImGui::EndFrame();
    };

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    w::set_open( false );
    REQUIRE( cata_imgui::is_open() );
    REQUIRE_FALSE( w::is_open() );

    io.MousePos = ImVec2( 400.0f, 300.0f );
    w::on_right_click( east );
    frame();
    frame();
    REQUIRE( w::context_menu_open() );
    CHECK( cata_imgui::want_capture_keyboard() );
    CHECK_FALSE( cata_imgui::want_text_input() );
    const w::world_context_menu_state &menu = w::context_menu_state_for_test();
    REQUIRE( menu.valid );
    CHECK( menu.open );
    const std::vector<w::tile_action_item> expected = w::world_tile_action_catalog( east );
    REQUIRE( menu.items.size() == expected.size() );
    for( size_t i = 0; i < expected.size(); ++i ) {
        CHECK( menu.items[i].kind == expected[i].kind );
        CHECK( menu.items[i].label == expected[i].label );
    }

    CHECK( w::handle_key( SDLK_ESCAPE, false ) );
    frame();
    frame();
    CHECK_FALSE( w::context_menu_open() );
    CHECK_FALSE( cata_imgui::want_capture_keyboard() );

    w::on_left_click( east );
    w::request req;
    REQUIRE( w::take_request( req ) );
    CHECK( req.kind == w::action_kind::pickup );
    CHECK( req.target == east );
}

TEST_CASE( "ui2 world F10 hide collapses popup and releases map right click",
           "[ui][ui2_world][overlay_kb]" )
{
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    const override_option keybar( "UI2_KEYBAR", "true" );

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open( ui2::shell::panel::world );
    REQUIRE( cata_imgui::is_open() );
    REQUIRE( w::is_open() );
    runtime.render();
    runtime.render();

    w::on_right_click( east );
    runtime.render();
    runtime.render();
    REQUIRE( w::context_menu_open() );
    CHECK( w::context_menu_state_for_test().valid );
    w::set_hover( east );
    REQUIRE( w::hovered_tile() == east );

    const SDL_Event f10_down = ui2_test::make_key_event(
                                   runtime.window, SDL_EVENT_KEY_DOWN, SDLK_F10,
                                   SDL_SCANCODE_F10 );
    CHECK( cata_imgui::process_event( f10_down ) );
    runtime.render();
    const SDL_Event f10_up = ui2_test::make_key_event(
                                 runtime.window, SDL_EVENT_KEY_UP, SDLK_F10,
                                 SDL_SCANCODE_F10 );
    cata_imgui::process_event( f10_up );
    runtime.render();

    CHECK_FALSE( cata_imgui::is_open() );
    CHECK( w::is_open() );
    CHECK_FALSE( w::context_menu_open() );
    CHECK_FALSE( w::context_menu_state_for_test().valid );
    CHECK_FALSE( cata_imgui::want_capture_mouse() );
    CHECK_FALSE( w::hovered_tile().has_value() );
    CHECK( cata_imgui::world_mouse_allowed( {
        .synthetic = false,
        .overlay_open = cata_imgui::is_open(),
        .overlay_owns_mouse = cata_imgui::want_capture_mouse(),
    } ) );

    const SDL_Event right_down = ui2_test::make_mouse_button(
                                     runtime.window, true, 120.0f, 360.0f, SDL_BUTTON_RIGHT );
    CHECK_FALSE( cata_imgui::process_event( right_down ) );
    CHECK_FALSE( w::context_menu_open() );
}

TEST_CASE( "ui2 world shell-only context menu consumes text input letters",
           "[ui][ui2_world][overlay_kb]" )
{
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();
    const override_option keybar( "UI2_KEYBAR", "true" );

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    w::set_open( false );
    REQUIRE( cata_imgui::is_open() );
    REQUIRE_FALSE( w::is_open() );
    runtime.render();
    runtime.render();

    w::on_right_click( east );
    runtime.render();
    runtime.render();
    REQUIRE( w::context_menu_open() );
    CHECK( cata_imgui::want_capture_keyboard() );
    CHECK_FALSE( cata_imgui::want_text_input() );

    SDL_Event text_input{};
    text_input.type = SDL_EVENT_TEXT_INPUT;
    text_input.text.windowID = SDL_GetWindowID( runtime.window );
    text_input.text.text = "g";
    CHECK( cata_imgui::process_event( text_input ) );
    runtime.render();
    CHECK_FALSE( w::has_request() );
    CHECK( w::context_menu_open() );
}

TEST_CASE( "ui2 world catalog rejects out of bounds and hidden extra actions",
           "[ui][ui2_world]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    avatar &you = get_avatar();

    const tripoint_bub_ms oob = tripoint_bub_ms( -1000, -1000, 0 );
    REQUIRE_FALSE( here.inbounds( oob ) );
    CHECK( w::world_tile_action_catalog( oob ).empty() );
    CHECK( w::default_action_for( oob ) == w::action_kind::none );

    you.add_effect( efftype_id( "blind" ), 1_days );
    you.recalc_sight_limits();
    you.wield( item::spawn( "glock_19" ) );
    REQUIRE( you.primary_weapon().is_gun() );

    const tripoint_bub_ms hidden_curtain = origin + tripoint_rel_ms::east() * 5;
    here.ter_set( hidden_curtain, ter_id( "t_curtains" ) );
    here.furn_set( hidden_curtain, f_null );
    here.i_clear( hidden_curtain );
    REQUIRE_FALSE( you.sees( hidden_curtain ) );

    const tripoint_bub_ms hidden_locked = origin + tripoint_rel_ms::east() * 5 +
                                          tripoint_rel_ms::north();
    here.ter_set( hidden_locked, ter_id( "t_door_locked" ) );
    here.furn_set( hidden_locked, f_null );
    REQUIRE_FALSE( you.sees( hidden_locked ) );

    const tripoint_bub_ms hidden_enemy = origin + tripoint_rel_ms::east() * 5 +
                                         tripoint_rel_ms::south();
    here.ter_set( hidden_enemy, ter_id( "t_grass" ) );
    here.furn_set( hidden_enemy, f_null );
    here.i_clear( hidden_enemy );
    here.add_item_or_charges( hidden_enemy, item::spawn( "bottle_plastic" ) );
    here.add_item_or_charges( hidden_enemy, item::spawn( "rock" ) );
    REQUIRE( g->place_critter_at( mtype_id( "mon_zombie" ), hidden_enemy ) != nullptr );
    REQUIRE_FALSE( you.sees( hidden_enemy ) );

    const tripoint_bub_ms hidden_npc = origin + tripoint_rel_ms::east() * 5 +
                                       tripoint_rel_ms::north() * 2;
    here.ter_set( hidden_npc, ter_id( "t_grass" ) );
    here.furn_set( hidden_npc, f_null );
    here.i_clear( hidden_npc );
    spawn_npc( hidden_npc, "test_talker" );
    REQUIRE_FALSE( you.sees( hidden_npc ) );

    const tripoint_bub_ms hidden_vehicle = origin + tripoint_rel_ms::east() * 5 +
                                           tripoint_rel_ms::south() * 2;
    here.ter_set( hidden_vehicle, ter_id( "t_floor" ) );
    here.furn_set( hidden_vehicle, f_null );
    here.i_clear( hidden_vehicle );
    vehicle *cart = here.add_vehicle( vproto_id( "shopping_cart" ), hidden_vehicle, 0_degrees, 0, 0 );
    REQUIRE( cart != nullptr );
    const std::optional<vpart_reference> cargo =
        here.veh_at( hidden_vehicle ).part_with_feature( "CARGO", true );
    REQUIRE( cargo.has_value() );
    cargo->vehicle().get_items( cargo->part_index() ).clear();
    REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "bottle_plastic" ) ) );
    REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "rock" ) ) );
    REQUIRE_FALSE( you.sees( hidden_vehicle ) );

    for( const tripoint_bub_ms &hidden : { hidden_curtain, hidden_locked, hidden_enemy,
                                           hidden_npc, hidden_vehicle } ) {
        const std::vector<w::tile_action_item> items = w::world_tile_action_catalog( hidden );
        REQUIRE( items.size() == 5 );
        // Unseen tiles must never leak terrain-specific labels (e.g. curtain/window),
        // while still rendering stable non-empty Chinese labels for open/close.
        CHECK( items[2].kind == w::action_kind::open );
        CHECK( items[2].label == "开门" );
        CHECK( items[3].kind == w::action_kind::close );
        CHECK( items[3].label == "关门" );
        for( const w::tile_action_item &item : items ) {
            CHECK_FALSE( item.label.empty() );
        }
        CHECK( std::ranges::none_of( items, []( const w::tile_action_item &item ) {
            return item.action_id == "unlock" || item.action_id == "move_up" ||
                   item.action_id == "move_down" || item.action_id == "butcher" ||
                   item.action_id == "pickup_all" || item.action_id == "talk_trade" ||
                   item.action_id == "control_vehicle" || item.action_id == "fire";
        } ) );
    }
}

TEST_CASE( "ui2 world catalog pickup all and fire execute through handle_action",
           "[ui][ui2_world]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    avatar &you = get_avatar();
    const tripoint_bub_ms east = origin + tripoint_rel_ms::east();

    world_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    const auto frame = []() {
        ImGui::NewFrame();
        w::draw();
        ImGui::EndFrame();
    };
    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    w::set_open( true );

    const auto queue_menu_action = [&]( const tripoint_bub_ms &tile,
                                        w::action_kind kind ) -> bool {
        io.MousePos = ImVec2( 400.0f, 300.0f );
        w::on_right_click( tile );
        frame();
        frame();
        if( !w::context_menu_open() ) {
            return false;
        }
        const w::world_context_menu_state &menu = w::context_menu_state_for_test();
        int target = -1;
        for( int i = 0; i < static_cast<int>( menu.items.size() ); ++i ) {
            if( menu.items[static_cast<size_t>( i )].kind == kind ) {
                target = i;
            }
        }
        if( target < 0 ) {
            return false;
        }
        for( int guard = 0; guard < 32 &&
             w::context_menu_state_for_test().cursor != target; ++guard ) {
            if( !w::handle_key( SDLK_DOWN, false ) ) {
                return false;
            }
            frame();
        }
        if( w::context_menu_state_for_test().cursor != target ) {
            return false;
        }
        if( !w::handle_key( SDLK_RETURN, false ) ) {
            return false;
        }
        frame();
        return w::has_request();
    };

    SECTION( "ground pickup all moves every item stack" ) {
        here.i_clear( east );
        here.add_item_or_charges( east, item::spawn( "bottle_plastic" ) );
        here.add_item_or_charges( east, item::spawn( "rock" ) );
        you.set_moves( 1000 );
        REQUIRE( queue_menu_action( east, w::action_kind::pickup_all ) );
        game_action_input_probe::handle_action( *g );
        CHECK( here.i_at( east ).empty() );
        CHECK( w::last_result() == "已全部拾取" );
    }

    SECTION( "vehicle cargo pickup all moves every cargo item" ) {
        here.i_clear( east );
        vehicle *cart = here.add_vehicle( vproto_id( "shopping_cart" ), east, 0_degrees, 0, 0 );
        REQUIRE( cart != nullptr );
        const std::optional<vpart_reference> cargo =
            here.veh_at( east ).part_with_feature( "CARGO", true );
        REQUIRE( cargo.has_value() );
        cargo->vehicle().get_items( cargo->part_index() ).clear();
        REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "bottle_plastic" ) ) );
        REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "rock" ) ) );
        you.set_moves( 1000 );
        REQUIRE( queue_menu_action( east, w::action_kind::pickup_all ) );
        game_action_input_probe::handle_action( *g );
        CHECK( cargo->vehicle().get_items( cargo->part_index() ).empty() );
        CHECK( w::last_result() == "已全部拾取" );
    }

    SECTION( "vehicle cargo only pickup enters pickup flow" ) {
        here.i_clear( east );
        vehicle *cart = here.add_vehicle( vproto_id( "shopping_cart" ), east, 0_degrees, 0, 0 );
        REQUIRE( cart != nullptr );
        const std::optional<vpart_reference> cargo =
            here.veh_at( east ).part_with_feature( "CARGO", true );
        REQUIRE( cargo.has_value() );
        cargo->vehicle().get_items( cargo->part_index() ).clear();
        REQUIRE_FALSE( cargo->vehicle().add_item( cargo->part(), item::spawn( "bottle_plastic" ) ) );
        REQUIRE( pickup::pickup_items_at( east ).size() == 1 );
        REQUIRE( here.i_at( east ).empty() );

        REQUIRE( queue_menu_action( east, w::action_kind::pickup ) );
        inp_mngr.queue_input_event( input_event( KEY_ESCAPE, input_event_t::keyboard ) );
        game_action_input_probe::handle_action( *g );
        CHECK( w::last_result() == "已进入拾取流程" );
        CHECK_FALSE( static_cast<bool>( you.activity ) );
        CHECK( cata_imgui::is_open() );
    }

    SECTION( "target_ui run enters with overlay hidden and restores it on abort" ) {
        arm_character( you, "glock_19", {}, "9mm" );
        REQUIRE( you.primary_weapon().is_gun() );
        auto aim = aim_activity_actor::use_wielded();
        aim->abort_if_no_targets = true;
        you.assign_activity( std::make_unique<player_activity>( std::move( aim ) ), false );
        REQUIRE( static_cast<bool>( you.activity ) );
        REQUIRE( cata_imgui::is_open() );

        you.activity->do_turn( you );

        CHECK( cata_imgui::is_open() );
        if( you.activity ) {
            you.activity->set_to_null();
        }
    }

    SECTION( "fire isolates the targeting flow and restores the overlay" ) {
        here.i_clear( east );
        REQUIRE( g->place_critter_at( mtype_id( "mon_zombie" ), east ) != nullptr );
        you.wield( item::spawn( "glock_19" ) );
        REQUIRE( you.primary_weapon().is_gun() );
        REQUIRE( queue_menu_action( east, w::action_kind::fire ) );
        REQUIRE( cata_imgui::is_open() );
        game_action_input_probe::handle_action( *g );
        CHECK( w::last_result() == "已进入瞄准 / 射击流程" );
        CHECK( cata_imgui::is_open() );
        CHECK( static_cast<bool>( you.activity ) );
        if( you.activity ) {
            you.activity->set_to_null();
        }
    }
}

TEST_CASE( "ui2 world right-click on single-action tile opens the shared menu without examining",
           "[ui][ui2_world][overlay_kb]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    const tripoint_bub_ms wall = origin + tripoint_rel_ms::east();
    here.ter_set( wall, ter_id( "t_wall" ) );
    here.furn_set( wall, f_null );
    here.i_clear( wall );
    REQUIRE( get_avatar().sees( wall ) );

    const std::vector<w::tile_action_item> catalog = w::tile_actions_for( wall );
    REQUIRE( catalog.size() == 5 );
    REQUIRE( std::ranges::count_if( catalog, []( const w::tile_action_item &item ) {
        return item.enabled;
    } ) == 1 );
    REQUIRE( catalog.front().kind == w::action_kind::examine );
    REQUIRE( catalog.front().enabled );

    for( const bool with_world_panel : { false, true } ) {
        INFO( "world panel open " << with_world_panel );
        w::set_open( false );
        w::reset_session();
        if( !cata_imgui::is_open() ) {
            cata_imgui::toggle();
        }
        world_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        const override_option keybar( "UI2_KEYBAR", "true" );
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
        const auto frame = []() {
            ImGui::NewFrame();
            w::draw();
            ImGui::EndFrame();
        };
        w::set_open( with_world_panel );

        io.MousePos = ImVec2( 400.0f, 300.0f );
        w::on_right_click( wall );
        frame();
        frame();

        REQUIRE( w::context_menu_open() );
        CHECK_FALSE( w::has_request() );
        CHECK( w::selected_tile() == wall );
        const w::world_context_menu_state &menu = w::context_menu_state_for_test();
        REQUIRE( menu.valid );
        CHECK( menu.open );
        CHECK( menu.cancel_visible );
        REQUIRE( menu.items.size() == catalog.size() );
        CHECK( menu.items.front().kind == w::action_kind::examine );

        // A letter shortcut must stay swallowed by the menu instead of firing
        // the single enabled examine action behind it.
        CHECK( w::handle_key( 'e', false ) );
        frame();
        frame();
        CHECK_FALSE( w::has_request() );
        CHECK( w::context_menu_open() );

        CHECK( w::handle_key( SDLK_ESCAPE, false ) );
        frame();
        frame();
        CHECK_FALSE( w::context_menu_open() );
        CHECK( w::selected_tile() == wall );
        CHECK_FALSE( w::has_request() );
        cata_imgui::toggle();
    }
}

TEST_CASE( "ui2 world real mouse right click opens the catalog menu on single-action, empty, boundary and multi-action tiles",
           "[ui][ui2_world][overlay_kb]" )
{
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    world_test_scope scope;
    const override_option keybar( "UI2_KEYBAR", "true" );
    const override_option animations( "ANIMATIONS", "false" );

    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    avatar &you = get_avatar();
    you.set_moves( 1000 );

    const tripoint_bub_ms wall = origin + tripoint_rel_ms::east();
    here.ter_set( wall, ter_id( "t_wall" ) );
    here.furn_set( wall, f_null );
    here.i_clear( wall );

    const tripoint_bub_ms empty = origin + tripoint_rel_ms::west();
    here.ter_set( empty, ter_id( "t_grass" ) );
    here.furn_set( empty, f_null );
    here.i_clear( empty );

    const tripoint_bub_ms multi = origin + tripoint_rel_ms::south();
    here.ter_set( multi, ter_id( "t_grass" ) );
    here.furn_set( multi, f_null );
    here.i_clear( multi );
    here.add_item_or_charges( multi, item::spawn( "bottle_plastic" ) );

    const tripoint_bub_ms boundary = origin + tripoint_rel_ms( -10, -6, 0 );
    here.ter_set( boundary, ter_id( "t_grass" ) );
    here.furn_set( boundary, f_null );
    here.i_clear( boundary );
    REQUIRE( here.inbounds( boundary ) );
    REQUIRE( you.sees( wall ) );
    REQUIRE( you.sees( empty ) );
    REQUIRE( you.sees( multi ) );

    const auto enabled_count = []( const tripoint_bub_ms & tile ) {
        return std::ranges::count_if( w::tile_actions_for( tile ),
        []( const w::tile_action_item & item ) {
            return item.enabled;
        } );
    };
    REQUIRE( enabled_count( wall ) == 1 );
    REQUIRE( enabled_count( empty ) >= 1 );
    REQUIRE( enabled_count( multi ) >= 2 );

    // 20x12 cells at 8x16 px starting at cell row 8 keep every click point below
    // the shell top bar and well left of the right-side world panel.
    const terrain_window_scope terrain( 12, 20, point( 0, 8 ), origin );
    const auto pixel_for_rel = []( int rx, int ry ) -> ImVec2 {
        const int cell_x = 10 + rx;
        const int cell_y = 6 + ry;
        return ImVec2( float( cell_x * 8 + 4 ), float( 8 * 16 + cell_y * 16 + 8 ) );
    };

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open( ui2::shell::panel::world );
    REQUIRE( cata_imgui::is_open() );
    REQUIRE( w::is_open() );
    w::set_open( true );
    runtime.render();
    runtime.render();

    struct tile_case {
        const char *label = "";
        tripoint_bub_ms tile;
        int rx = 0;
        int ry = 0;
    };
    const std::array<tile_case, 4> cases = { {
        { "single_action_wall", wall, 1, 0 },
        { "empty_tile", empty, -1, 0 },
        { "multi_action_tile", multi, 0, 1 },
        { "boundary_corner_tile", boundary, -10, -6 },
    } };

    for( const tile_case &entry : cases ) {
        INFO( "tile case " << entry.label
              << " pixel=(" << pixel_for_rel( entry.rx, entry.ry ).x << ","
              << pixel_for_rel( entry.rx, entry.ry ).y << ")" );
        const ImVec2 pixel = pixel_for_rel( entry.rx, entry.ry );

        // Real SDL/ImGui mouse route: motion + right down/up at a map pixel.
        // The overlay must leave map clicks to the game (process_event false).
        const SDL_Event move = ui2_test::make_mouse_motion( runtime.window, pixel.x, pixel.y );
        CHECK_FALSE( cata_imgui::process_event( move ) );
        runtime.render();
        const SDL_Event down = ui2_test::make_mouse_button(
                                   runtime.window, true, pixel.x, pixel.y, SDL_BUTTON_RIGHT );
        CHECK_FALSE( cata_imgui::process_event( down ) );
        runtime.render();
        const SDL_Event up = ui2_test::make_mouse_button(
                                 runtime.window, false, pixel.x, pixel.y, SDL_BUTTON_RIGHT );
        CHECK_FALSE( cata_imgui::process_event( up ) );
        runtime.render();
        runtime.render();
        CHECK_FALSE( cata_imgui::want_capture_mouse() );
        CHECK( cata_imgui::world_mouse_allowed( {
            .synthetic = false,
            .overlay_open = cata_imgui::is_open(),
            .overlay_owns_mouse = cata_imgui::want_capture_mouse(),
        } ) );

        // Feed the release sdltiles emits for that world-owned right click into
        // the production action dispatcher (ACTION_SEC_SELECT).
        input_event click( MOUSE_BUTTON_RIGHT, input_event_t::mouse );
        click.mouse_pos = point( static_cast<int>( pixel.x ), static_cast<int>( pixel.y ) );
        inp_mngr.queue_input_event( click );
        game_action_input_probe::handle_action( *g );
        runtime.render();
        runtime.render();
        runtime.render();

        REQUIRE( w::context_menu_open() );
        CHECK( w::selected_tile() == entry.tile );
        CHECK_FALSE( w::has_request() );
        CHECK( w::last_result().empty() );
        CHECK_FALSE( static_cast<bool>( you.activity ) );
        CHECK( cata_imgui::is_open() );
        CHECK( w::is_open() );
        const w::world_context_menu_state &menu = w::context_menu_state_for_test();
        REQUIRE( menu.valid );
        CHECK( menu.open );
        CHECK( menu.cancel_visible );
        const std::vector<w::tile_action_item> expected = w::tile_actions_for( entry.tile );
        REQUIRE( menu.items.size() == expected.size() );
        for( std::size_t i = 0; i < expected.size(); ++i ) {
            CHECK( menu.items[i].kind == expected[i].kind );
            CHECK( menu.items[i].enabled == expected[i].enabled );
        }
        if( entry.tile == wall ) {
            REQUIRE( enabled_count( entry.tile ) == 1 );
            CHECK( menu.items.front().kind == w::action_kind::examine );
            CHECK( menu.items.front().enabled );
            // The single enabled examine action was not auto-executed and no
            // SEC_SELECT look fallback ran.
            CHECK_FALSE( w::has_request() );
            CHECK_FALSE( static_cast<bool>( you.activity ) );
        }

        // Cancel entry is clickable through the same real ImGui mouse route and
        // closes the menu without queueing any action.
        const float cancel_x = menu.cancel_rect.x + menu.cancel_rect.width * 0.5f;
        const float cancel_y = menu.cancel_rect.y + menu.cancel_rect.height * 0.5f;
        const SDL_Event cancel_move = ui2_test::make_mouse_motion(
                                          runtime.window, cancel_x, cancel_y );
        CHECK( cata_imgui::process_event( cancel_move ) );
        runtime.render();
        const SDL_Event cancel_down = ui2_test::make_mouse_button(
                                          runtime.window, true, cancel_x, cancel_y );
        CHECK( cata_imgui::process_event( cancel_down ) );
        runtime.render();
        const SDL_Event cancel_up = ui2_test::make_mouse_button(
                                        runtime.window, false, cancel_x, cancel_y );
        CHECK( cata_imgui::process_event( cancel_up ) );
        runtime.render();
        runtime.render();
        runtime.render();
        CHECK_FALSE( w::context_menu_open() );
        CHECK_FALSE( w::has_request() );
        CHECK( w::last_result().empty() );
        CHECK_FALSE( static_cast<bool>( you.activity ) );
        CHECK( w::selected_tile() == entry.tile );
    }
}

TEST_CASE( "ui2 world right-click menu keeps keyboard priority over a non-world panel behind it",
           "[ui][ui2_world][overlay_kb]" )
{
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    world_test_scope scope;
    const override_option keybar( "UI2_KEYBAR", "true" );
    const override_option animations( "ANIMATIONS", "false" );

    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    avatar &you = get_avatar();
    you.set_moves( 1000 );
    you.wield( item::spawn( "glock_19" ) );
    REQUIRE( you.primary_weapon().is_gun() );

    const tripoint_bub_ms wall = origin + tripoint_rel_ms::east();
    here.ter_set( wall, ter_id( "t_wall" ) );
    here.furn_set( wall, f_null );
    here.i_clear( wall );
    REQUIRE( you.sees( wall ) );
    REQUIRE( std::ranges::count_if( w::tile_actions_for( wall ),
                                    []( const w::tile_action_item & item ) {
        return item.enabled;
    } ) == 1 );

    const terrain_window_scope terrain( 12, 20, point( 0, 8 ), origin );
    const ImVec2 pixel( float( 11 * 8 + 4 ), float( 8 * 16 + 6 * 16 + 8 ) );

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open( ui2::shell::panel::gear );
    REQUIRE( ui2::shell::active() == ui2::shell::panel::gear );
    runtime.render();
    runtime.render();

    // Real SDL right click at a map pixel outside the gear window.
    CHECK_FALSE( cata_imgui::process_event(
                     ui2_test::make_mouse_motion( runtime.window, pixel.x, pixel.y ) ) );
    runtime.render();
    CHECK_FALSE( cata_imgui::process_event(
                     ui2_test::make_mouse_button( runtime.window, true, pixel.x, pixel.y,
                             SDL_BUTTON_RIGHT ) ) );
    runtime.render();
    CHECK_FALSE( cata_imgui::process_event(
                     ui2_test::make_mouse_button( runtime.window, false, pixel.x, pixel.y,
                             SDL_BUTTON_RIGHT ) ) );
    runtime.render();

    input_event click( MOUSE_BUTTON_RIGHT, input_event_t::mouse );
    click.mouse_pos = point( static_cast<int>( pixel.x ), static_cast<int>( pixel.y ) );
    inp_mngr.queue_input_event( click );
    game_action_input_probe::handle_action( *g );
    runtime.render();
    runtime.render();
    runtime.render();

    REQUIRE( w::context_menu_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::gear );
    const w::world_context_menu_state &menu = w::context_menu_state_for_test();
    REQUIRE( menu.valid );
    REQUIRE( menu.items.size() == 5 );
    REQUIRE( menu.cursor == 0 );
    CHECK_FALSE( w::has_request() );

    // Real Down belongs to the world menu, not the gear panel behind it.
    const SDL_Event down = ui2_test::make_key_event(
                               runtime.window, SDL_EVENT_KEY_DOWN, SDLK_DOWN, SDL_SCANCODE_DOWN );
    CHECK( cata_imgui::process_event( down ) );
    runtime.render();
    const SDL_Event down_up = ui2_test::make_key_event(
                                  runtime.window, SDL_EVENT_KEY_UP, SDLK_DOWN, SDL_SCANCODE_DOWN );
    cata_imgui::process_event( down_up );
    runtime.render();
    CHECK( w::context_menu_state_for_test().cursor == 5 );

    // Real Escape closes only the world menu and leaves the gear panel open.
    const SDL_Event esc = ui2_test::make_key_event(
                              runtime.window, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE,
                              SDL_SCANCODE_ESCAPE );
    CHECK( cata_imgui::process_event( esc ) );
    runtime.render();
    const SDL_Event esc_up = ui2_test::make_key_event(
                                 runtime.window, SDL_EVENT_KEY_UP, SDLK_ESCAPE,
                                 SDL_SCANCODE_ESCAPE );
    cata_imgui::process_event( esc_up );
    runtime.render();
    runtime.render();
    CHECK_FALSE( w::context_menu_open() );
    CHECK( ui2::shell::active() == ui2::shell::panel::gear );
    CHECK( w::selected_tile() == wall );
    CHECK_FALSE( w::has_request() );
}

TEST_CASE( "ui2 world right-click menu keeps non-empty open and close labels on visible and unseen t_floor tiles",
           "[ui][ui2_world]" )
{
    ui2_test::cata_imgui_runtime_fixture runtime( 1920, 1080 );
    REQUIRE( runtime.valid() );
    world_test_scope scope;
    const override_option keybar( "UI2_KEYBAR", "true" );

    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    avatar &you = get_avatar();

    const tripoint_bub_ms visible_floor = origin + tripoint_rel_ms::east();
    here.ter_set( visible_floor, ter_id( "t_floor" ) );
    here.furn_set( visible_floor, f_null );
    here.i_clear( visible_floor );
    REQUIRE( you.sees( visible_floor ) );

    const tripoint_bub_ms unseen_floor = origin + tripoint_rel_ms::east() * 3;
    here.ter_set( unseen_floor, ter_id( "t_floor" ) );
    here.furn_set( unseen_floor, f_null );
    here.i_clear( unseen_floor );

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    w::set_open( false );

    const auto check_floor_tile = [&]( const tripoint_bub_ms &tile ) {
        const std::vector<w::tile_action_item> catalog = w::world_tile_action_catalog( tile );
        REQUIRE( catalog.size() >= 5 );
        const auto open_it = std::ranges::find( catalog, w::action_kind::open,
                                                &w::tile_action_item::kind );
        const auto close_it = std::ranges::find( catalog, w::action_kind::close,
                                                 &w::tile_action_item::kind );
        REQUIRE( open_it != catalog.end() );
        REQUIRE( close_it != catalog.end() );
        CHECK( open_it->label == "开门" );
        CHECK( close_it->label == "关门" );
        CHECK( open_it->key_label == "O" );
        CHECK( close_it->key_label == "C" );

        ImGui::GetIO().MousePos = ImVec2( 640.0f, 420.0f );
        w::on_right_click( tile );
        runtime.render();
        runtime.render();
        REQUIRE( w::context_menu_open() );
        const w::world_context_menu_state &menu = w::context_menu_state_for_test();
        REQUIRE( menu.valid );
        REQUIRE( menu.items.size() == catalog.size() );
        for( const w::context_menu_item_state &item : menu.items ) {
            CHECK_FALSE( item.label.empty() );
        }
        const auto menu_open = std::ranges::find( menu.items, w::action_kind::open,
                                                  &w::context_menu_item_state::kind );
        const auto menu_close = std::ranges::find( menu.items, w::action_kind::close,
                                                   &w::context_menu_item_state::kind );
        REQUIRE( menu_open != menu.items.end() );
        REQUIRE( menu_close != menu.items.end() );
        CHECK( menu_open->label == "开门" );
        CHECK( menu_close->label == "关门" );

        REQUIRE( w::handle_key( SDLK_ESCAPE, false ) );
        runtime.render();
        runtime.render();
        CHECK_FALSE( w::context_menu_open() );
    };

    check_floor_tile( visible_floor );

    you.add_effect( efftype_id( "blind" ), 1_days );
    you.recalc_sight_limits();
    REQUIRE_FALSE( you.sees( unseen_floor ) );
    check_floor_tile( unseen_floor );
}

TEST_CASE( "ui2 world crawler fire entry follows the fixture line of sight and wielded gun",
           "[ui][ui2_world]" )
{
    world_test_scope scope;
    const tripoint_bub_ms origin = get_avatar().bub_pos();
    prepare_test_tiles( origin );
    map &here = get_map();
    avatar &you = get_avatar();
    const tripoint_bub_ms crawler_pos = origin + tripoint_rel_ms::east() * 5;

    // Mirror the acceptance fixture: open floor between the avatar and the
    // target with a transparent chainfence pen around the crawler at (+5, 0).
    for( int dx = -2; dx <= 6; ++dx ) {
        for( int dy = -2; dy <= 2; ++dy ) {
            const tripoint_bub_ms p = origin + tripoint_rel_ms( dx, dy, 0 );
            here.ter_set( p, ter_id( dx == 5 && dy == 0 ? "t_dirt" : "t_grass" ) );
            here.furn_set( p, f_null );
            here.i_clear( p );
        }
    }
    for( int dx = -1; dx <= 1; ++dx ) {
        for( int dy = -1; dy <= 1; ++dy ) {
            if( dx == 0 && dy == 0 ) {
                continue;
            }
            here.ter_set( crawler_pos + tripoint_rel_ms( dx, dy, 0 ), ter_id( "t_chainfence" ) );
        }
    }
    here.build_map_cache( 0 );
    you.recalc_sight_limits();

    monster *crawler = g->place_critter_at( mtype_id( "mon_zombie_crawler" ), crawler_pos );
    REQUIRE( crawler != nullptr );
    REQUIRE( crawler->attitude_to( you ) == Attitude::A_HOSTILE );
    REQUIRE( you.sees( crawler_pos ) );

    const auto fire_of = []( const std::vector<w::tile_action_item> &items )
    -> const w::tile_action_item * {
        const auto found = std::ranges::find( items, "fire",
                                              &w::tile_action_item::action_id );
        return found != items.end() ? &*found : nullptr;
    };

    you.set_primary_weapon( item::spawn( "glock_19" ) );
    REQUIRE( you.primary_weapon().is_gun() );
    const std::vector<w::tile_action_item> armed_items =
        w::world_tile_action_catalog( crawler_pos );
    const w::tile_action_item *fire = fire_of( armed_items );
    REQUIRE( fire != nullptr );
    CHECK( fire->kind == w::action_kind::fire );
    CHECK( fire->label == "瞄准 / 射击" );
    CHECK( fire->enabled );
    CHECK( fire->reason.empty() );

    // The r46 failure state: the avatar had swapped the ranged weapon for the
    // melee sneakers picked up while testing gear, so the entry must disappear.
    you.set_primary_weapon( item::spawn( "sneakers" ) );
    REQUIRE_FALSE( you.primary_weapon().is_gun() );
    const std::vector<w::tile_action_item> melee_items =
        w::world_tile_action_catalog( crawler_pos );
    CHECK( fire_of( melee_items ) == nullptr );

    // Re-wielding the fixture glock restores the entry on the same visible target.
    you.set_primary_weapon( item::spawn( "glock_19" ) );
    const std::vector<w::tile_action_item> rearmed_items =
        w::world_tile_action_catalog( crawler_pos );
    REQUIRE( fire_of( rearmed_items ) != nullptr );

    // Losing sight of the target also hides all extra actions, including fire.
    you.add_effect( efftype_id( "blind" ), 1_days );
    you.recalc_sight_limits();
    REQUIRE_FALSE( you.sees( crawler_pos ) );
    const std::vector<w::tile_action_item> blind_items =
        w::world_tile_action_catalog( crawler_pos );
    CHECK( fire_of( blind_items ) == nullptr );
}

#endif // TILES
