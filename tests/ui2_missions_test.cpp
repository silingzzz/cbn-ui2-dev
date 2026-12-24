#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_missions.h"
#include "cata_imgui_ui2_shell.h"
#include "catch/catch.hpp"
#include "character_id.h"
#include "game.h"
#include "mission.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace m = ui2::missions;

struct missions_test_scope {
    missions_test_scope() {
        reset_ui_and_missions();
        clear_all_state();
    }

    ~missions_test_scope() {
        reset_ui_and_missions();
    }

    static void reset_ui_and_missions() {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        m::set_open( false );
        m::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
        avatar &you = get_avatar();
        you.reset_all_missions();
        mission::clear_all();
    }

    missions_test_scope( const missions_test_scope & ) = delete;
    auto operator=( const missions_test_scope & ) -> missions_test_scope & = delete;
};

/// Deterministic mission fixture with two rows per tab.
struct mission_fixture {
    mission *black_box = nullptr;
    mission *deputy = nullptr;
    mission *flag = nullptr;
    mission *transcript = nullptr;
    mission *photo = nullptr;
    mission *worth = nullptr;
};

auto reserve_mission( const char *type_id ) -> mission *
{
    mission *created = mission::reserve_new( mission_type_id( type_id ), character_id() );
    REQUIRE( created != nullptr );
    return created;
}

auto make_fixture() -> mission_fixture
{
    avatar &you = get_avatar();
    mission_fixture f;

    f.black_box = reserve_mission( "MISSION_GET_BLACK_BOX" );
    f.deputy = reserve_mission( "MISSION_GET_DEPUTY_BADGE" );
    you.on_mission_assignment( *f.black_box );
    you.on_mission_assignment( *f.deputy );

    f.flag = reserve_mission( "MISSION_GET_FLAG" );
    f.transcript = reserve_mission( "MISSION_GET_BLACK_BOX_TRANSCRIPT" );
    you.on_mission_assignment( *f.flag );
    you.on_mission_assignment( *f.transcript );
    you.on_mission_finished( *f.flag );
    you.on_mission_finished( *f.transcript );

    f.photo = reserve_mission( "MISSION_GET_CITY_COP_MOMENTO" );
    f.worth = reserve_mission( "MISSION_PROVE_YOUR_WORTH" );
    you.on_mission_assignment( *f.photo );
    you.on_mission_assignment( *f.worth );
    f.photo->fail();
    f.worth->fail();

    // A deterministic starting tracked mission: the second active row, so
    // the first row starts untracked and its button reads "设为当前追踪".
    you.set_active_mission( *f.deputy );
    return f;
}

/// Throwaway ImGui context for tests that draw the real panel. There is no
/// renderer backend here, so the font atlas is built by hand before NewFrame.
struct missions_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    missions_imgui_test_context() {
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

    ~missions_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    missions_imgui_test_context( const missions_imgui_test_context & ) = delete;
    auto operator=( const missions_imgui_test_context & ) -> missions_imgui_test_context & = delete;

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

} // namespace

