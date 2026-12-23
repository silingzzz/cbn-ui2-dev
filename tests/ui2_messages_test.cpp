#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_messages.h"
#include "cata_imgui_ui2_shell.h"
#include "catch/catch.hpp"
#include "options_helpers.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace
{

namespace m = ui2::messages;

auto fixture_rows() -> std::vector<m::message_row>
{
    return {
        { "08:00", "旧的 无线电 记录" },
        { "08:01", "旧版消息界面 提示" },
        { "08:02", "You hear a noise." },
        { "08:03", "找到 一瓶水" },
        { "08:04", "最新的一条消息" },
    };
}

auto many_rows() -> std::vector<m::message_row>
{
    std::vector<m::message_row> rows;
    rows.reserve( 8 );
    for( int i = 0; i < 8; ++i ) {
        rows.push_back( { "08:0" + std::to_string( i ), "消息 " + std::to_string( i ) } );
    }
    return rows;
}

struct messages_test_scope {
    messages_test_scope() {
        ui2::shell::close_all();
        ui2::shell::reset_session();
        m::set_open( false );
        m::reset_session();
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
    }

    ~messages_test_scope() {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        m::set_open( false );
        m::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
    }

    messages_test_scope( const messages_test_scope & ) = delete;
    auto operator=( const messages_test_scope & ) -> messages_test_scope & = delete;
};

/// Throwaway ImGui context for tests that draw the real panel. There is no
/// renderer backend here, so the font atlas is built by hand before NewFrame.
struct messages_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    messages_imgui_test_context() {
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

    ~messages_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    messages_imgui_test_context( const messages_imgui_test_context & ) = delete;
    auto operator=( const messages_imgui_test_context & ) -> messages_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

auto has_window_named( const char *needle ) -> bool
{
    if( ImGui::GetCurrentContext() == nullptr ) {
        return false;
    }
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window != nullptr && window->Active &&
            std::string( window->Name ).find( needle ) != std::string::npos ) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE( "ui2 messages filters by timestamp or text with newest first",
           "[ui][ui2_messages]" )
{
    const std::vector<m::message_row> rows = fixture_rows();
    // Display order is newest first; values are source row indices.
    CHECK( m::visible_indices( rows, "" ) == std::vector<int>{ 4, 3, 2, 1, 0 } );
    CHECK( m::visible_indices( rows, "无线电" ) == std::vector<int>{ 0 } );
    CHECK( m::visible_indices( rows, "消息界面" ) == std::vector<int>{ 1 } );
    CHECK( m::visible_indices( rows, "NOISE" ) == std::vector<int>{ 2 } );
    CHECK( m::visible_indices( rows, "08:0" ) == std::vector<int>{ 4, 3, 2, 1, 0 } );
    CHECK( m::visible_indices( rows, "08:03" ) == std::vector<int>{ 3 } );
    CHECK( m::visible_indices( rows, "不存在" ).empty() );
}

TEST_CASE( "ui2 messages selection drives detail and keeps newest first",
           "[ui][ui2_messages]" )
{
    messages_test_scope scope;
    const std::vector<m::message_row> rows = fixture_rows();
    m::set_rows_for_test( rows );
    m::set_open( true );

    REQUIRE( m::selected_source_index() == 4 );
    m::message_row selected = m::selected_message();
    CHECK( selected.timestamp == "08:04" );
    CHECK( selected.text == "最新的一条消息" );
    CHECK( m::counts_text() == "显示 5 / 5 条" );

    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( m::selected_source_index() == 3 );
    selected = m::selected_message();
    CHECK( selected.timestamp == "08:03" );
    CHECK( selected.text == "找到 一瓶水" );

    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( m::selected_source_index() == 2 );
    selected = m::selected_message();
    CHECK( selected.timestamp == "08:02" );
    CHECK( selected.text == "You hear a noise." );

    REQUIRE( m::handle_key( SDLK_UP, false, false ) );
    REQUIRE( m::selected_source_index() == 3 );
    CHECK( m::selected_message().timestamp == "08:03" );

    REQUIRE( m::handle_key( SDLK_END, false, false ) );
    REQUIRE( m::selected_source_index() == 0 );
    selected = m::selected_message();
    CHECK( selected.timestamp == "08:00" );
    CHECK( selected.text == "旧的 无线电 记录" );

    REQUIRE( m::handle_key( SDLK_HOME, false, false ) );
    REQUIRE( m::selected_source_index() == 4 );
    CHECK( m::selected_message().text == "最新的一条消息" );
}

TEST_CASE( "ui2 messages key bar swaps between search hint and list keys",
           "[ui][ui2_messages]" )
{
    const m::keybar_context search_context{
        .has_rows = true,
        .search_focused = true,
        .focus = m::focus_slot::search,
    };
    const std::string search_text = m::keybar_text( search_context );
    CHECK( search_text.find( "输入搜索关键词…" ) != std::string::npos );
    CHECK( search_text.find( "↑ 上移" ) == std::string::npos );
    CHECK( search_text.find( "↓ 下移" ) == std::string::npos );
    CHECK( search_text.find( "F1 键位表" ) != std::string::npos );

    const m::keybar_context list_context{
        .has_rows = true,
        .search_focused = false,
        .focus = m::focus_slot::list,
    };
    const std::string list_text = m::keybar_text( list_context );
    CHECK( list_text.find( "↑ 上移" ) != std::string::npos );
    CHECK( list_text.find( "↓ 下移" ) != std::string::npos );
    CHECK( list_text.find( "PgUp 上页" ) != std::string::npos );
    CHECK( list_text.find( "PgDn 下页" ) != std::string::npos );
    CHECK( list_text.find( "Home 首项" ) != std::string::npos );
    CHECK( list_text.find( "End 末项" ) != std::string::npos );
    CHECK( list_text.find( "输入搜索关键词…" ) == std::string::npos );

    // The real frame path renders the same context-dependent line, and focus
    // cycling swaps the two contexts without ever showing both.
    messages_test_scope scope;
    messages_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    m::set_rows_for_test( fixture_rows() );
    m::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        m::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( m::focused_slot() == m::focus_slot::list );
    CHECK( m::focus_ring_visible() );
    const std::string list_frame = m::keybar_shown_text();
    CHECK( list_frame == m::keybar_text( m::keybar_context_now() ) );
    CHECK( list_frame.find( "↑ 上移" ) != std::string::npos );
    CHECK( list_frame.find( "输入搜索关键词…" ) == std::string::npos );

    // Backwards from list lands on search; the bar becomes the input hint.
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) );
    frame();
    frame();
    REQUIRE( m::focused_slot() == m::focus_slot::search );
    CHECK( m::focus_ring_visible() );
    const std::string search_frame = m::keybar_shown_text();
    CHECK( search_frame.find( "输入搜索关键词…" ) != std::string::npos );
    CHECK( search_frame.find( "↑ 上移" ) == std::string::npos );
    CHECK( search_frame.find( "↓ 下移" ) == std::string::npos );

    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    frame();
    frame();
    REQUIRE( m::focused_slot() == m::focus_slot::list );
    CHECK( m::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );
    CHECK( m::keybar_shown_text().find( "输入搜索关键词…" ) == std::string::npos );
}

