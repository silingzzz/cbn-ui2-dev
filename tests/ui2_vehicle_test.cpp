#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_vehicle.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "item.h"
#include "map/map.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_range.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace v = ui2::veh;

struct vehicle_test_scope {
    bool was_overlay = cata_imgui::is_open();

    vehicle_test_scope() {
        reset_ui();
        clear_all_state();
        get_avatar().setpos( tripoint_bub_ms( 60, 60, 0 ) );
    }

    ~vehicle_test_scope() {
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
        v::clear_deferred_action_for_test();
        v::set_open( false );
        v::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
    }

    vehicle_test_scope( const vehicle_test_scope & ) = delete;
    auto operator=( const vehicle_test_scope & ) -> vehicle_test_scope & = delete;
};

struct vehicle_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    vehicle_imgui_test_context() {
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

    ~vehicle_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    vehicle_imgui_test_context( const vehicle_imgui_test_context & ) = delete;
    auto operator=( const vehicle_imgui_test_context & ) -> vehicle_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

auto spawn_vehicle_nearby( const char *proto, const point &offset, const std::string &name )
-> vehicle *
{
    map &here = get_map();
    const tripoint_bub_ms pos = get_avatar().bub_pos() + offset;
    vehicle *veh = here.add_vehicle( vproto_id( proto ), pos, 0_degrees, 0, 0 );
    REQUIRE( veh != nullptr );
    veh->name = name;
    return veh;
}

auto focus_slot_via_tabs( v::focus_slot target ) -> void
{
    for( int i = 0; i < 32 && v::focused_slot() != target; ++i ) {
        REQUIRE( v::handle_key( SDLK_TAB, false, false ) );
    }
    REQUIRE( v::focused_slot() == target );
}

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

auto rect_contains( const v::layout_rect &outer, const v::layout_rect &inner ) -> bool
{
    constexpr float tolerance = 0.5f;
    return inner.x >= outer.x - tolerance &&
           inner.y >= outer.y - tolerance &&
           inner.x + inner.width <= outer.x + outer.width + tolerance &&
           inner.y + inner.height <= outer.y + outer.height + tolerance;
}

std::vector<ui2::list::row_layout> g_observed_rows;

auto observe_row_layout( const ui2::list::row_layout &layout ) -> void
{
    g_observed_rows.push_back( layout );
}

} // namespace

TEST_CASE( "ui2 vehicle damaged and text filter with clear yields expected rows",
           "[ui][ui2_vehicle][ui2_list]" )
{
    vehicle_test_scope scope;

    // Pure ui2::list filter expectations over deterministic fixture rows.
    const std::vector<v::part_row> fixture = {
        { .part_index = 0, .name = "steel frame", .hp = 100, .max_hp = 100,
          .broken = false, .damaged = false },
        { .part_index = 1, .name = "headlight", .hp = 20, .max_hp = 50,
          .broken = false, .damaged = true },
        { .part_index = 2, .name = "wheel", .hp = 0, .max_hp = 100,
          .broken = true, .damaged = true },
        { .part_index = 3, .name = "headlight rear", .hp = 50, .max_hp = 50,
          .broken = false, .damaged = false },
    };
    CHECK( v::visible_part_indices( fixture, false, "" ) == std::vector<int>{ 0, 1, 2, 3 } );
    CHECK( v::visible_part_indices( fixture, true, "" ) == std::vector<int>{ 1, 2 } );
    CHECK( v::visible_part_indices( fixture, false, "HEADLIGHT" ) == std::vector<int>{ 1, 3 } );
    CHECK( v::visible_part_indices( fixture, true, "headlight" ) == std::vector<int>{ 1 } );
    CHECK( v::visible_part_indices( fixture, true, "steel" ).empty() );

    // Live vehicle filtering, damaged-only toggle and clear-filter action.
    vehicle *car = spawn_vehicle_nearby( "car", point_east, "测试轿车" );
    v::set_open( true );

    const std::vector<v::part_row> all_parts = v::visible_part_rows();
    REQUIRE( all_parts.size() >= 4 );
    CHECK( v::selected_part_display_index() == 0 );
    CHECK( v::selected_part_index() == all_parts.front().part_index );

    // Damage two specific parts so damaged-only filter keeps exactly those two.
    const int damaged_a = all_parts[1].part_index;
    const int damaged_b = all_parts[3].part_index;
    car->mod_hp( car->part( damaged_a ), -10 );
    car->mod_hp( car->part( damaged_b ), -car->part( damaged_b ).hp() - 10 );
    REQUIRE( v::count_damaged_parts( *car ) == 2 );

    v::set_damaged_only( true );
    const std::vector<v::part_row> damaged_rows = v::visible_part_rows();
    REQUIRE( damaged_rows.size() == 2 );
    CHECK( damaged_rows[0].part_index == damaged_a );
    CHECK( damaged_rows[1].part_index == damaged_b );
    CHECK( v::selected_part_index() == damaged_a );

    // Name filter + empty state + Clear button via keyboard.
    v::set_filter_for_test( "不存在的部件名称xyz" );
    CHECK( v::visible_part_rows().empty() );
    CHECK( v::selected_part_display_index() == -1 );
    CHECK( v::selected_part_index() == -1 );
    CHECK( v::empty_parts_text() == "没有符合条件的部件。" );

    focus_slot_via_tabs( v::focus_slot::clear_filter );
    REQUIRE( v::handle_key( SDLK_RETURN, false, false ) );
    CHECK( v::filter_text().empty() );
    CHECK( v::visible_part_rows().size() == 2 );

    // Toggle damaged-only off through keyboard activation on the checkbox slot.
    focus_slot_via_tabs( v::focus_slot::damaged_only );
    REQUIRE( v::handle_key( SDLK_SPACE, false, false ) );
    CHECK_FALSE( v::damaged_only() );
    CHECK( v::visible_part_rows().size() == all_parts.size() );
}