TEST_CASE( "ui2 missions visible rows match filtered collect_missions per tab",
           "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    const mission_fixture f = make_fixture();
    avatar &you = get_avatar();

    REQUIRE( you.get_active_missions() == std::vector<mission *>{ f.black_box, f.deputy } );
    REQUIRE( you.get_completed_missions() == std::vector<mission *>{ f.flag, f.transcript } );
    REQUIRE( you.get_failed_missions() == std::vector<mission *>{ f.photo, f.worth } );

    const std::vector<m::mission_row> active_rows = m::rows_for_tab( m::tab_kind::active );
    REQUIRE( active_rows.size() == 2 );
    CHECK( active_rows[0].id == f.black_box->get_id() );
    CHECK( active_rows[0].name == "Retrieve Military Black Box" );
    CHECK_FALSE( active_rows[0].tracked );
    CHECK( active_rows[1].id == f.deputy->get_id() );
    CHECK( active_rows[1].name == "Find Deputy Badge" );
    CHECK( active_rows[1].tracked );
    CHECK( m::visible_indices( active_rows, "" ) == std::vector<int>{ 0, 1 } );
    CHECK( m::visible_indices( active_rows, "black box" ) == std::vector<int>{ 0 } );
    CHECK( m::visible_indices( active_rows, "BLACK BOX" ) == std::vector<int>{ 0 } );
    CHECK( m::visible_indices( active_rows, "extract it from the vehicle" ) ==
           std::vector<int>{ 0 } );
    CHECK( m::visible_indices( active_rows, "deputy" ) == std::vector<int>{ 1 } );
    CHECK( m::visible_indices( active_rows, "armory" ).empty() );
    CHECK( m::visible_indices( active_rows, "missing" ).empty() );

    const std::vector<m::mission_row> completed_rows = m::rows_for_tab( m::tab_kind::completed );
    REQUIRE( completed_rows.size() == 2 );
    CHECK( completed_rows[0].id == f.flag->get_id() );
    CHECK( completed_rows[0].name == "Find Flag" );
    CHECK_FALSE( completed_rows[0].tracked );
    CHECK( completed_rows[1].id == f.transcript->get_id() );
    CHECK( completed_rows[1].name == "Retrieve Black Box Transcript" );
    CHECK_FALSE( completed_rows[1].tracked );
    CHECK( m::visible_indices( completed_rows, "" ) == std::vector<int>{ 0, 1 } );
    CHECK( m::visible_indices( completed_rows, "flag" ) == std::vector<int>{ 0 } );
    CHECK( m::visible_indices( completed_rows, "black box" ) == std::vector<int>{ 1 } );
    CHECK( m::visible_indices( completed_rows, "science lab" ) == std::vector<int>{ 1 } );
    CHECK( m::visible_indices( completed_rows, "deputy" ).empty() );

    const std::vector<m::mission_row> failed_rows = m::rows_for_tab( m::tab_kind::failed );
    REQUIRE( failed_rows.size() == 2 );
    CHECK( failed_rows[0].id == f.photo->get_id() );
    CHECK( failed_rows[0].name == "Retrieve Family Photo" );
    CHECK_FALSE( failed_rows[0].tracked );
    CHECK( failed_rows[1].id == f.worth->get_id() );
    CHECK( failed_rows[1].name == "Prove your worth to Foodperson" );
    CHECK_FALSE( failed_rows[1].tracked );
    CHECK( m::visible_indices( failed_rows, "" ) == std::vector<int>{ 0, 1 } );
    CHECK( m::visible_indices( failed_rows, "photo" ) == std::vector<int>{ 0 } );
    CHECK( m::visible_indices( failed_rows, "armory" ) == std::vector<int>{ 0 } );
    CHECK( m::visible_indices( failed_rows, "foodperson" ) == std::vector<int>{ 1 } );
    CHECK( m::visible_indices( failed_rows, "black box" ).empty() );

    // The live panel walks the same collect_missions(tab) -> visible rows.
    m::set_open( true );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    CHECK( m::visible_mission_ids() ==
           std::vector<int>{ f.black_box->get_id(), f.deputy->get_id() } );
    m::set_search_for_test( "deputy" );
    CHECK( m::visible_mission_ids() == std::vector<int>{ f.deputy->get_id() } );
    m::set_search_for_test( "" );
    m::set_tab( m::tab_kind::completed );
    CHECK( m::visible_mission_ids() ==
           std::vector<int>{ f.flag->get_id(), f.transcript->get_id() } );
    m::set_search_for_test( "black box" );
    CHECK( m::visible_mission_ids() == std::vector<int>{ f.transcript->get_id() } );
    m::set_search_for_test( "" );
    m::set_tab( m::tab_kind::failed );
    CHECK( m::visible_mission_ids() ==
           std::vector<int>{ f.photo->get_id(), f.worth->get_id() } );
    m::set_search_for_test( "foodperson" );
    CHECK( m::visible_mission_ids() == std::vector<int>{ f.worth->get_id() } );
}