TEST_CASE( "ui2 messages F1 table renders the panel key catalog",
           "[ui][ui2_messages]" )
{
    const std::vector<m::key_entry> catalog = m::key_catalog();
    const std::vector<m::key_entry> table = m::key_table_entries();
    CHECK( table == catalog );
    REQUIRE_FALSE( catalog.empty() );

    std::vector<m::key_id> ids;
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
    CHECK( m::key_table_all_bindings() == footer );
    CHECK( std::ranges::count( catalog, m::key_id::all_bindings, &m::key_entry::id ) == 1 );

    // Every catalog row except the table-only footer maps through the same
    // predicate and key map; the footer is never advertised or dispatched.
    for( const m::key_entry &entry : catalog ) {
        m::keybar_context context;
        context.has_rows = true;
        context.focus = entry.id == m::key_id::activate_focus ?
                        m::focus_slot::clear : m::focus_slot::list;
        if( entry.id == m::key_id::all_bindings ) {
            CHECK( entry.sdl_key == 0 );
            CHECK_FALSE( m::key_handles( entry.id, context ) );
            CHECK( m::key_dispatch_effect( entry.id, context ) == m::key_effect::none );
            const std::vector<m::key_entry> bar = m::keybar_entries( context );
            CHECK( std::ranges::find( bar, entry.id, &m::key_entry::id ) == bar.end() );
            continue;
        }
        INFO( "key " << entry.label );
        CHECK( entry.sdl_key != 0 );
        CHECK( m::key_handles( entry.id, context ) );
        const std::optional<m::key_id> mapped =
            m::key_for_key( entry.sdl_key, false, context );
        REQUIRE( mapped.has_value() );
        CHECK( *mapped == entry.id );
        CHECK( m::key_dispatch_effect( entry.id, context ) != m::key_effect::none );
    }

    // The F1 layer toggles, and its last row uses the shared global-bindings
    // request and reopens the table on return so Escape unwinds one layer.
    messages_test_scope scope;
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
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::is_open() );
}