TEST_CASE( "ui2 vehicle switching refreshes part list and resets part selection",
           "[ui][ui2_vehicle][ui2_list]" )
{
    vehicle_test_scope scope;
    vehicle *car = spawn_vehicle_nearby( "car", point( 0, 2 ), "一号轿车" );
    vehicle *bike = spawn_vehicle_nearby( "bicycle", point( 0, -1 ), "二号单车" );
    REQUIRE( car != nullptr );
    REQUIRE( bike != nullptr );

    v::set_open( true );
    const std::vector<std::string> veh_names = v::visible_vehicle_names();
    REQUIRE( veh_names.size() == 2 );
    const std::string first_veh = v::selected_vehicle_name();
    const std::vector<v::part_row> first_parts = v::visible_part_rows();
    REQUIRE( first_parts.size() >= 3 );

    // Move part selection down to row 2 on the first vehicle.
    focus_slot_via_tabs( v::focus_slot::part_list );
    REQUIRE( v::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( v::handle_key( SDLK_DOWN, false, false ) );
    CHECK( v::selected_part_display_index() == 2 );
    CHECK( v::selected_part_index() == first_parts[2].part_index );

    // Switch back to the vehicle list and move to the second vehicle:
    // part list must refresh and part selection must reset cleanly to row 0.
    focus_slot_via_tabs( v::focus_slot::vehicle_list );
    REQUIRE( v::handle_key( SDLK_DOWN, false, false ) );
    CHECK( v::selected_vehicle_index() == 1 );
    CHECK( v::selected_vehicle_name() != first_veh );
    const std::vector<v::part_row> second_parts = v::visible_part_rows();
    REQUIRE_FALSE( second_parts.empty() );
    CHECK( v::selected_part_display_index() == 0 );
    CHECK( v::selected_part_index() == second_parts.front().part_index );

    // Switching back to vehicle 0 also resets part selection to row 0.
    REQUIRE( v::handle_key( SDLK_UP, false, false ) );
    CHECK( v::selected_vehicle_index() == 0 );
    CHECK( v::selected_vehicle_name() == first_veh );
    CHECK( v::selected_part_display_index() == 0 );
    CHECK( v::selected_part_index() == first_parts.front().part_index );
}

TEST_CASE( "ui2 vehicle legacy_popup_scope blocks bleed and preserves selection and scroll",
           "[ui][ui2_vehicle][overlay_kb]" )
{
    vehicle_test_scope scope;
    vehicle *car = spawn_vehicle_nearby( "car", point_east, "测试载具" );
    REQUIRE( v::has_feature( *car, "CONE_LIGHT" ) );

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open( ui2::shell::panel::vehicle );
    REQUIRE( cata_imgui::is_open() );
    REQUIRE( v::is_open() );

    vehicle_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );

    const auto frame = []() {
        ImGui::NewFrame();
        v::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    // Jump to the last part so part list scrolls down past the first page.
    focus_slot_via_tabs( v::focus_slot::part_list );
    REQUIRE( v::handle_key( SDLK_END, false, false ) );
    frame();
    frame();
    frame();

    const int part_display_before = v::selected_part_display_index();
    const int part_index_before = v::selected_part_index();
    const int part_page_before = v::part_list_page_start();
    const float part_scroll_before = v::part_list_scroll_y();
    REQUIRE( part_display_before > 0 );
    REQUIRE( part_index_before >= 0 );

    // Cursor movement in part list and feature bar must NEVER toggle switches.
    const bool light_before = v::is_feature_enabled( *car, "CONE_LIGHT" );
    focus_slot_via_tabs( v::focus_slot::features );
    const std::vector<v::feature_entry> feats = v::available_features();
    REQUIRE_FALSE( feats.empty() );
    REQUIRE( v::handle_key( SDLK_RIGHT, false, false ) );
    REQUIRE( v::handle_key( SDLK_LEFT, false, false ) );
    CHECK( v::is_feature_enabled( *car, "CONE_LIGHT" ) == light_before );
    CHECK_FALSE( v::has_deferred_action() );

    // Activating the focused switch queues a deferred action instead of
    // mutating inside a draw frame; take_deferred_action runs it under
    // legacy_popup_scope and keeps selection and scroll intact.
    REQUIRE( v::handle_key( SDLK_SPACE, false, false ) );
    CHECK( v::has_deferred_action() );
    CHECK( v::pending_deferred_kind() == v::deferred_kind::toggle_feature );
    CHECK( v::is_feature_enabled( *car, "CONE_LIGHT" ) == light_before );
    REQUIRE( v::take_deferred_action() );
    CHECK_FALSE( v::has_deferred_action() );
    CHECK( v::is_feature_enabled( *car, "CONE_LIGHT" ) == !light_before );
    CHECK( cata_imgui::is_open() );
    CHECK( v::is_open() );
    frame();
    frame();
    CHECK( v::selected_part_display_index() == part_display_before );
    CHECK( v::selected_part_index() == part_index_before );
    CHECK( v::part_list_page_start() == part_page_before );
    CHECK( v::part_list_scroll_y() == Approx( part_scroll_before ) );

    // Queueing locate_part prepares a deferred veh_interact handoff.
    focus_slot_via_tabs( v::focus_slot::locate_part );
    REQUIRE( v::handle_key( SDLK_RETURN, false, false ) );
    CHECK( v::has_deferred_action() );
    CHECK( v::pending_deferred_kind() == v::deferred_kind::interact );
    v::clear_deferred_action_for_test();

    // Queueing full_interact also queues deferred interact.
    focus_slot_via_tabs( v::focus_slot::full_interact );
    REQUIRE( v::handle_key( SDLK_SPACE, false, false ) );
    CHECK( v::has_deferred_action() );
    CHECK( v::pending_deferred_kind() == v::deferred_kind::interact );
    v::clear_deferred_action_for_test();

    // During legacy_popup_scope (as entered by veh_interact::run and
    // use_controls), the overlay is hidden and does not capture keyboard or
    // mouse; on return, selection, page start and scroll offset remain intact.
    {
        cata_imgui::legacy_popup_scope gate;
        CHECK_FALSE( cata_imgui::is_open() );
        CHECK_FALSE( cata_imgui::want_capture_keyboard() );
        CHECK_FALSE( cata_imgui::want_capture_mouse( true ) );
        CHECK_FALSE( cata_imgui::want_capture_mouse( false ) );
    }
    CHECK( cata_imgui::is_open() );
    CHECK( v::is_open() );
    CHECK( cata_imgui::want_capture_keyboard() );
    frame();
    frame();
    CHECK( v::selected_part_display_index() == part_display_before );
    CHECK( v::selected_part_index() == part_index_before );
    CHECK( v::part_list_page_start() == part_page_before );
    CHECK( v::part_list_scroll_y() == Approx( part_scroll_before ) );
}

TEST_CASE( "ui2 vehicle key catalog is single source for bar, F1 table and dispatch",
           "[ui][ui2_vehicle]" )
{
    vehicle_test_scope scope;
    const std::vector<v::key_entry> catalog = v::key_catalog();
    const std::vector<v::key_entry> table = v::key_table_entries();
    CHECK( table == catalog );
    CHECK( catalog.size() == 14 );

    const v::key_entry &footer = catalog.back();
    CHECK( footer.id == v::key_id::all_bindings );
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( footer.sdl_key == 0 );
    CHECK( footer.label.empty() );
    CHECK( v::key_table_all_bindings() == footer );
    CHECK( std::ranges::count( catalog, v::key_id::all_bindings, &v::key_entry::id ) == 1 );

    const v::keybar_context veh_list_ctx{
        .has_vehicles = true, .has_selected_vehicle = true, .has_parts = true,
        .has_selected_part = true, .has_filter_text = false, .can_controls = true,
        .has_features = true, .filter_focused = false, .help_open = false,
        .focus = v::focus_slot::vehicle_list,
    };
    const v::keybar_context part_list_ctx{
        .has_vehicles = true, .has_selected_vehicle = true, .has_parts = true,
        .has_selected_part = true, .has_filter_text = true, .can_controls = false,
        .has_features = true, .filter_focused = false, .help_open = false,
        .focus = v::focus_slot::part_list,
    };
    const v::keybar_context features_ctx{
        .has_vehicles = true, .has_selected_vehicle = true, .has_parts = true,
        .has_selected_part = true, .has_filter_text = false, .can_controls = false,
        .has_features = true, .filter_focused = false, .help_open = false,
        .focus = v::focus_slot::features,
    };
    const v::keybar_context filter_ctx{
        .has_vehicles = true, .has_selected_vehicle = true, .has_parts = true,
        .has_selected_part = true, .has_filter_text = true, .can_controls = false,
        .has_features = true, .filter_focused = true, .help_open = false,
        .focus = v::focus_slot::filter,
    };
    const v::keybar_context locate_ctx{
        .has_vehicles = true, .has_selected_vehicle = true, .has_parts = true,
        .has_selected_part = true, .has_filter_text = false, .can_controls = false,
        .has_features = true, .filter_focused = false, .help_open = false,
        .focus = v::focus_slot::locate_part,
    };
    const v::keybar_context help_ctx{
        .has_vehicles = true, .has_selected_vehicle = true, .has_parts = true,
        .has_selected_part = true, .has_filter_text = false, .can_controls = false,
        .has_features = true, .filter_focused = false, .help_open = true,
        .focus = v::focus_slot::part_list,
    };
    const v::keybar_context empty_ctx{
        .has_vehicles = false, .has_selected_vehicle = false, .has_parts = false,
        .has_selected_part = false, .has_filter_text = false, .can_controls = false,
        .has_features = false, .filter_focused = false, .help_open = false,
        .focus = v::focus_slot::vehicle_list,
    };

    const std::vector<v::keybar_context> contexts = {
        veh_list_ctx, part_list_ctx, features_ctx, filter_ctx, locate_ctx, help_ctx, empty_ctx,
    };
    for( const v::keybar_context &context : contexts ) {
        const std::vector<v::key_entry> bar = v::keybar_entries( context );
        for( const v::key_entry &entry : bar ) {
            CHECK( v::key_handles( entry.id, context ) );
            const auto in_catalog = std::ranges::find( catalog, entry.id, &v::key_entry::id );
            REQUIRE( in_catalog != catalog.end() );
            CHECK( *in_catalog == entry );
        }
        for( const v::key_entry &entry : catalog ) {
            const bool handled = v::key_handles( entry.id, context );
            const bool in_bar =
                std::ranges::find( bar, entry.id, &v::key_entry::id ) != bar.end();
            CHECK( in_bar == handled );
            if( entry.id == v::key_id::all_bindings ) {
                CHECK_FALSE( handled );
                CHECK( v::key_dispatch_effect( entry.id, context ) == v::key_effect::none );
                CHECK_FALSE( v::key_for_key( 0, false, context ).has_value() );
                continue;
            }
            if( handled ) {
                if( entry.id == v::key_id::activate_focus ) {
                    CHECK( v::key_for_key( SDLK_RETURN, false, context ) == entry.id );
                    CHECK( v::key_for_key( SDLK_SPACE, false, context ) == entry.id );
                } else {
                    CHECK( v::key_for_key( entry.sdl_key, false, context ) == entry.id );
                }
                CHECK( v::key_dispatch_effect( entry.id, context ) != v::key_effect::none );
            } else {
                CHECK( v::key_dispatch_effect( entry.id, context ) == v::key_effect::none );
                CHECK_FALSE( v::key_for_key( entry.sdl_key, false, context ).has_value() );
            }
        }
        CHECK_FALSE( v::keybar_text( context ).empty() );
    }

    // List navigation and filter input hint never coexist.
    const std::string list_text = v::keybar_text( part_list_ctx );
    CHECK( list_text.find( "↑ 上移" ) != std::string::npos );
    CHECK( list_text.find( "F1 键位表" ) != std::string::npos );
    CHECK( list_text.find( "输入过滤关键词…" ) == std::string::npos );
    CHECK( list_text.find( "Enter / Space" ) == std::string::npos );

    const std::string filter_bar = v::keybar_text( filter_ctx );
    CHECK( filter_bar.find( "输入过滤关键词…" ) != std::string::npos );
    CHECK( filter_bar.find( "Esc 退出输入" ) != std::string::npos );
    CHECK( filter_bar.find( "↑ 上移" ) == std::string::npos );
    CHECK( filter_bar.find( "Enter / Space" ) == std::string::npos );

    const std::string feat_bar = v::keybar_text( features_ctx );
    CHECK( feat_bar.find( "← 上个电器" ) != std::string::npos );
    CHECK( feat_bar.find( "→ 下个电器" ) != std::string::npos );
    CHECK( feat_bar.find( "Enter / Space 切换开关" ) != std::string::npos );
    CHECK( feat_bar.find( "↑ 上移" ) == std::string::npos );

    const std::string help_bar = v::keybar_text( help_ctx );
    CHECK( help_bar.find( "F1 键位表" ) != std::string::npos );
    CHECK( help_bar.find( "Esc 关闭键位表" ) != std::string::npos );
    CHECK( help_bar.find( "↑ 上移" ) == std::string::npos );
    CHECK( help_bar.find( "Tab / Shift+Tab" ) == std::string::npos );

    // F1 footer "全部键位…" queues the shared global bindings screen and reopens F1.
    v::set_open( true );
    REQUIRE( v::handle_key( SDLK_F1, false, false ) );
    CHECK( v::keys_help_open() );
    v::activate_key_table_all_bindings();
    CHECK( v::all_bindings_pending() );
    CHECK_FALSE( v::keys_help_open() );
    CHECK( v::has_deferred_action() );
    v::reopen_key_table_after_all_bindings();
    CHECK_FALSE( v::all_bindings_pending() );
    CHECK( v::keys_help_open() );
    CHECK_FALSE( v::has_deferred_action() );
    REQUIRE( v::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( v::keys_help_open() );
    CHECK( v::is_open() );
}

TEST_CASE( "ui2 vehicle Tab focus ring activates filter input and Esc unwinds layers",
           "[ui][ui2_vehicle][overlay_kb]" )
{
    vehicle_test_scope scope;
    spawn_vehicle_nearby( "car", point_east, "测试载具" );

    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    ui2::shell::open( ui2::shell::panel::vehicle );

    vehicle_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    const auto frame = []() {
        ImGui::NewFrame();
        v::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    // Tab into the filter input: SetKeyboardFocusHere must genuinely activate
    // ImGui text input and isolate single-letter hotkeys.
    focus_slot_via_tabs( v::focus_slot::filter );
    for( int settle = 0; settle < 3; ++settle ) {
        frame();
    }
    REQUIRE( v::focused_slot() == v::focus_slot::filter );
    REQUIRE( io.WantTextInput );
    CHECK( cata_imgui::want_text_input() );
    CHECK_FALSE( v::handle_key( 'i', false, false ) );
    CHECK_FALSE( v::handle_key( SDLK_SPACE, false, false ) );
    CHECK_FALSE( v::handle_key( SDLK_DOWN, false, false ) );
    CHECK_FALSE( ui2::shell::handle_hotkey( {
        .sdl_key = 'i',
        .text_input = io.WantTextInput,
        .repeat = false,
        .ctrl = false,
        .alt = false,
    } ) );
    io.AddInputCharactersUTF8( "frame" );
    frame();
    frame();
    CHECK( v::filter_text() == "frame" );
    CHECK( v::focus_ring_visible() );

    // Clear filter and move selection in part list, then verify F1 and filter
    // focus Escape unwind both preserve the exact selection and scroll offset.
    v::set_filter_for_test( "" );
    frame();
    focus_slot_via_tabs( v::focus_slot::part_list );
    REQUIRE( v::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( v::handle_key( SDLK_DOWN, false, false ) );
    frame();
    frame();
    const int saved_part_idx = v::selected_part_index();
    const float saved_scroll = v::part_list_scroll_y();
    REQUIRE( saved_part_idx >= 0 );

    focus_slot_via_tabs( v::focus_slot::filter );
    frame();
    REQUIRE( v::focused_slot() == v::focus_slot::filter );

    // Open F1 from filter focus -> Esc #1 closes F1 (stays on filter) ->
    // Esc #2 exits filter focus back to part_list -> Esc #3 closes panel.
    REQUIRE( v::handle_key( SDLK_F1, false, false ) );
    CHECK( v::keys_help_open() );
    REQUIRE( v::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( v::keys_help_open() );
    CHECK( v::is_open() );
    CHECK( v::focused_slot() == v::focus_slot::filter );

    REQUIRE( v::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( v::is_open() );
    CHECK( v::focused_slot() == v::focus_slot::part_list );
    CHECK( v::selected_part_index() == saved_part_idx );
    CHECK( v::part_list_scroll_y() == Approx( saved_scroll ) );

    REQUIRE( v::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( v::is_open() );
}

TEST_CASE( "ui2 vehicle layout fits 1920x1080 and 1366x768 without clipping or row overlap",
           "[ui][ui2_vehicle][ui2_list]" )
{
    vehicle_test_scope scope;
    vehicle *car = spawn_vehicle_nearby( "car", point( 0, -2 ), "长名称测试主力装甲越野车" );
    spawn_vehicle_nearby( "bicycle", point( 0, 1 ), "备用侦察单车" );
    car->mod_hp( car->part( 0 ), -15 );

    // Add cargo item to verify cargo section toggle does not overflow.
    const std::vector<v::cargo_entry> cargos = v::collect_cargo_summary( *car );
    if( !cargos.empty() ) {
        car->add_item( cargos.front().part_index, item::spawn( "bottle_plastic" ) );
    }

    vehicle_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    v::set_open( true );
    v::set_filter_for_test( "" );

    ImGuiIO &io = ImGui::GetIO();
    const auto frame = []() {
        g_observed_rows.clear();
        ImGui::NewFrame();
        v::draw();
        ImGui::EndFrame();
    };

    ui2::list::set_row_draw_observer_for_test( observe_row_layout );

    for( const ImVec2 display : { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) } ) {
        INFO( "display " << display.x << "x" << display.y );
        io.DisplaySize = display;
        v::set_cargo_section_open_for_test( false );
        frame();
        frame();

        ImGuiWindow *panel = find_active_window( "载具总览与控制" );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.x >= 0.0f );
        CHECK( panel->Pos.y >= 0.0f );
        CHECK( panel->Pos.x + panel->Size.x <= display.x + 0.5f );
        CHECK( panel->Pos.y + panel->Size.y <= display.y + 0.5f );
        CHECK( panel->ContentSize.x <= panel->Size.x + 1.0f );
        CHECK( panel->ContentSize.y <= panel->Size.y + 1.0f );

        const v::panel_layout layout = v::last_layout();
        REQUIRE( layout.panel.valid() );
        REQUIRE( layout.damaged_checkbox.valid() );
        REQUIRE( layout.filter.valid() );
        REQUIRE( layout.vehicle_list.valid() );
        REQUIRE( layout.detail.valid() );
        REQUIRE( layout.summary.valid() );
        REQUIRE( layout.features.valid() );
        REQUIRE( layout.part_list.valid() );
        REQUIRE( layout.part_footer.valid() );
        REQUIRE( layout.locate_button.valid() );
        REQUIRE( layout.keybar.valid() );

        CHECK( rect_contains( layout.panel, layout.damaged_checkbox ) );
        CHECK( rect_contains( layout.panel, layout.filter ) );
        CHECK( rect_contains( layout.panel, layout.vehicle_list ) );
        CHECK( rect_contains( layout.panel, layout.detail ) );
        CHECK( rect_contains( layout.detail, layout.summary ) );
        CHECK( rect_contains( layout.summary, layout.features ) );
        CHECK( rect_contains( layout.detail, layout.part_list ) );
        CHECK( rect_contains( layout.detail, layout.part_footer ) );
        CHECK( rect_contains( layout.part_footer, layout.locate_button ) );
        CHECK( rect_contains( layout.panel, layout.keybar ) );

        CHECK_FALSE( layout.damaged_checkbox.intersects( layout.filter ) );
        CHECK_FALSE( layout.vehicle_list.intersects( layout.detail ) );
        CHECK_FALSE( layout.summary.intersects( layout.part_list ) );
        CHECK_FALSE( layout.part_list.intersects( layout.part_footer ) );
        CHECK_FALSE( layout.detail.intersects( layout.keybar ) );
        CHECK_FALSE( layout.vehicle_list.intersects( layout.keybar ) );

        // Every rendered row in both lists must keep name and suffix disjoint
        // and inside row_width (no overlapping or clipped part names).
        REQUIRE_FALSE( g_observed_rows.empty() );
        for( const ui2::list::row_layout &row : g_observed_rows ) {
            CHECK( row.row_width > 0.0f );
            if( !row.suffix.text.empty() ) {
                CHECK( row.name.right() <= row.suffix.x + 0.5f );
                CHECK( row.suffix.right() <= row.row_width + 0.5f );
            } else {
                CHECK( row.name.right() <= row.row_width + 0.5f );
            }
        }

        CHECK_FALSE( v::keybar_shown_text().empty() );
        CHECK( v::keybar_shown_text() == v::keybar_text( v::keybar_context_now() ) );
        CHECK( v::focus_ring_visible() );

        // Expanding cargo section must not push part list out of bounds.
        v::set_cargo_section_open_for_test( true );
        frame();
        frame();
        const v::panel_layout expanded = v::last_layout();
        CHECK( rect_contains( expanded.detail, expanded.part_list ) );
        CHECK( expanded.part_list.height >= 100.0f );
        CHECK_FALSE( expanded.summary.intersects( expanded.part_list ) );

        // F1 key table modal fits within display without clipping.
        REQUIRE( v::handle_key( SDLK_F1, false, false ) );
        frame();
        frame();
        ImGuiWindow *table = find_active_window( "键位表" );
        REQUIRE( table != nullptr );
        CHECK( table->Pos.x >= -0.5f );
        CHECK( table->Pos.y >= -0.5f );
        CHECK( table->Pos.x + table->Size.x <= display.x + 0.5f );
        CHECK( table->Pos.y + table->Size.y <= display.y + 0.5f );
        CHECK( table->ContentSize.x <= table->Size.x + 1.0f );
        CHECK( table->ContentSize.y <= table->Size.y + 1.0f );
        REQUIRE( v::handle_key( SDLK_ESCAPE, false, false ) );
        frame();
        frame();
        CHECK_FALSE( v::keys_help_open() );
        CHECK( find_active_window( "键位表" ) == nullptr );
        CHECK( v::is_open() );
    }
}

#endif // TILES
