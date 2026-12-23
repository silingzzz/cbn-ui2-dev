#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "cata_imgui.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_zone.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "clzones.h"
#include "game.h"
#include "options_helpers.h"
#include "state_helpers.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace z = ui2::zone;

struct zone_test_scope {
    zone_test_scope() {
        reset_ui();
        clear_all_state();
        zone_manager::reset_manager();
    }

    ~zone_test_scope() {
        reset_ui();
        zone_manager::reset_manager();
    }

    static void reset_ui() {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        z::set_open( false );
        z::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
    }

    zone_test_scope( const zone_test_scope & ) = delete;
    auto operator=( const zone_test_scope & ) -> zone_test_scope & = delete;
};

auto add_zone( const std::string &name, const char *type_id, bool enabled, int index ) -> void
{
    zone_manager &mgr = zone_manager::get_manager();
    const tripoint_abs_ms start( index * 10, index * 10, 0 );
    const tripoint_abs_ms end( index * 10 + 1, index * 10 + 1, 0 );
    mgr.add( name, zone_type_id( type_id ), faction_id( "your_followers" ), false, enabled,
             start, end );
}

auto add_default_zones() -> void
{
    add_zone( "厨房 饮料", "AUTO_DRINK", true, 0 );
    add_zone( "厨房 食物", "AUTO_EAT", false, 1 );
    add_zone( "仓库 杂物", "LOOT_UNSORTED", true, 2 );
    add_zone( "备用 饮料", "AUTO_DRINK", false, 3 );
    add_zone( "厨房 饮料二", "AUTO_DRINK", true, 4 );
}

auto focus_slot_via_tabs( z::focus_slot target ) -> void
{
    for( int i = 0; i < 32 && z::focused_slot() != target; ++i ) {
        REQUIRE( z::handle_key( SDLK_TAB, false, false ) );
    }
    REQUIRE( z::focused_slot() == target );
}

/// Throwaway ImGui context for tests that draw the real panel.
struct zone_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    zone_imgui_test_context() {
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

    ~zone_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    zone_imgui_test_context( const zone_imgui_test_context & ) = delete;
    auto operator=( const zone_imgui_test_context & ) -> zone_imgui_test_context & = delete;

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

auto rect_contains( const z::layout_rect &outer, const z::layout_rect &inner ) -> bool
{
    constexpr float tolerance = 0.5f;
    return inner.x >= outer.x - tolerance &&
           inner.y >= outer.y - tolerance &&
           inner.x + inner.width <= outer.x + outer.width + tolerance &&
           inner.y + inner.height <= outer.y + outer.height + tolerance;
}

} // namespace

TEST_CASE( "ui2 zone type and name filter yields expected rows", "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    add_default_zones();
    z::set_open( true );

    const std::vector<std::string> all_names = {
        "厨房 饮料", "厨房 食物", "仓库 杂物", "备用 饮料", "厨房 饮料二",
    };
    CHECK( z::visible_zone_names() == all_names );
    CHECK( z::selected_zone_index() == 0 );
    CHECK( z::selected_zone_name() == "厨房 饮料" );

    z::set_filter_for_test( "厨房" );
    CHECK( z::visible_zone_names() ==
           std::vector<std::string>{ "厨房 饮料", "厨房 食物", "厨房 饮料二" } );

    z::set_filter_for_test( "AUTO_DRINK" );
    CHECK( z::visible_zone_names() ==
           std::vector<std::string>{ "厨房 饮料", "备用 饮料", "厨房 饮料二" } );

    z::set_filter_for_test( "auto eat" );
    CHECK( z::visible_zone_names() == std::vector<std::string>{ "厨房 食物" } );
    CHECK( z::selected_zone_name() == "厨房 食物" );

    z::set_filter_for_test( "LOOT" );
    CHECK( z::visible_zone_names() == std::vector<std::string>{ "仓库 杂物" } );

    z::set_filter_for_test( "饮料" );
    CHECK( z::visible_zone_names() ==
           std::vector<std::string>{ "厨房 饮料", "备用 饮料", "厨房 饮料二" } );

    z::set_filter_for_test( "厨房 食物" );
    CHECK( z::visible_zone_names() == std::vector<std::string>{ "厨房 食物" } );

    z::set_filter_for_test( "不存在" );
    CHECK( z::visible_zone_names().empty() );
    CHECK( z::selected_zone_index() == -1 );
    CHECK( z::selected_zone_name().empty() );
    CHECK( z::empty_state_text() == "没有匹配的区域。" );

    z::set_filter_for_test( "" );
    CHECK( z::visible_zone_names() == all_names );
    CHECK( z::selected_zone_name() == "厨房 饮料" );
    CHECK( z::empty_state_text().empty() );

    const std::vector<z::zone_row> rows = {
        { .name = "One", .type_id = "AUTO_DRINK", .type_name = "Auto Drink", .enabled = true },
        { .name = "Two", .type_id = "AUTO_EAT", .type_name = "Auto Eat", .enabled = false },
        { .name = "Three", .type_id = "LOOT_UNSORTED", .type_name = "Loot: Unsorted",
          .enabled = true },
    };
    CHECK( z::visible_indices( rows, "" ) == std::vector<int>{ 0, 1, 2 } );
    CHECK( z::visible_indices( rows, "drink" ) == std::vector<int>{ 0 } );
    CHECK( z::visible_indices( rows, "LOOT_UNSORTED" ) == std::vector<int>{ 2 } );
    CHECK( z::visible_indices( rows, "one loot" ).empty() );
    CHECK( z::visible_indices( rows, "missing" ).empty() );
}