TEST_CASE( "ui2 missions tab switch resets selection to first visible row",
           "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    const mission_fixture f = make_fixture();
    m::set_open( true );

    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );

    // Switching tabs always returns to the first visible row.
    m::set_tab( m::tab_kind::completed );
    CHECK( m::current_tab() == m::tab_kind::completed );
    CHECK( m::selected_mission_id() == f.flag->get_id() );
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK( m::selected_mission_id() == f.transcript->get_id() );

    m::set_tab( m::tab_kind::failed );
    CHECK( m::selected_mission_id() == f.photo->get_id() );
    m::set_tab( m::tab_kind::active );
    // Back on active: first row, not the second row selected before leaving.
    CHECK( m::selected_mission_id() == f.black_box->get_id() );

    // In-tab filtering keeps a still-visible selection and falls back to the
    // first matching row when the selection is filtered out.
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    m::set_search_for_test( "deputy" );
    CHECK( m::visible_mission_ids() == std::vector<int>{ f.deputy->get_id() } );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    m::set_search_for_test( "" );
    CHECK( m::visible_mission_ids() ==
           std::vector<int>{ f.black_box->get_id(), f.deputy->get_id() } );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    m::set_search_for_test( "black box" );
    CHECK( m::visible_mission_ids() == std::vector<int>{ f.black_box->get_id() } );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    m::set_search_for_test( "missing" );
    CHECK( m::visible_mission_ids().empty() );
    CHECK( m::selected_mission_id() == -1 );
    m::set_search_for_test( "" );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
}

TEST_CASE( "ui2 missions tracking updates button and row prefix", "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    mission_fixture f = make_fixture();
    avatar &you = get_avatar();
    REQUIRE( you.get_active_mission() == f.deputy );

    m::set_open( true );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    CHECK( m::track_button_text() == "设为当前追踪" );
    CHECK( m::visible_row_texts() ==
           std::vector<std::string>{ "Retrieve Military Black Box", "[追踪中] Find Deputy Badge" } );

    // Enter on the focused track button switches the tracked mission.
    REQUIRE( m::focused_slot() == m::focus_slot::list );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( m::focused_slot() == m::focus_slot::track );
    REQUIRE( m::handle_key( SDLK_RETURN, false, false ) );
    CHECK( you.get_active_mission() == f.black_box );
    CHECK( m::is_open() );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    CHECK( m::track_button_text() == "当前正在追踪" );
    CHECK( m::visible_row_texts() ==
           std::vector<std::string>{ "[追踪中] Retrieve Military Black Box", "Find Deputy Badge" } );
    CHECK_FALSE( m::has_deferred_action() );

    // Space on the focused track button activates the same action.
    m::set_open( false );
    m::reset_session();
    you.reset_all_missions();
    mission::clear_all();
    f = make_fixture();
    you.set_active_mission( *f.black_box );
    m::set_open( true );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    CHECK( m::track_button_text() == "设为当前追踪" );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( m::focused_slot() == m::focus_slot::track );
    REQUIRE( m::handle_key( SDLK_SPACE, false, false ) );
    CHECK( you.get_active_mission() == f.deputy );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    CHECK( m::track_button_text() == "当前正在追踪" );
    CHECK( m::visible_row_texts() ==
           std::vector<std::string>{ "Retrieve Military Black Box", "[追踪中] Find Deputy Badge" } );

    // The track button only exists on the active tab; switching tabs resets
    // the selection to the first active row, which is untracked again.
    m::set_tab( m::tab_kind::completed );
    CHECK( m::track_button_text().empty() );
    m::set_tab( m::tab_kind::failed );
    CHECK( m::track_button_text().empty() );
    m::set_tab( m::tab_kind::active );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    CHECK( m::track_button_text() == "设为当前追踪" );
    CHECK( m::visible_row_texts() ==
           std::vector<std::string>{ "Retrieve Military Black Box", "[追踪中] Find Deputy Badge" } );
}

