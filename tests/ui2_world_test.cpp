#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "calendar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_map.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_world.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <string>
#include <vector>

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

#endif // TILES