TEST_CASE( "ui2 zone map selection keeps keyboard and mouse focus on the map",
           "[ui][ui2_zone][overlay_kb]" )
{
    zone_test_scope scope;
    add_default_zones();
    const bool was_overlay = cata_imgui::is_open();
    if( !was_overlay ) {
        cata_imgui::toggle();
    }
    const auto restore_overlay = on_out_of_scope( [was_overlay]() {
        if( cata_imgui::is_open() != was_overlay ) {
            cata_imgui::toggle();
        }
    } );

    ui2::shell::open( ui2::shell::panel::zone );
    REQUIRE( z::is_open() );
    REQUIRE_FALSE( z::is_selecting() );
    CHECK( cata_imgui::want_capture_keyboard() );
    CHECK_FALSE( cata_imgui::want_text_input() );

    focus_slot_via_tabs( z::focus_slot::new_select );
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK( z::is_selecting() );
    CHECK( z::is_open() );
    CHECK( z::has_deferred_action() );
    CHECK( z::selected_zone_name() == "厨房 饮料" );

    // While framing, keyboard and mouse ownership belong to the map.
    CHECK_FALSE( cata_imgui::want_capture_keyboard() );
    CHECK( cata_imgui::want_text_input() );
    CHECK_FALSE( cata_imgui::want_capture_mouse( true ) );
    CHECK_FALSE( cata_imgui::want_capture_mouse( false ) );
    CHECK_FALSE( z::handle_key( SDLK_DOWN, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_END, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_TAB, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( z::keys_help_open() );
    CHECK( z::selected_zone_name() == "厨房 饮料" );

    {
        zone_imgui_test_context imgui;
        REQUIRE( imgui.valid() );
        ImGui::NewFrame();
        z::draw();
        ImGui::EndFrame();
        CHECK( find_active_window( "区域与营地" ) == nullptr );
        CHECK( z::keybar_shown_text().empty() );
    }

    CHECK( z::take_map_select_request() );
    CHECK_FALSE( z::has_deferred_action() );
    CHECK( z::is_selecting() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_selecting() );
    CHECK( z::is_open() );
    CHECK( cata_imgui::want_capture_keyboard() );
}

TEST_CASE( "ui2 zone escape unwinds selection, F1, input and confirmation layers first",
           "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    add_default_zones();
    z::set_open( true );
    REQUIRE( z::is_open() );

    // Rectangle selection: first Escape cancels framing, second closes panel.
    focus_slot_via_tabs( z::focus_slot::new_select );
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    REQUIRE( z::is_selecting() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_selecting() );
    CHECK( z::is_open() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_open() );

    // The same layering through shell::handle_escape().
    z::set_open( true );
    focus_slot_via_tabs( z::focus_slot::new_select );
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    REQUIRE( z::is_selecting() );
    REQUIRE( ui2::shell::handle_escape( false ) );
    CHECK_FALSE( z::is_selecting() );
    CHECK( z::is_open() );
    REQUIRE( ui2::shell::handle_escape( false ) );
    CHECK_FALSE( z::is_open() );

    // F1 table: first Escape closes the table, panel stays open.
    z::set_open( true );
    REQUIRE( z::handle_key( SDLK_F1, false, false ) );
    CHECK( z::keys_help_open() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::keys_help_open() );
    CHECK( z::is_open() );

    // Text input focus: first Escape exits the input, second closes panel.
    focus_slot_via_tabs( z::focus_slot::filter );
    REQUIRE( z::focused_slot() == z::focus_slot::filter );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( z::is_open() );
    CHECK( z::focused_slot() == z::focus_slot::list );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_open() );

    // Delete confirmation: first Escape cancels only the confirmation.
    z::set_open( true );
    focus_slot_via_tabs( z::focus_slot::delete_zone );
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK( z::delete_confirm_open() );
    CHECK( z::is_open() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::delete_confirm_open() );
    CHECK( z::is_open() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_open() );
}

TEST_CASE( "ui2 zone key catalog is the single source for bar and F1 table",
           "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    const std::vector<z::key_entry> catalog = z::key_catalog();
    const std::vector<z::key_entry> table = z::key_table_entries();
    CHECK( table == catalog );

    std::vector<z::key_id> ids;
    ids.reserve( catalog.size() );
    for( const z::key_entry &entry : catalog ) {
        ids.push_back( entry.id );
    }
    CHECK( ids == std::vector<z::key_id>{
        z::key_id::nav_up,
        z::key_id::nav_down,
        z::key_id::page_prev,
        z::key_id::page_next,
        z::key_id::first_row,
        z::key_id::last_row,
        z::key_id::focus_next,
        z::key_id::activate_focus,
        z::key_id::help_keys,
        z::key_id::dismiss,
        z::key_id::hide_overlay,
        z::key_id::all_bindings,
    } );
    CHECK( catalog.size() == 12 );

    const z::key_entry &footer = catalog.back();
    CHECK( footer.id == z::key_id::all_bindings );
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( footer.sdl_key == 0 );
    CHECK( footer.label.empty() );
    CHECK( z::key_table_all_bindings() == footer );
    CHECK( std::ranges::count( catalog, z::key_id::all_bindings, &z::key_entry::id ) == 1 );

    const std::vector<std::pair<std::string, z::key_entry>> expected_labels = {
        { "↑", catalog[0] },
        { "↓", catalog[1] },
        { "PgUp", catalog[2] },
        { "PgDn", catalog[3] },
        { "Home", catalog[4] },
        { "End", catalog[5] },
        { "Tab / Shift+Tab", catalog[6] },
        { "Enter / Space", catalog[7] },
        { "F1", catalog[8] },
        { "Esc", catalog[9] },
        { "F10", catalog[10] },
    };
    for( const auto &[label, entry] : expected_labels ) {
        CHECK( entry.label == label );
        CHECK( entry.sdl_key != 0 );
        CHECK_FALSE( entry.action.empty() );
        CHECK_FALSE( entry.bar_action.empty() );
    }

    const z::keybar_context list_ctx{
        .has_rows = true, .pending_rect = false, .has_selection = true,
        .text_focused = false, .selecting = false, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::list,
    };
    const z::keybar_context filter_ctx{
        .has_rows = true, .pending_rect = false, .has_selection = true,
        .text_focused = true, .selecting = false, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::filter,
    };
    const z::keybar_context new_name_ctx{
        .has_rows = true, .pending_rect = true, .has_selection = true,
        .text_focused = true, .selecting = false, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::new_name,
    };
    const z::keybar_context pending_ctx{
        .has_rows = true, .pending_rect = true, .has_selection = true,
        .text_focused = false, .selecting = false, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::cancel_pending,
    };
    const z::keybar_context button_ctx{
        .has_rows = true, .pending_rect = false, .has_selection = true,
        .text_focused = false, .selecting = false, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::delete_zone,
    };
    const z::keybar_context selecting_ctx{
        .has_rows = true, .pending_rect = false, .has_selection = true,
        .text_focused = false, .selecting = true, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::new_select,
    };
    const z::keybar_context help_ctx{
        .has_rows = true, .pending_rect = false, .has_selection = true,
        .text_focused = false, .selecting = false, .confirm_open = false,
        .help_open = true, .focus = z::focus_slot::list,
    };
    const z::keybar_context confirm_ctx{
        .has_rows = true, .pending_rect = false, .has_selection = true,
        .text_focused = false, .selecting = false, .confirm_open = true,
        .help_open = false, .focus = z::focus_slot::delete_zone,
    };
    const z::keybar_context type_list_ctx{
        .has_rows = true, .pending_rect = true, .has_selection = true,
        .text_focused = false, .selecting = false, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::list, .type_list_open = true,
    };
    const z::keybar_context empty_ctx{
        .has_rows = false, .pending_rect = false, .has_selection = false,
        .text_focused = false, .selecting = false, .confirm_open = false,
        .help_open = false, .focus = z::focus_slot::list,
    };

    const std::vector<z::keybar_context> contexts = {
        list_ctx, filter_ctx, new_name_ctx, pending_ctx, button_ctx,
        selecting_ctx, help_ctx, confirm_ctx, type_list_ctx, empty_ctx,
    };
    for( const z::keybar_context &context : contexts ) {
        const std::vector<z::key_entry> bar = z::keybar_entries( context );
        for( const z::key_entry &entry : bar ) {
            INFO( "bar entry " << entry.label );
            CHECK( z::key_handles( entry.id, context ) );
            const auto in_catalog = std::ranges::find( catalog, entry.id, &z::key_entry::id );
            REQUIRE( in_catalog != catalog.end() );
            CHECK( *in_catalog == entry );
        }
        for( const z::key_entry &entry : catalog ) {
            INFO( "catalog entry " << entry.label );
            const bool handled = z::key_handles( entry.id, context );
            const bool in_bar =
                std::ranges::find( bar, entry.id, &z::key_entry::id ) != bar.end();
            CHECK( in_bar == handled );
            if( entry.id == z::key_id::all_bindings ) {
                CHECK_FALSE( handled );
                CHECK( z::key_dispatch_effect( entry.id, context ) == z::key_effect::none );
                CHECK_FALSE( z::key_for_key( 0, false, context ).has_value() );
                continue;
            }
            if( handled ) {
                if( entry.id == z::key_id::activate_focus ) {
                    CHECK( z::key_for_key( SDLK_RETURN, false, context ) == entry.id );
                    CHECK( z::key_for_key( SDLK_SPACE, false, context ) == entry.id );
                } else {
                    CHECK( z::key_for_key( entry.sdl_key, false, context ) == entry.id );
                }
                CHECK( z::key_dispatch_effect( entry.id, context ) != z::key_effect::none );
            } else {
                CHECK( z::key_dispatch_effect( entry.id, context ) == z::key_effect::none );
                CHECK_FALSE( z::key_for_key( entry.sdl_key, false, context ).has_value() );
            }
        }
        const std::string text = z::keybar_text( context );
        CHECK_FALSE( text.empty() );
        for( const z::key_entry &entry : bar ) {
            std::string action = entry.bar_action;
            if( entry.id == z::key_id::dismiss ) {
                if( context.selecting ) {
                    action = "取消框选";
                } else if( context.help_open ) {
                    action = "关闭键位表";
                } else if( context.confirm_open ) {
                    action = "取消删除";
                } else if( context.type_list_open ) {
                    action = "关闭类型列表";
                } else if( context.text_focused ) {
                    action = "退出输入";
                }
            }
            CHECK( text.find( entry.label + " " + action ) != std::string::npos );
        }
    }

    const std::string list_text = z::keybar_text( list_ctx );
    CHECK( list_text.find( "↑ 上移" ) != std::string::npos );
    CHECK( list_text.find( "↓ 下移" ) != std::string::npos );
    CHECK( list_text.find( "PgUp 上页" ) != std::string::npos );
    CHECK( list_text.find( "PgDn 下页" ) != std::string::npos );
    CHECK( list_text.find( "Home 首项" ) != std::string::npos );
    CHECK( list_text.find( "End 末项" ) != std::string::npos );
    CHECK( list_text.find( "Tab / Shift+Tab 切焦点" ) != std::string::npos );
    CHECK( list_text.find( "F1 键位表" ) != std::string::npos );
    CHECK( list_text.find( "Esc 关闭/返回" ) != std::string::npos );
    CHECK( list_text.find( "F10 隐藏界面" ) != std::string::npos );
    CHECK( list_text.find( "输入过滤关键词…" ) == std::string::npos );
    CHECK( list_text.find( "Enter / Space" ) == std::string::npos );

    const std::string filter_text = z::keybar_text( filter_ctx );
    CHECK( filter_text.find( "输入过滤关键词…" ) != std::string::npos );
    CHECK( filter_text.find( "Tab / Shift+Tab 切焦点" ) != std::string::npos );
    CHECK( filter_text.find( "F1 键位表" ) != std::string::npos );
    CHECK( filter_text.find( "Esc 退出输入" ) != std::string::npos );
    CHECK( filter_text.find( "↑ 上移" ) == std::string::npos );
    CHECK( filter_text.find( "Enter / Space" ) == std::string::npos );

    const std::string new_name_text = z::keybar_text( new_name_ctx );
    INFO( "new_name_text=[" << new_name_text << "]" );
    CHECK( new_name_text.find( "输入新区域名称…" ) != std::string::npos );
    CHECK( new_name_text.find( "Esc 退出输入" ) != std::string::npos );

    const std::string pending_text = z::keybar_text( pending_ctx );
    CHECK( pending_text.find( "Enter / Space 激活" ) != std::string::npos );
    CHECK( pending_text.find( "↑ 上移" ) == std::string::npos );

    const std::string selecting_text = z::keybar_text( selecting_ctx );
    CHECK( selecting_text.find( "框选中：键盘与鼠标归地图" ) != std::string::npos );
    CHECK( selecting_text.find( "Esc 取消框选" ) != std::string::npos );
    CHECK( selecting_text.find( "F10 隐藏界面" ) != std::string::npos );
    CHECK( selecting_text.find( "↑ 上移" ) == std::string::npos );
    CHECK( selecting_text.find( "F1 键位表" ) == std::string::npos );
    CHECK( selecting_text.find( "Tab / Shift+Tab" ) == std::string::npos );

    const std::string confirm_text = z::keybar_text( confirm_ctx );
    CHECK( confirm_text.find( "Esc 取消删除" ) != std::string::npos );
    CHECK( confirm_text.find( "F1 键位表" ) == std::string::npos );
    CHECK( confirm_text.find( "Tab / Shift+Tab" ) == std::string::npos );

    const std::string type_list_text = z::keybar_text( type_list_ctx );
    CHECK( type_list_text.find( "选择区域类型…" ) != std::string::npos );
    CHECK( type_list_text.find( "Esc 关闭类型列表" ) != std::string::npos );
    CHECK( type_list_text.find( "↑ 上移" ) != std::string::npos );
    CHECK( type_list_text.find( "Enter / Space 激活" ) != std::string::npos );
    CHECK( type_list_text.find( "F1 键位表" ) == std::string::npos );
    CHECK( type_list_text.find( "Tab / Shift+Tab" ) == std::string::npos );

    const std::string help_text = z::keybar_text( help_ctx );
    CHECK( help_text.find( "F1 键位表" ) != std::string::npos );
    CHECK( help_text.find( "Esc 关闭键位表" ) != std::string::npos );
    CHECK( help_text.find( "F10 隐藏界面" ) != std::string::npos );
    CHECK( help_text.find( "↑ 上移" ) == std::string::npos );
    CHECK( help_text.find( "Tab / Shift+Tab" ) == std::string::npos );

    // Focus ring order and disabled-slot skipping.
    CHECK( z::cycle_focus( z::focus_slot::filter, false, list_ctx ) ==
           z::focus_slot::new_select );
    CHECK( z::cycle_focus( z::focus_slot::new_select, false, list_ctx ) ==
           z::focus_slot::list );
    CHECK( z::cycle_focus( z::focus_slot::list, false, list_ctx ) ==
           z::focus_slot::rename );
    CHECK( z::cycle_focus( z::focus_slot::rename, false, list_ctx ) ==
           z::focus_slot::toggle );
    CHECK( z::cycle_focus( z::focus_slot::toggle, false, list_ctx ) ==
           z::focus_slot::reselect );
    CHECK( z::cycle_focus( z::focus_slot::reselect, false, list_ctx ) ==
           z::focus_slot::delete_zone );
    CHECK( z::cycle_focus( z::focus_slot::delete_zone, false, list_ctx ) ==
           z::focus_slot::filter );
    CHECK( z::cycle_focus( z::focus_slot::list, true, list_ctx ) ==
           z::focus_slot::new_select );
    CHECK( z::cycle_focus( z::focus_slot::filter, true, list_ctx ) ==
           z::focus_slot::delete_zone );

    CHECK( z::cycle_focus( z::focus_slot::new_select, false, pending_ctx ) ==
           z::focus_slot::new_name );
    CHECK( z::cycle_focus( z::focus_slot::new_name, false, pending_ctx ) ==
           z::focus_slot::type_filter );
    CHECK( z::cycle_focus( z::focus_slot::type_filter, false, pending_ctx ) ==
           z::focus_slot::create_zone );
    CHECK( z::cycle_focus( z::focus_slot::create_zone, false, pending_ctx ) ==
           z::focus_slot::cancel_pending );
    CHECK( z::cycle_focus( z::focus_slot::cancel_pending, false, pending_ctx ) ==
           z::focus_slot::list );
    CHECK( z::cycle_focus( z::focus_slot::list, false, empty_ctx ) ==
           z::focus_slot::filter );

    CHECK( z::focus_enabled( z::focus_slot::new_name, pending_ctx ) );
    CHECK_FALSE( z::focus_enabled( z::focus_slot::new_name, list_ctx ) );
    CHECK( z::focus_enabled( z::focus_slot::delete_zone, button_ctx ) );
    CHECK_FALSE( z::focus_enabled( z::focus_slot::delete_zone, empty_ctx ) );

    // F1 table footer queues the shared legacy screen and reopens the table.
    z::set_open( true );
    REQUIRE( z::handle_key( SDLK_F1, false, false ) );
    CHECK( z::keys_help_open() );
    z::activate_key_table_all_bindings();
    CHECK( z::all_bindings_pending() );
    CHECK_FALSE( z::keys_help_open() );
    CHECK( z::has_deferred_action() );
    z::reopen_key_table_after_all_bindings();
    CHECK_FALSE( z::all_bindings_pending() );
    CHECK( z::keys_help_open() );
    CHECK_FALSE( z::has_deferred_action() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::keys_help_open() );
    CHECK( z::is_open() );
}

TEST_CASE( "ui2 zone every catalog key has its specified effect", "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    add_default_zones();
    z::set_open( true );
    REQUIRE( z::selected_zone_index() == 0 );

    // Arrow navigation wraps both ways in ui2::list's viewport.
    REQUIRE( z::handle_key( SDLK_DOWN, false, false ) );
    CHECK( z::selected_zone_index() == 1 );
    REQUIRE( z::handle_key( SDLK_DOWN, false, false ) );
    CHECK( z::selected_zone_index() == 2 );
    REQUIRE( z::handle_key( SDLK_UP, false, false ) );
    CHECK( z::selected_zone_index() == 1 );
    REQUIRE( z::handle_key( SDLK_END, false, false ) );
    CHECK( z::selected_zone_index() == 4 );
    REQUIRE( z::handle_key( SDLK_DOWN, false, false ) );
    CHECK( z::selected_zone_index() == 0 );
    REQUIRE( z::handle_key( SDLK_UP, false, false ) );
    CHECK( z::selected_zone_index() == 4 );
    REQUIRE( z::handle_key( SDLK_HOME, false, false ) );
    CHECK( z::selected_zone_index() == 0 );

    // PageUp/PageDown move through the same viewport.
    REQUIRE( z::handle_key( SDLK_PAGEDOWN, false, false ) );
    CHECK( z::selected_zone_index() == 1 );
    REQUIRE( z::handle_key( SDLK_PAGEUP, false, false ) );
    CHECK( z::selected_zone_index() == 0 );

    // Tab / Shift+Tab walk the enabled slots and wrap.
    CHECK( z::focused_slot() == z::focus_slot::list );
    REQUIRE( z::handle_key( SDLK_TAB, false, false ) );
    CHECK( z::focused_slot() == z::focus_slot::rename );
    REQUIRE( z::handle_key( SDLK_TAB, true, false ) );
    CHECK( z::focused_slot() == z::focus_slot::list );

    // Enter/Space on the focused new-select button enters map selection.
    focus_slot_via_tabs( z::focus_slot::new_select );
    REQUIRE( z::handle_key( SDLK_SPACE, false, false ) );
    CHECK( z::is_selecting() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_selecting() );
    CHECK( z::is_open() );

    // Enter/Space on the focused cancel button clears the pending rectangle.
    z::set_pending_rect_for_test( tripoint_abs_ms( 1, 1, 0 ), tripoint_abs_ms( 2, 2, 0 ) );
    focus_slot_via_tabs( z::focus_slot::cancel_pending );
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK_FALSE( z::pending_rect_open() );
    CHECK( z::focused_slot() == z::focus_slot::list );
    CHECK( z::is_open() );

    // Enter/Space on focused delete opens the confirmation; Escape cancels it.
    focus_slot_via_tabs( z::focus_slot::delete_zone );
    REQUIRE( z::handle_key( SDLK_SPACE, false, false ) );
    CHECK( z::delete_confirm_open() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::delete_confirm_open() );
    CHECK( z::is_open() );

    // Enter/Space on focused reselect enters map selection for editing.
    focus_slot_via_tabs( z::focus_slot::reselect );
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK( z::is_selecting() );
    CHECK( z::has_deferred_action() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_selecting() );
    CHECK( z::is_open() );

    // F1 toggles the table; Escape closes only the table layer.
    REQUIRE( z::handle_key( SDLK_F1, false, false ) );
    CHECK( z::keys_help_open() );
    REQUIRE( z::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( z::keys_help_open() );
    REQUIRE( z::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_DOWN, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_TAB, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK( z::handle_key( SDLK_F10, false, false ) );
    CHECK( z::keys_help_open() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::keys_help_open() );
    CHECK( z::is_open() );

    // F10 belongs to the overlay layer: consumed without changing state.
    const z::focus_slot focus_before_f10 = z::focused_slot();
    CHECK( z::handle_key( SDLK_F10, false, false ) );
    CHECK( z::is_open() );
    CHECK( z::focused_slot() == focus_before_f10 );

    // Text focus blocks list navigation until Tab leaves it.
    focus_slot_via_tabs( z::focus_slot::filter );
    REQUIRE( z::focused_slot() == z::focus_slot::filter );
    CHECK_FALSE( z::handle_key( SDLK_DOWN, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_END, false, false ) );
    CHECK_FALSE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK( z::selected_zone_index() == 0 );
    REQUIRE( z::handle_key( SDLK_TAB, false, false ) );
    CHECK( z::focused_slot() == z::focus_slot::new_select );
}

TEST_CASE( "ui2 zone layout and F1 table fit both displays without overlap",
           "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    add_default_zones();
    z::set_pending_rect_for_test( tripoint_abs_ms( 10, 10, 0 ), tripoint_abs_ms( 14, 14, 0 ) );
    z::set_filter_for_test( "" );
    zone_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    z::set_open( true );

    ImGuiIO &io = ImGui::GetIO();
    const auto frame = []() {
        ImGui::NewFrame();
        z::draw();
        ImGui::EndFrame();
    };

    for( const ImVec2 display : { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) } ) {
        INFO( "display " << display.x << "x" << display.y );
        io.DisplaySize = display;
        frame();
        frame();
        ImGuiWindow *panel = find_active_window( "区域与营地" );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.x >= 0.0f );
        CHECK( panel->Pos.y >= 0.0f );
        CHECK( panel->Pos.x + panel->Size.x <= display.x + 0.5f );
        CHECK( panel->Pos.y + panel->Size.y <= display.y + 0.5f );
        CHECK( panel->ContentSize.x <= panel->Size.x + 1.0f );
        CHECK( panel->ContentSize.y <= panel->Size.y + 1.0f );

        const z::panel_layout layout = z::last_layout();
        REQUIRE( layout.panel.valid() );
        REQUIRE( layout.filter.valid() );
        REQUIRE( layout.new_name.valid() );
        REQUIRE( layout.type_filter.valid() );
        REQUIRE( layout.list.valid() );
        REQUIRE( layout.detail.valid() );
        REQUIRE( layout.keybar.valid() );
        CHECK( rect_contains( layout.panel, layout.filter ) );
        CHECK( rect_contains( layout.panel, layout.new_name ) );
        CHECK( rect_contains( layout.panel, layout.type_filter ) );
        CHECK( rect_contains( layout.panel, layout.list ) );
        CHECK( rect_contains( layout.panel, layout.detail ) );
        CHECK( rect_contains( layout.panel, layout.keybar ) );
        CHECK( layout.filter.x >= 0.0f );
        CHECK( layout.filter.x + layout.filter.width <= display.x + 0.5f );
        CHECK( layout.new_name.x + layout.new_name.width <= display.x + 0.5f );
        CHECK( layout.list.x + layout.list.width <= display.x + 0.5f );
        CHECK_FALSE( layout.filter.intersects( layout.new_name ) );
        CHECK_FALSE( layout.filter.intersects( layout.list ) );
        CHECK_FALSE( layout.new_name.intersects( layout.list ) );
        CHECK_FALSE( layout.new_name.intersects( layout.type_filter ) );
        CHECK_FALSE( layout.list.intersects( layout.detail ) );
        CHECK_FALSE( layout.list.intersects( layout.keybar ) );

        CHECK_FALSE( z::keybar_shown_text().empty() );
        CHECK( z::keybar_shown_text() == z::keybar_text( z::keybar_context_now() ) );
        CHECK( z::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );
        CHECK( z::keybar_shown_text().find( "F1 键位表" ) != std::string::npos );
        CHECK( z::focus_ring_visible() );

        REQUIRE( z::handle_key( SDLK_F1, false, false ) );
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
        REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
        frame();
        frame();
        CHECK_FALSE( z::keys_help_open() );
        CHECK( find_active_window( "键位表" ) == nullptr );
        CHECK( z::is_open() );
    }
}

TEST_CASE( "ui2 zone focused inputs activate and accept text without leaking hotkeys",
           "[ui][ui2_zone][overlay_kb]" )
{
    zone_test_scope scope;
    add_default_zones();
    const bool was_overlay = cata_imgui::is_open();
    if( !was_overlay ) {
        cata_imgui::toggle();
    }
    const auto restore_overlay = on_out_of_scope( [was_overlay]() {
        if( cata_imgui::is_open() != was_overlay ) {
            cata_imgui::toggle();
        }
    } );
    zone_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    z::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        z::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    // Tab to the filter box and settle: ImGui must really own the active input.
    focus_slot_via_tabs( z::focus_slot::filter );
    for( int settle = 0; settle < 3; ++settle ) {
        frame();
    }
    REQUIRE( z::focused_slot() == z::focus_slot::filter );
    REQUIRE( io.WantTextInput );
    CHECK( cata_imgui::want_text_input() );
    CHECK_FALSE( z::handle_key( 'i', false, false ) );
    CHECK_FALSE( ui2::shell::handle_hotkey( {
        .sdl_key = 'i',
        .text_input = io.WantTextInput,
        .repeat = false,
        .ctrl = false,
        .alt = false,
    } ) );
    io.AddInputCharactersUTF8( "loot" );
    frame();
    frame();
    CHECK( z::filter_text() == "loot" );
    CHECK( z::visible_zone_names() == std::vector<std::string>{ "仓库 杂物" } );

    // Pending creation focuses the new-name box after selection completes; its
    // text input must activate too, not stay a dead SetKeyboardFocusHere call.
    z::set_pending_rect_for_test( tripoint_abs_ms( 1, 1, 0 ), tripoint_abs_ms( 2, 2, 0 ) );
    z::set_filter_for_test( "" );
    focus_slot_via_tabs( z::focus_slot::new_name );
    for( int settle = 0; settle < 3; ++settle ) {
        frame();
    }
    REQUIRE( z::focused_slot() == z::focus_slot::new_name );
    REQUIRE( io.WantTextInput );
    CHECK( cata_imgui::want_text_input() );
    CHECK_FALSE( z::handle_key( 'i', false, false ) );
    io.AddInputCharactersUTF8( "X" );
    frame();
    frame();
    CHECK( z::new_name_text() == "X" );

    // Rename supports Enter submission through the same key catalog.
    focus_slot_via_tabs( z::focus_slot::rename );
    for( int settle = 0; settle < 3; ++settle ) {
        frame();
    }
    REQUIRE( z::focused_slot() == z::focus_slot::rename );
    REQUIRE( io.WantTextInput );
    z::set_rename_for_test( "改名的区域" );
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK( z::selected_zone_name() == "改名的区域" );
    CHECK( z::rename_text() == "改名的区域" );
}

TEST_CASE( "ui2 zone type selector pages and selects beyond the first eight types",
           "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    add_default_zones();
    z::set_type_filter_for_test( "" );
    const std::vector<std::string> all_types = z::visible_type_names();
    REQUIRE( all_types.size() > 8 );
    zone_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    z::set_open( true );
    z::set_pending_rect_for_test( tripoint_abs_ms( 1, 1, 0 ), tripoint_abs_ms( 2, 2, 0 ) );
    const auto frame = []() {
        ImGui::NewFrame();
        z::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    z::open_type_list_for_test();
    frame();
    frame();
    REQUIRE( z::type_list_open() );
    CHECK( z::visible_type_names() == all_types );

    // First page, then page down to the second page.
    REQUIRE( z::handle_key( SDLK_HOME, false, false ) );
    CHECK( z::type_list_selected_index() == 0 );
    CHECK( z::type_list_page_start() == 0 );
    REQUIRE( z::handle_key( SDLK_PAGEDOWN, false, false ) );
    CHECK( z::type_list_selected_index() == 8 );
    CHECK( z::type_list_page_start() == 8 );
    frame();
    frame();

    // End reaches the last type even when it lives many pages below.
    const int last_index = static_cast<int>( all_types.size() ) - 1;
    REQUIRE( z::handle_key( SDLK_END, false, false ) );
    CHECK( z::type_list_selected_index() == last_index );
    CHECK( z::type_list_page_start() == ( last_index / 8 ) * 8 );
    frame();
    frame();
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK_FALSE( z::type_list_open() );
    CHECK( z::selected_type_name() == all_types.back() );
    frame();
    frame();

    // Reopen, Escape closes only the type selector; panel and pending survive.
    z::open_type_list_for_test();
    frame();
    frame();
    REQUIRE( z::type_list_open() );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::type_list_open() );
    CHECK( z::is_open() );
    CHECK( z::pending_rect_open() );
    frame();
    frame();
    CHECK_FALSE( z::type_list_open() );

    // Page down, step down once more and pick a type past the eighth row.
    z::open_type_list_for_test();
    frame();
    frame();
    REQUIRE( z::type_list_open() );
    REQUIRE( z::handle_key( SDLK_HOME, false, false ) );
    REQUIRE( z::handle_key( SDLK_PAGEDOWN, false, false ) );
    REQUIRE( z::handle_key( SDLK_DOWN, false, false ) );
    const int chosen_index = z::type_list_selected_index();
    REQUIRE( chosen_index == 9 );
    frame();
    frame();
    REQUIRE( z::handle_key( SDLK_RETURN, false, false ) );
    CHECK( z::selected_type_name() == all_types[static_cast<size_t>( chosen_index )] );
    CHECK_FALSE( z::type_list_open() );
}

TEST_CASE( "ui2 zone escape unwinds pending editing and restores selection and scroll",
           "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    for( int i = 0; i < 30; ++i ) {
        add_zone( "区域 " + std::to_string( i ), "AUTO_DRINK", true, i );
    }
    zone_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    z::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        z::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( z::selected_zone_name() == "区域 0" );

    REQUIRE( z::handle_key( SDLK_END, false, false ) );
    frame();
    frame();
    frame();
    const std::string selected_before = z::selected_zone_name();
    REQUIRE( selected_before == "区域 29" );
    const int page_before = z::list_page_start();
    const float scroll_before = z::list_scroll_y();
    REQUIRE( page_before > 0 );
    CHECK( scroll_before >= 0.0f );

    // A pending rectangle is its own Escape layer: cancel keeps the panel open
    // and restores the pre-selection row, page start and scroll offset.
    z::set_pending_rect_for_test( tripoint_abs_ms( 10, 10, 0 ), tripoint_abs_ms( 14, 14, 0 ) );
    REQUIRE( z::pending_rect_open() );
    CHECK( z::selected_zone_name() == selected_before );
    frame();
    frame();
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::pending_rect_open() );
    CHECK( z::is_open() );
    CHECK( z::selected_zone_name() == selected_before );
    CHECK( z::list_page_start() == page_before );
    CHECK( z::list_scroll_y() == Approx( scroll_before ) );
    frame();
    frame();
    frame();
    CHECK( z::is_open() );
    CHECK( z::selected_zone_name() == selected_before );
    CHECK( z::list_page_start() == page_before );
    CHECK( z::list_scroll_y() == Approx( scroll_before ) );

    // Text input is a layer inside pending editing: input -> pending -> panel.
    z::set_pending_rect_for_test( tripoint_abs_ms( 10, 10, 0 ), tripoint_abs_ms( 14, 14, 0 ) );
    focus_slot_via_tabs( z::focus_slot::new_name );
    frame();
    frame();
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( z::pending_rect_open() );
    CHECK( z::is_open() );
    CHECK( z::focused_slot() == z::focus_slot::list );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::pending_rect_open() );
    CHECK( z::is_open() );
    CHECK( z::selected_zone_name() == selected_before );
    REQUIRE( z::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( z::is_open() );
}

TEST_CASE( "ui2 zone empty filtered list still draws the focus ring", "[ui][ui2_zone]" )
{
    zone_test_scope scope;
    add_default_zones();
    zone_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    z::set_open( true );
    z::set_filter_for_test( "没有这个区域" );
    const auto frame = []() {
        ImGui::NewFrame();
        z::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    CHECK( z::visible_zone_names().empty() );
    CHECK( z::focused_slot() == z::focus_slot::list );
    CHECK( z::focus_ring_visible() );
}

#endif // TILES