TEST_CASE( "ui2 missions key catalog is the single source for bar and F1 table",
           "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    const std::vector<m::key_entry> catalog = m::key_catalog();
    const std::vector<m::key_entry> table = m::key_table_entries();
    CHECK( table == catalog );

    std::vector<m::key_id> ids;
    ids.reserve( catalog.size() );
    for( const m::key_entry &entry : catalog ) {
        ids.push_back( entry.id );
    }
    CHECK( ids == std::vector<m::key_id>{
        m::key_id::nav_up,
        m::key_id::nav_down,
        m::key_id::page_prev,
        m::key_id::page_next,
        m::key_id::first_row,
        m::key_id::last_row,
        m::key_id::tab_prev,
        m::key_id::tab_next,
        m::key_id::focus_next,
        m::key_id::activate_focus,
        m::key_id::help_keys,
        m::key_id::dismiss,
        m::key_id::hide_overlay,
        m::key_id::all_bindings,
    } );

    const m::key_entry &footer = catalog.back();
    CHECK( footer.id == m::key_id::all_bindings );
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( footer.sdl_key == 0 );
    CHECK( footer.label.empty() );
    CHECK( m::key_table_all_bindings() == footer );
    CHECK( std::ranges::count( catalog, m::key_id::all_bindings, &m::key_entry::id ) == 1 );
    CHECK( catalog.size() == 14 );

    const std::vector<std::pair<std::string, m::key_entry>> expected_labels = {
        { "↑", catalog[0] },
        { "↓", catalog[1] },
        { "PgUp", catalog[2] },
        { "PgDn", catalog[3] },
        { "Home", catalog[4] },
        { "End", catalog[5] },
        { "←", catalog[6] },
        { "→", catalog[7] },
        { "Tab / Shift+Tab", catalog[8] },
        { "Enter / Space", catalog[9] },
        { "F1", catalog[10] },
        { "Esc", catalog[11] },
        { "F10", catalog[12] },
    };
    for( const auto &[label, entry] : expected_labels ) {
        CHECK( entry.label == label );
        CHECK( entry.sdl_key != 0 );
        CHECK_FALSE( entry.action.empty() );
        CHECK_FALSE( entry.bar_action.empty() );
    }

    const m::keybar_context list_ctx{
        .has_rows = true,
        .search_focused = false,
        .help_open = false,
        .focus = m::focus_slot::list,
        .tab = m::tab_kind::active,
    };
    const m::keybar_context search_ctx{
        .has_rows = true,
        .search_focused = true,
        .help_open = false,
        .focus = m::focus_slot::search,
        .tab = m::tab_kind::active,
    };
    const m::keybar_context tab_ctx{
        .has_rows = true,
        .search_focused = false,
        .help_open = false,
        .focus = m::focus_slot::tab_completed,
        .tab = m::tab_kind::active,
    };
    const m::keybar_context track_ctx{
        .has_rows = true,
        .search_focused = false,
        .help_open = false,
        .focus = m::focus_slot::track,
        .tab = m::tab_kind::active,
    };
    const m::keybar_context help_ctx{
        .has_rows = true,
        .search_focused = false,
        .help_open = true,
        .focus = m::focus_slot::list,
        .tab = m::tab_kind::active,
    };
    const m::keybar_context completed_ctx{
        .has_rows = true,
        .search_focused = false,
        .help_open = false,
        .focus = m::focus_slot::list,
        .tab = m::tab_kind::completed,
    };
    const m::keybar_context empty_ctx{
        .has_rows = false,
        .search_focused = false,
        .help_open = false,
        .focus = m::focus_slot::list,
        .tab = m::tab_kind::active,
    };

    const std::vector<m::keybar_context> contexts = {
        list_ctx, search_ctx, tab_ctx, track_ctx, help_ctx, completed_ctx, empty_ctx,
    };
    for( const m::keybar_context &context : contexts ) {
        const std::vector<m::key_entry> bar = m::keybar_entries( context );
        for( const m::key_entry &entry : bar ) {
            INFO( "bar entry " << entry.label );
            CHECK( m::key_handles( entry.id, context ) );
            const auto in_catalog = std::ranges::find( catalog, entry.id, &m::key_entry::id );
            REQUIRE( in_catalog != catalog.end() );
            CHECK( *in_catalog == entry );
        }
        for( const m::key_entry &entry : catalog ) {
            INFO( "catalog entry " << entry.label );
            const bool handled = m::key_handles( entry.id, context );
            const bool in_bar =
                std::ranges::find( bar, entry.id, &m::key_entry::id ) != bar.end();
            CHECK( in_bar == handled );
            if( entry.id == m::key_id::all_bindings ) {
                CHECK_FALSE( handled );
                CHECK( m::key_dispatch_effect( entry.id, context ) == m::key_effect::none );
                continue;
            }
            if( handled ) {
                if( entry.id == m::key_id::activate_focus ) {
                    CHECK( m::key_for_key( SDLK_RETURN, false, context ) == entry.id );
                    CHECK( m::key_for_key( SDLK_SPACE, false, context ) == entry.id );
                } else {
                    CHECK( m::key_for_key( entry.sdl_key, false, context ) == entry.id );
                }
                CHECK( m::key_dispatch_effect( entry.id, context ) != m::key_effect::none );
            } else {
                CHECK( m::key_dispatch_effect( entry.id, context ) == m::key_effect::none );
                CHECK_FALSE( m::key_for_key( entry.sdl_key, false, context ).has_value() );
            }
        }
        const std::string text = m::keybar_text( context );
        CHECK_FALSE( text.empty() );
        for( const m::key_entry &entry : bar ) {
            const std::string action = entry.id == m::key_id::dismiss && context.help_open ?
                                       "关闭键位表" :
                                       ( entry.id == m::key_id::dismiss && context.search_focused ?
                                         "退出搜索" : entry.bar_action );
            CHECK( text.find( entry.label + " " + action ) != std::string::npos );
        }
    }

    const std::string list_text = m::keybar_text( list_ctx );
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
    CHECK( list_text.find( "输入搜索关键词…" ) == std::string::npos );
    CHECK( list_text.find( "Enter / Space" ) == std::string::npos );

    const std::string search_text = m::keybar_text( search_ctx );
    CHECK( search_text.find( "输入搜索关键词…" ) != std::string::npos );
    CHECK( search_text.find( "Tab / Shift+Tab 切焦点" ) != std::string::npos );
    CHECK( search_text.find( "F1 键位表" ) != std::string::npos );
    CHECK( search_text.find( "Esc 退出搜索" ) != std::string::npos );
    CHECK( search_text.find( "↑ 上移" ) == std::string::npos );
    CHECK( search_text.find( "↓ 下移" ) == std::string::npos );
    CHECK( search_text.find( "PgUp" ) == std::string::npos );
    CHECK( search_text.find( "Enter / Space" ) == std::string::npos );

    const std::string tab_text = m::keybar_text( tab_ctx );
    CHECK( tab_text.find( "Enter / Space 激活" ) != std::string::npos );
    CHECK( tab_text.find( "Tab / Shift+Tab 切焦点" ) != std::string::npos );
    CHECK( tab_text.find( "↑ 上移" ) == std::string::npos );
    CHECK( tab_text.find( "输入搜索关键词…" ) == std::string::npos );

    const std::string help_text = m::keybar_text( help_ctx );
    CHECK( help_text.find( "F1 键位表" ) != std::string::npos );
    CHECK( help_text.find( "Esc 关闭键位表" ) != std::string::npos );
    CHECK( help_text.find( "F10 隐藏界面" ) != std::string::npos );
    CHECK( help_text.find( "↑ 上移" ) == std::string::npos );
    CHECK( help_text.find( "Tab / Shift+Tab" ) == std::string::npos );
    CHECK( help_text.find( "Enter / Space" ) == std::string::npos );

    // Focus ring order and disabled-slot skipping.
    CHECK( m::cycle_focus( m::focus_slot::search, false, list_ctx ) == m::focus_slot::list );
    CHECK( m::cycle_focus( m::focus_slot::list, false, list_ctx ) == m::focus_slot::track );
    CHECK( m::cycle_focus( m::focus_slot::track, false, list_ctx ) == m::focus_slot::legacy );
    CHECK( m::cycle_focus( m::focus_slot::legacy, false, list_ctx ) ==
           m::focus_slot::tab_active );
    CHECK( m::cycle_focus( m::focus_slot::tab_active, false, list_ctx ) ==
           m::focus_slot::tab_completed );
    CHECK( m::cycle_focus( m::focus_slot::tab_completed, false, list_ctx ) ==
           m::focus_slot::tab_failed );
    CHECK( m::cycle_focus( m::focus_slot::tab_failed, false, list_ctx ) ==
           m::focus_slot::search );
    CHECK( m::cycle_focus( m::focus_slot::list, true, list_ctx ) == m::focus_slot::search );
    CHECK( m::cycle_focus( m::focus_slot::tab_active, true, list_ctx ) == m::focus_slot::legacy );
    CHECK( m::focus_enabled( m::focus_slot::track, list_ctx ) );
    CHECK_FALSE( m::focus_enabled( m::focus_slot::track, completed_ctx ) );
    CHECK_FALSE( m::focus_enabled( m::focus_slot::track, empty_ctx ) );
    CHECK( m::cycle_focus( m::focus_slot::list, false, completed_ctx ) == m::focus_slot::legacy );
    CHECK( m::cycle_focus( m::focus_slot::legacy, false, completed_ctx ) ==
           m::focus_slot::tab_active );
    CHECK( m::cycle_focus( m::focus_slot::list, false, empty_ctx ) == m::focus_slot::legacy );

    // F1 layer toggles and its last row queues the shared legacy screen.
    m::set_open( true );
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    CHECK( m::keys_help_open() );
    m::activate_key_table_all_bindings();
    CHECK( m::all_bindings_pending() );
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::has_deferred_action() );
    m::reopen_key_table_after_all_bindings();
    CHECK_FALSE( m::all_bindings_pending() );
    CHECK( m::keys_help_open() );
    CHECK_FALSE( m::has_deferred_action() );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::is_open() );
}