TEST_CASE( "ui2 messages every catalog key has its specified effect",
           "[ui][ui2_messages]" )
{
    messages_test_scope scope;
    const std::vector<m::message_row> rows = many_rows();
    const auto reset_panel = [&rows]() {
        m::set_open( false );
        m::reset_session();
        m::set_rows_for_test( rows );
        m::set_open( true );
    };

    // Navigation moves the selected display row in ui2::list's viewport.
    reset_panel();
    REQUIRE( m::selected_source_index() == 7 );
    REQUIRE( m::handle_key( SDLK_DOWN, false, false ) );
    CHECK( m::selected_source_index() == 6 );
    reset_panel();
    REQUIRE( m::handle_key( SDLK_UP, false, false ) );
    CHECK( m::selected_source_index() == 0 );
    reset_panel();
    REQUIRE( m::handle_key( SDLK_PAGEDOWN, false, false ) );
    CHECK( m::selected_source_index() == 6 );
    reset_panel();
    REQUIRE( m::handle_key( SDLK_PAGEUP, false, false ) );
    CHECK( m::selected_source_index() == 0 );
    reset_panel();
    REQUIRE( m::handle_key( SDLK_END, false, false ) );
    CHECK( m::selected_source_index() == 0 );
    reset_panel();
    REQUIRE( m::handle_key( SDLK_HOME, false, false ) );
    CHECK( m::selected_source_index() == 7 );

    // Tab and Shift+Tab cycle the fixed focus ring order and wrap around.
    reset_panel();
    REQUIRE( m::focused_slot() == m::focus_slot::list );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    CHECK( m::focused_slot() == m::focus_slot::legacy );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    CHECK( m::focused_slot() == m::focus_slot::clear );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    CHECK( m::focused_slot() == m::focus_slot::search );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    CHECK( m::focused_slot() == m::focus_slot::list );
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) );
    CHECK( m::focused_slot() == m::focus_slot::search );

    // Activate focused controls: Enter on the legacy button queues it, Space on
    // clear opens the confirmation layer.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( m::focused_slot() == m::focus_slot::legacy );
    REQUIRE( m::handle_key( SDLK_RETURN, false, false ) );
    CHECK( m::has_deferred_action() );
    reset_panel();
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( m::focused_slot() == m::focus_slot::clear );
    REQUIRE( m::handle_key( SDLK_SPACE, false, false ) );
    CHECK( m::confirm_clear_open() );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::confirm_clear_open() );
    CHECK( m::is_open() );

    // F1 opens/closes its table; Escape closes only the table.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    CHECK( m::keys_help_open() );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::is_open() );

    // F10 belongs to the overlay layer: the panel maps and consumes it without
    // changing its own state.
    reset_panel();
    CHECK( m::key_for_key( SDLK_F10, false, m::keybar_context_now() ) ==
           m::key_id::hide_overlay );
    CHECK( m::key_dispatch_effect( m::key_id::hide_overlay, m::keybar_context_now() ) ==
           m::key_effect::overlay );
    REQUIRE( m::handle_key( SDLK_F10, false, false ) );
    CHECK( m::is_open() );

    // Escape closes the panel when no sub-layer or search field owns it.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::is_open() );

    // A focused search field consumes the first Escape only: the panel stays,
    // selection and scroll are untouched, and a second Escape closes it.
    reset_panel();
    REQUIRE( m::handle_key( SDLK_TAB, true, false ) );
    REQUIRE( m::focused_slot() == m::focus_slot::search );
    CHECK_FALSE( m::handle_key( SDLK_DOWN, false, false ) );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( m::is_open() );
    CHECK( m::focused_slot() == m::focus_slot::list );
    CHECK( m::selected_source_index() == 7 );
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::is_open() );
}

TEST_CASE( "ui2 messages clear confirmation escape only cancels",
           "[ui][ui2_messages]" )
{
    messages_test_scope scope;
    messages_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );

    const std::vector<m::message_row> rows = fixture_rows();
    m::set_rows_for_test( rows );
    m::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        m::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( m::selected_source_index() == 4 );
    REQUIRE( m::counts_text() == "显示 5 / 5 条" );

    // Reach the clear button through the focus ring and activate it.
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( m::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( m::focused_slot() == m::focus_slot::clear );
    REQUIRE( m::handle_key( SDLK_SPACE, false, false ) );
    REQUIRE( m::confirm_clear_open() );
    frame();
    frame();
    CHECK( has_window_named( "确认清空" ) );

    // Escape cancels only the confirmation; the row count, selection and
    // deferred queue stay exactly as they were.
    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( m::confirm_clear_open() );
    frame();
    frame();
    CHECK_FALSE( has_window_named( "确认清空" ) );
    CHECK( m::is_open() );
    CHECK_FALSE( m::has_deferred_action() );
    CHECK( m::counts_text() == "显示 5 / 5 条" );
    CHECK( m::selected_source_index() == 4 );
    CHECK( m::selected_message().timestamp == "08:04" );
    CHECK( m::selected_message().text == "最新的一条消息" );
}