TEST_CASE( "ui2 missions every catalog key has its specified effect", "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    const mission_fixture f = make_fixture();
    avatar &you = get_avatar();
    const auto reset_panel = [&]() {
        m::set_open( false );
        m::reset_session();
        you.set_active_mission( *f.deputy );
        m::set_open( true );
    };

    // Arrow navigation wraps both ways in ui2::list's viewport.
    reset_panel();
    REQUIRE( m::selected_mission_id() == f.black_box->get_id() );
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    REQUIRE( m::handle_key( SDLK_UP, false, false ) );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    REQUIRE( m::handle_key( SDLK_UP, false, false ) );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );

    // PageUp/PageDown move by one page through ui2::list's viewport.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_PAGEDOWN, false, false ) );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    REQUIRE( m::handle_key( SDLK_PAGEUP, false, false ) );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );

    // Home/End jump to the first and last visible rows.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_END, false, false ) );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );
    REQUIRE( m::handle_key( SDLK_HOME, false, false ) );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );

    // Tab / Shift+Tab walk the fixed seven-slot focus ring and wrap.
    reset_panel();
    CHECK( m::focused_slot() == m::focus_slot::list );
    const std::vector<m::focus_slot> forward = {
        m::focus_slot::track,
        m::focus_slot::legacy,
        m::focus_slot::tab_active,
        m::focus_slot::tab_completed,
        m::focus_slot::tab_failed,
        m::focus_slot::search,
        m::focus_slot::list,
    };
    for( const m::focus_slot expected : forward ) {
        REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
        CHECK( m::focused_slot() == expected );
    }
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) );
    CHECK( m::focused_slot() == m::focus_slot::search );
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) );
    CHECK( m::focused_slot() == m::focus_slot::tab_failed );

    // Completed/failed tabs skip the hidden track slot.
    reset_panel();
    m::set_tab( m::tab_kind::completed );
    REQUIRE( m::selected_mission_id() == f.flag->get_id() );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    CHECK( m::focused_slot() == m::focus_slot::legacy );

    // Enter/Space activate the focused tab button.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // track
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // legacy
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // tab_active
    REQUIRE( m::focused_slot() == m::focus_slot::tab_active );
    REQUIRE( m::handle_key( SDLK_RETURN, false, false ) );
    CHECK( m::current_tab() == m::tab_kind::active );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // tab_completed
    REQUIRE( m::focused_slot() == m::focus_slot::tab_completed );
    REQUIRE( m::handle_key( SDLK_RETURN, false, false ) );
    CHECK( m::current_tab() == m::tab_kind::completed );
    CHECK( m::selected_mission_id() == f.flag->get_id() );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // tab_failed
    REQUIRE( m::focused_slot() == m::focus_slot::tab_failed );
    REQUIRE( m::handle_key( SDLK_SPACE, false, false ) );
    CHECK( m::current_tab() == m::tab_kind::failed );
    CHECK( m::selected_mission_id() == f.photo->get_id() );
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) ); // tab_completed
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) ); // tab_active
    REQUIRE( m::focused_slot() == m::focus_slot::tab_active );
    REQUIRE( m::handle_key( SDLK_SPACE, false, false ) );
    CHECK( m::current_tab() == m::tab_kind::active );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );

    // Enter on the focused track button switches the tracked mission.
    reset_panel();
    CHECK( m::track_button_text() == "设为当前追踪" );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // track
    REQUIRE( m::focused_slot() == m::focus_slot::track );
    REQUIRE( m::handle_key( SDLK_RETURN, false, false ) );
    CHECK( you.get_active_mission() == f.black_box );
    CHECK( m::track_button_text() == "当前正在追踪" );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );

    // Enter/Space on the focused legacy button queue the deferred fallback.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // track
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // legacy
    REQUIRE( m::focused_slot() == m::focus_slot::legacy );
    CHECK_FALSE( m::has_deferred_action() );
    REQUIRE( m::handle_key( SDLK_RETURN, false, false ) );
    CHECK( m::has_deferred_action() );
    CHECK( m::is_open() );
    reset_panel();
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // track
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // legacy
    REQUIRE( m::handle_key( SDLK_SPACE, false, false ) );
    CHECK( m::has_deferred_action() );
    CHECK( m::is_open() );
    reset_panel();
    CHECK_FALSE( m::has_deferred_action() );

    // F1 toggles the table; Escape closes only the table layer.
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    CHECK( m::keys_help_open() );
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( m::keys_help_open() );
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::is_open() );

    // While the table layer is open only its catalog keys are handled.
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK_FALSE( m::handle_key( SDLK_TAB, false, false ) );
    CHECK_FALSE( m::handle_key( SDLK_RETURN, false, false ) );
    CHECK( m::handle_key( SDLK_F10, false, false ) );
    CHECK( m::keys_help_open() );
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( m::keys_help_open() );

    // F10 belongs to the overlay layer: consumed without changing panel state.
    reset_panel();
    CHECK( m::handle_key( SDLK_F10, false, false ) );
    CHECK( m::is_open() );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
    CHECK( m::focused_slot() == m::focus_slot::list );

    // A focused search field blocks list navigation keys.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) ); // list -> search
    REQUIRE( m::focused_slot() == m::focus_slot::search );
    CHECK_FALSE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK_FALSE( m::handle_key( SDLK_END, false, false ) );
    CHECK( m::selected_mission_id() == f.black_box->get_id() );
}

TEST_CASE( "ui2 missions escape unwinds F1, search then panel", "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    const mission_fixture f = make_fixture();
    avatar &you = get_avatar();
    you.set_active_mission( *f.deputy );
    m::set_open( true );

    REQUIRE( m::selected_mission_id() == f.black_box->get_id() );
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( m::selected_mission_id() == f.deputy->get_id() );
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) ); // list -> search
    REQUIRE( m::focused_slot() == m::focus_slot::search );

    // F1 opens while the search field is focused; Escape closes only F1.
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    REQUIRE( m::keys_help_open() );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::is_open() );
    CHECK( m::focused_slot() == m::focus_slot::search );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );

    // Second Escape exits search, keeping the panel and selection.
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( m::is_open() );
    CHECK( m::focused_slot() == m::focus_slot::list );
    CHECK( m::selected_mission_id() == f.deputy->get_id() );

    // Third Escape closes the panel.
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::is_open() );
}

TEST_CASE( "ui2 missions layout, key bar and F1 table fit both displays",
           "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    const mission_fixture f = make_fixture();
    avatar &you = get_avatar();
    you.set_active_mission( *f.deputy );
    missions_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    m::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        m::draw();
        ImGui::EndFrame();
    };
    ImGuiIO &io = ImGui::GetIO();

    for( const ImVec2 display : { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) } ) {
        INFO( "display " << display.x << "x" << display.y );
        io.DisplaySize = display;
        frame();
        frame();
        ImGuiWindow *panel = find_active_window( "任务追踪" );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.x >= 0.0f );
        CHECK( panel->Pos.y >= 0.0f );
        CHECK( panel->Pos.x + panel->Size.x <= display.x + 0.5f );
        CHECK( panel->Pos.y + panel->Size.y <= display.y + 0.5f );
        CHECK( panel->Size.x == Approx( 900.0f ) );
        CHECK( panel->Size.y == Approx( 560.0f ) );
        CHECK( panel->ContentSize.x <= panel->Size.x + 1.0f );
        CHECK( panel->ContentSize.y <= panel->Size.y + 1.0f );
        CHECK_FALSE( m::keybar_shown_text().empty() );
        CHECK( m::keybar_shown_text() == m::keybar_text( m::keybar_context_now() ) );
        CHECK( m::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );
        CHECK( m::keybar_shown_text().find( "输入搜索关键词…" ) == std::string::npos );
        CHECK( m::focus_ring_visible() );
    }

    // Search focus swaps the bar to the input hint and never shows both.
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    frame();
    frame();
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) ); // list -> search
    frame();
    frame();
    CHECK( m::focused_slot() == m::focus_slot::search );
    CHECK( m::focus_ring_visible() );
    CHECK( m::keybar_shown_text().find( "输入搜索关键词…" ) != std::string::npos );
    CHECK( m::keybar_shown_text().find( "↑ 上移" ) == std::string::npos );
    CHECK( m::keybar_shown_text().find( "↓ 下移" ) == std::string::npos );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // search -> list
    frame();
    frame();
    CHECK( m::focused_slot() == m::focus_slot::list );
    CHECK( m::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );
    CHECK( m::keybar_shown_text().find( "输入搜索关键词…" ) == std::string::npos );

    // Tracking through the focused button updates the drawn state next frame.
    CHECK( m::track_button_text() == "设为当前追踪" );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) ); // list -> track
    frame();
    frame();
    REQUIRE( m::focused_slot() == m::focus_slot::track );
    CHECK( m::focus_ring_visible() );
    REQUIRE( m::handle_key( SDLK_RETURN, false, false ) );
    frame();
    frame();
    CHECK( m::track_button_text() == "当前正在追踪" );
    CHECK( m::visible_row_texts() ==
           std::vector<std::string>{ "[追踪中] Retrieve Military Black Box", "Find Deputy Badge" } );

    // The F1 modal is sized and centred from the live display too.
    frame();
    frame();
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    ImGuiWindow *table = find_active_window( "键位表" );
    REQUIRE( table != nullptr );
    CHECK( table->Pos.x >= -0.5f );
    CHECK( table->Pos.y >= -0.5f );
    CHECK( table->Pos.x + table->Size.x <= 1366.0f + 0.5f );
    CHECK( table->Pos.y + table->Size.y <= 768.0f + 0.5f );
    CHECK( table->ContentSize.x <= table->Size.x + 1.0f );
    CHECK( table->ContentSize.y <= table->Size.y + 1.0f );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( m::keys_help_open() );
    CHECK( find_active_window( "键位表" ) == nullptr );
    CHECK( m::is_open() );

    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    frame();
    frame();
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    table = find_active_window( "键位表" );
    REQUIRE( table != nullptr );
    CHECK( table->Pos.x >= -0.5f );
    CHECK( table->Pos.y >= -0.5f );
    CHECK( table->Pos.x + table->Size.x <= 1920.0f + 0.5f );
    CHECK( table->Pos.y + table->Size.y <= 1080.0f + 0.5f );
    CHECK( table->ContentSize.x <= table->Size.x + 1.0f );
    CHECK( table->ContentSize.y <= table->Size.y + 1.0f );
}