TEST_CASE( "ui2 messages confirm clear shows zero counts and empty state",
           "[ui][ui2_messages]" )
{
    messages_test_scope scope;
    m::set_rows_for_test( fixture_rows() );
    m::set_open( true );
    REQUIRE( m::counts_text() == "显示 5 / 5 条" );

    m::request_clear_confirm();
    REQUIRE( m::confirm_clear_open() );
    REQUIRE( m::accept_clear_confirm() );
    CHECK_FALSE( m::confirm_clear_open() );
    CHECK( m::is_open() );
    CHECK( m::has_deferred_action() );
    CHECK( m::counts_text() == "显示 0 / 0 条" );
    CHECK( m::empty_state_text() == "（没有匹配的消息）" );
    CHECK( m::selected_source_index() == -1 );
    CHECK( m::selected_message().timestamp.empty() );
    CHECK( m::selected_message().text.empty() );

    REQUIRE( m::take_deferred_action() );
    CHECK_FALSE( m::has_deferred_action() );
    CHECK( m::counts_text() == "显示 0 / 0 条" );
    CHECK( m::empty_state_text() == "（没有匹配的消息）" );
}

TEST_CASE( "ui2 messages layout and F1 table fit both reference displays",
           "[ui][ui2_messages]" )
{
    const m::panel_size full = m::preferred_panel_size( 1920.0f, 1080.0f, 1.0f );
    CHECK( full.width == Approx( 700.0f ) );
    CHECK( full.height == Approx( 560.0f ) );

    const m::panel_size small = m::preferred_panel_size( 1366.0f, 768.0f, 1.0f );
    CHECK( small.width == Approx( 700.0f ) );
    CHECK( small.height == Approx( 560.0f ) );
    CHECK( small.width <= 1366.0f - 2.0f * 12.0f );
    CHECK( small.height <= 768.0f - 2.0f * 12.0f );

    const m::panel_size scaled = m::preferred_panel_size( 1366.0f, 768.0f, 1.5f );
    CHECK( scaled.width == Approx( 1050.0f ) );
    CHECK( scaled.height == Approx( 744.0f ) );
    CHECK( scaled.width <= 1366.0f - 2.0f * 12.0f );
    CHECK( scaled.height <= 768.0f - 2.0f * 12.0f );

    messages_test_scope scope;
    messages_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    m::set_rows_for_test( fixture_rows() );
    m::set_open( true );
    const auto frame = []() {
        ImGui::NewFrame();
        m::draw();
        ImGui::EndFrame();
    };

    for( const ImVec2 display : { ImVec2( 1366.0f, 768.0f ), ImVec2( 1920.0f, 1080.0f ) } ) {
        INFO( "display " << display.x << "x" << display.y );
        io.DisplaySize = display;
        frame();
        frame();
        ImGuiWindow *panel = ImGui::FindWindowByName( "消息记录" );
        REQUIRE( panel != nullptr );
        CHECK( panel->Pos.x >= 0.0f );
        CHECK( panel->Pos.y >= 0.0f );
        CHECK( panel->Pos.x + panel->Size.x <= display.x + 0.5f );
        CHECK( panel->Pos.y + panel->Size.y <= display.y + 0.5f );
        CHECK_FALSE( m::keybar_shown_text().empty() );
    }

    // The F1 modal is re-sized and centred from the live display too.
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    frame();
    frame();
    REQUIRE( m::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    ImGuiWindow *table = nullptr;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( window != nullptr && window->Active &&
            std::string( window->Name ).find( "键位表" ) != std::string::npos ) {
            table = window;
            break;
        }
    }
    REQUIRE( table != nullptr );
    CHECK( table->Pos.x >= -0.5f );
    CHECK( table->Pos.y >= -0.5f );
    CHECK( table->Pos.x + table->Size.x <= 1366.0f + 0.5f );
    CHECK( table->Pos.y + table->Size.y <= 768.0f + 0.5f );

    REQUIRE( m::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK_FALSE( m::keys_help_open() );
    CHECK( m::is_open() );
}

#endif // TILES