TEST_CASE( "ui2 missions Esc layers preserve selection and scroll", "[ui][ui2_missions]" )
{
    missions_test_scope scope;
    avatar &you = get_avatar();
    std::vector<mission *> missions;
    missions.reserve( 30 );
    for( int i = 0; i < 30; ++i ) {
        mission *created =
            mission::reserve_new( mission_type_id( "MISSION_GET_DEPUTY_BADGE" ), character_id() );
        REQUIRE( created != nullptr );
        you.on_mission_assignment( *created );
        missions.push_back( created );
    }

    missions_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    m::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        m::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( m::selected_mission_id() == missions.front()->get_id() );

    REQUIRE( m::handle_key( SDLK_END, false, false ) );
    CHECK( m::selected_mission_id() == missions.back()->get_id() );
    frame();
    frame();
    frame();
    const int page_start = m::list_page_start();
    const float scrolled = m::list_scroll_y();
    CHECK( page_start > 0 );

    // Leaving search does not reset selection or the list page.
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) ); // list -> search
    REQUIRE( m::focused_slot() == m::focus_slot::search );
    frame();
    frame();
    CHECK( m::list_page_start() == page_start );
    CHECK( m::list_scroll_y() == Approx( scrolled ) );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) ); // exit search
    CHECK( m::is_open() );
    CHECK( m::focused_slot() == m::focus_slot::list );
    frame();
    frame();
    CHECK( m::selected_mission_id() == missions.back()->get_id() );
    CHECK( m::list_page_start() == page_start );
    CHECK( m::list_scroll_y() == Approx( scrolled ) );

    // Opening and closing F1 keeps selection and the list page untouched.
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    CHECK( m::list_page_start() == page_start );
    CHECK( m::list_scroll_y() == Approx( scrolled ) );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::is_open() );
    frame();
    frame();
    CHECK( m::selected_mission_id() == missions.back()->get_id() );
    CHECK( m::list_page_start() == page_start );
    CHECK( m::list_scroll_y() == Approx( scrolled ) );

    // The final Escape closes the panel.
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::is_open() );
}

#endif // TILES
