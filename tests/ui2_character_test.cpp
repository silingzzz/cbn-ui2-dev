#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "avatar.h"
#include "bionics.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_character.h"
#include "cata_imgui_ui2_shell.h"
#include "catch/catch.hpp"
#include "effect.h"
#include "input.h"
#include "mutation.h"
#include "options_helpers.h"
#include "perk.h"
#include "pimpl.h"
#include "skill.h"
#include "state_helpers.h"
#include "units.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace
{

namespace ch = ui2::character;

struct character_test_scope {
    character_test_scope() {
        clear_all_state();
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ui2::shell::close_all();
        ui2::shell::reset_session();
        ch::reset_session();
    }

    ~character_test_scope() {
        ui2::all_bindings::abandon_request();
        ui2::all_bindings::take_reopen_request();
        ch::set_open( false );
        ch::reset_session();
        ui2::shell::close_all();
        ui2::shell::reset_session();
        clear_all_state();
    }

    character_test_scope( const character_test_scope & ) = delete;
    auto operator=( const character_test_scope & ) -> character_test_scope & = delete;
};

/// Throwaway ImGui context for tests that draw the real panel. There is no
/// renderer backend here, so the font atlas is built by hand before NewFrame.
struct character_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    explicit character_imgui_test_context( ImVec2 display = ImVec2( 1920.0f, 1080.0f ) ) {
        if( context == nullptr ) {
            return;
        }
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = display;
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        int atlas_width = 0;
        int atlas_height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &atlas_width, &atlas_height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~character_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    character_imgui_test_context( const character_imgui_test_context & ) = delete;
    auto operator=( const character_imgui_test_context & ) -> character_imgui_test_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

auto row_keys( const std::vector<ch::row_info> &rows ) -> std::vector<std::string>
{
    std::vector<std::string> keys;
    keys.reserve( rows.size() );
    for( const ch::row_info &row : rows ) {
        keys.push_back( row.key );
    }
    return keys;
}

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

auto find_window_named( const char *needle ) -> ImGuiWindow *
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

auto install_fixture_bionics() -> std::vector<bionic_id>
{
    avatar &you = get_avatar();
    you.my_bionics->clear();
    you.set_power_level( 0_kJ );
    you.set_max_power_level( 0_kJ );
    const std::vector<bionic_id> ids = {
        bionic_id( "bio_flashlight" ),
        bionic_id( "bio_tools" ),
        bionic_id( "bio_night_vision" ),
        bionic_id( "bio_climate" ),
        bionic_id( "bio_ads" ),
        bionic_id( "bio_blindfold" ),
        bionic_id( "bio_power_storage" ),
    };
    for( const bionic_id &id : ids ) {
        REQUIRE( id.is_valid() );
        you.add_bionic( id );
    }
    you.set_power_level( you.get_max_power_level() );
    return ids;
}

auto reset_character_panel( ch::tab_kind tab ) -> void
{
    ch::set_open( false );
    ch::reset_session();
    ch::set_tab( tab );
    ch::set_open( true );
}

auto clear_character_traits_and_perks() -> void
{
    avatar &you = get_avatar();
    for( const perk_id &pk : you.get_perks() ) {
        you.remove_perk( pk );
    }
    for( const trait_id &tr : you.get_mutations( true ) ) {
        if( you.has_trait( tr ) ) {
            you.unset_mutation( tr );
        }
    }
}

auto find_activated_mutation() -> trait_id
{
    for( const mutation_branch &mb : mutation_branch::get_all() ) {
        if( mb.activated && !mb.starts_active && mb.cost == 0 ) {
            return mb.id;
        }
    }
    for( const mutation_branch &mb : mutation_branch::get_all() ) {
        if( mb.activated ) {
            return mb.id;
        }
    }
    return trait_id::NULL_ID();
}

} // namespace

TEST_CASE( "ui2 character each list tab shows filtered rows in order",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;

    // Skills: all 28 base skills, filter over display name in sorted order.
    ch::set_filter( "fab" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::skills ) ) ==
           std::vector<std::string>{ "fabrication" } );
    ch::set_filter( "COOK" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::skills ) ) ==
           std::vector<std::string>{ "cooking" } );
    ch::set_filter( "no-such-skill" );
    CHECK( ch::visible_rows( ch::tab_kind::skills ).empty() );

    // Traits + perks share one list: perks first, then mutations, each by name.
    clear_character_traits_and_perks();
    avatar &you = get_avatar();
    you.add_perk( perk_id( "PROF_DICEMASTER" ) );
    you.set_mutation( trait_id( "PROF_SWAT" ) );
    you.set_mutation( trait_id( "PROF_FED" ) );
    ch::set_filter( "" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::traits ) ) ==
           std::vector<std::string>{ "perk:PROF_DICEMASTER", "trait:PROF_SWAT", "trait:PROF_FED" } );
    ch::set_filter( "swat" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::traits ) ) ==
           std::vector<std::string>{ "trait:PROF_SWAT" } );
    ch::set_filter( "marshal" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::traits ) ) ==
           std::vector<std::string>{ "trait:PROF_FED" } );
    ch::set_filter( "dungeon" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::traits ) ) ==
           std::vector<std::string>{ "perk:PROF_DICEMASTER" } );

    // Bionics keep installation order and filter by translated display name.
    you.my_bionics->clear();
    you.set_power_level( 0_kJ );
    you.set_max_power_level( 0_kJ );
    you.add_bionic( bionic_id( "bio_power_storage" ) );
    you.add_bionic( bionic_id( "bio_flashlight" ) );
    you.add_bionic( bionic_id( "bio_tools" ) );
    ch::set_filter( "" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::bionics ) ) ==
           std::vector<std::string>{ "bio_power_storage", "bio_flashlight", "bio_tools" } );
    ch::set_filter( "flash" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::bionics ) ) ==
           std::vector<std::string>{ "bio_flashlight" } );
    ch::set_filter( "tool" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::bionics ) ) ==
           std::vector<std::string>{ "bio_tools" } );

    // Effects filter by their displayed name.
    you.add_effect( efftype_id( "blind" ), 1_hours );
    you.add_effect( efftype_id( "nausea" ), 1_hours );
    you.add_effect( efftype_id( "drunk" ), 1_hours );
    ch::set_filter( "blin" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::effects ) ) ==
           std::vector<std::string>{ "effect:blind" } );
    ch::set_filter( "nau" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::effects ) ) ==
           std::vector<std::string>{ "effect:nausea" } );
    ch::set_filter( "tipsy" );
    CHECK( row_keys( ch::visible_rows( ch::tab_kind::effects ) ) ==
           std::vector<std::string>{ "effect:drunk" } );
    ch::set_filter( "no-such-effect" );
    CHECK( ch::visible_rows( ch::tab_kind::effects ).empty() );
}

TEST_CASE( "ui2 character arrow navigation never toggles bionic switches",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;
    const std::vector<bionic_id> installed = install_fixture_bionics();
    REQUIRE( ch::visible_rows( ch::tab_kind::bionics ).size() == installed.size() );

    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::selected_row_index() == 0 );

    std::vector<bool> before;
    before.reserve( installed.size() );
    for( const bionic_id &id : installed ) {
        before.push_back( ch::bionic_enabled( id ) );
    }

    for( int step = 1; step <= 5; ++step ) {
        REQUIRE( ch::handle_key( SDLK_DOWN, false, false ) );
        CHECK( ch::selected_row_index() == step );
        REQUIRE( ch::selected_row().has_value() );
        CHECK( ch::selected_row()->key == installed[static_cast<size_t>( step )].str() );
        for( size_t i = 0; i < installed.size(); ++i ) {
            INFO( "step " << step << " bionic " << installed[i].str() );
            CHECK( ch::bionic_enabled( installed[i] ) == before[i] );
        }
    }

    // The sixth row is the toggled blindfold; the seventh is the passive
    // power storage which exposes no switch widget.
    const std::vector<ch::row_info> bionic_rows = ch::visible_rows( ch::tab_kind::bionics );
    REQUIRE( bionic_rows.size() == installed.size() );
    CHECK_FALSE( bionic_rows.back().switchable );
    CHECK( bionic_rows.back().key == "bio_power_storage" );
    REQUIRE( ch::selected_row().has_value() );
    REQUIRE( ch::selected_row()->switchable );
    const std::string selected_before = ch::selected_row_key();
    const int index_before = ch::selected_row_index();
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::row_switch );

    const bool enabled_before = ch::bionic_enabled( bionic_id( selected_before ) );
    REQUIRE( ch::handle_key( SDLK_SPACE, false, false ) );
    // Activation is deferred outside the ImGui frame; the switch state only
    // changes when handle_action drains the deferred action.
    CHECK( ch::bionic_enabled( bionic_id( selected_before ) ) == enabled_before );
    CHECK( ch::has_deferred_action() );
    CHECK( ch::selected_row_key() == selected_before );
    CHECK( ch::selected_row_index() == index_before );
    CHECK( ch::focused_slot() == ch::focus_slot::row_switch );
    REQUIRE( ch::take_deferred_action() );
    CHECK( ch::bionic_enabled( bionic_id( selected_before ) ) == !enabled_before );
    CHECK_FALSE( ch::has_deferred_action() );
    CHECK( ch::selected_row_key() == selected_before );
    CHECK( ch::selected_row_index() == index_before );

    REQUIRE( ch::handle_key( SDLK_RETURN, false, false ) );
    CHECK( ch::bionic_enabled( bionic_id( selected_before ) ) == !enabled_before );
    CHECK( ch::has_deferred_action() );
    REQUIRE( ch::take_deferred_action() );
    CHECK( ch::bionic_enabled( bionic_id( selected_before ) ) == enabled_before );
    CHECK( ch::selected_row_key() == selected_before );
    CHECK( ch::selected_row_index() == index_before );

    // A passive row has no row switch, so Tab skips that focus slot.
    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::handle_key( SDLK_END, false, false ) );
    REQUIRE( ch::selected_row().has_value() );
    CHECK_FALSE( ch::selected_row()->switchable );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::legacy );
}

TEST_CASE( "ui2 character direct keys open the requested tab",
           "[ui][character][ui2_character]" )
{
    // The game's @/p/[ actions each request their tab, then handle_action opens
    // the panel standalone exactly like this production path.
    input_context ctxt( "DEFAULTMODE" );
    ctxt.register_action( "player_data" );
    ctxt.register_action( "bionics" );
    ctxt.register_action( "mutations" );
    CHECK( ctxt.input_to_action( input_event( '@', input_event_t::keyboard ) ) ==
           "player_data" );
    CHECK( ctxt.input_to_action( input_event( 'p', input_event_t::keyboard ) ) == "bionics" );
    CHECK( ctxt.input_to_action( input_event( '[', input_event_t::keyboard ) ) == "mutations" );

    character_test_scope scope;
    ui2::character::set_tab( ch::tab_kind::bionics );
    ui2::shell::open_standalone( ui2::shell::panel::character );
    CHECK( ch::is_open() );
    CHECK( ch::current_tab() == ch::tab_kind::bionics );
    ui2::reset_session();
    ui2::character::set_tab( ch::tab_kind::traits );
    ui2::shell::open_standalone( ui2::shell::panel::character );
    CHECK( ch::current_tab() == ch::tab_kind::traits );
    ui2::reset_session();
    ui2::character::set_tab( ch::tab_kind::stats );
    ui2::shell::open_standalone( ui2::shell::panel::character );
    CHECK( ch::current_tab() == ch::tab_kind::stats );
    ui2::reset_session();
}

TEST_CASE( "ui2 character filter focus swaps the keybar and letters never toggle",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;
    const std::vector<bionic_id> installed = install_fixture_bionics();
    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::selected_row_index() == 0 );
    REQUIRE( ch::selected_row().has_value() );
    REQUIRE( ch::selected_row()->switchable );

    character_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    const auto frame = []() {
        ImGui::NewFrame();
        ch::draw();
        ImGui::EndFrame();
    };

    frame();
    frame();
    CHECK( ch::focused_slot() == ch::focus_slot::list );
    CHECK( ch::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );

    // From list, Shift+Tab lands on the filter box and the bar becomes a hint.
    REQUIRE( ch::handle_key( SDLK_TAB, true, false ) );
    frame();
    frame();
    REQUIRE( ch::focused_slot() == ch::focus_slot::filter );
    CHECK( ch::focus_ring_visible() );
    CHECK( ch::keybar_shown_text().find( "输入过滤关键词…" ) != std::string::npos );
    CHECK( ch::keybar_shown_text().find( "↑ 上移" ) == std::string::npos );
    CHECK( ch::keybar_shown_text().find( "↓ 下移" ) == std::string::npos );

    std::vector<bool> before;
    for( const bionic_id &id : installed ) {
        before.push_back( ch::bionic_enabled( id ) );
    }
    const int selected_before = ch::selected_row_index();
    const std::string key_before = ch::selected_row_key();
    for( const char letter : { 'e', 'w', 't', 'c', 'd' } ) {
        INFO( "letter " << letter );
        CHECK_FALSE( ch::handle_key( static_cast<int>( letter ), false, false ) );
        for( size_t i = 0; i < installed.size(); ++i ) {
            CHECK( ch::bionic_enabled( installed[i] ) == before[i] );
        }
    }
    CHECK( ch::selected_row_index() == selected_before );
    CHECK( ch::selected_row_key() == key_before );
    CHECK( ch::filter_text().empty() );

    // Escape leaves the filter box first without closing the panel or losing
    // selection and scroll.
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( ch::is_open() );
    CHECK( ch::focused_slot() == ch::focus_slot::list );
    CHECK( ch::selected_row_index() == selected_before );
    CHECK( ch::selected_row_key() == key_before );
    frame();
    frame();
    CHECK( ch::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( ch::is_open() );
}

TEST_CASE( "ui2 character F1 table shares the key catalog and every key works",
           "[ui][character][ui2_character]" )
{
    const std::vector<ch::key_entry> catalog = ch::key_catalog();
    const std::vector<ch::key_entry> table = ch::key_table_entries();
    CHECK( table == catalog );
    REQUIRE_FALSE( catalog.empty() );
    const ch::key_entry &footer = catalog.back();
    CHECK( footer.id == ch::key_id::all_bindings );
    CHECK( footer.action == "全部键位…" );
    CHECK( footer.action == ui2::all_bindings::action_text() );
    CHECK( footer.hint == ui2::all_bindings::hint_text() );
    CHECK( footer.sdl_key == 0 );
    CHECK( ch::key_table_all_bindings() == footer );
    CHECK( std::ranges::count( catalog, ch::key_id::all_bindings, &ch::key_entry::id ) == 1 );

    CHECK( ch::focus_order() == std::vector<ch::focus_slot>{
        ch::focus_slot::top, ch::focus_slot::filter, ch::focus_slot::list,
        ch::focus_slot::row_switch, ch::focus_slot::legacy,
    } );

    for( const ch::key_entry &entry : catalog ) {
        ch::keybar_context context;
        context.has_list = true;
        context.has_rows = true;
        context.selected_switchable = true;
        context.focus = ch::focus_slot::list;
        if( entry.id == ch::key_id::activate_focus ) {
            context.focus = ch::focus_slot::row_switch;
        }
        if( entry.id == ch::key_id::tab_prev || entry.id == ch::key_id::tab_next ) {
            context.focus = ch::focus_slot::top;
        }
        if( entry.id == ch::key_id::all_bindings ) {
            CHECK( entry.sdl_key == 0 );
            CHECK_FALSE( ch::key_handles( entry.id, context ) );
            CHECK( ch::key_dispatch_effect( entry.id, context ) == ch::key_effect::none );
            const std::vector<ch::key_entry> bar = ch::keybar_entries( context );
            CHECK( std::ranges::find( bar, entry.id, &ch::key_entry::id ) == bar.end() );
            continue;
        }
        INFO( "key " << entry.label );
        CHECK( entry.sdl_key != 0 );
        CHECK( ch::key_handles( entry.id, context ) );
        const std::optional<ch::key_id> mapped = ch::key_for_key( entry.sdl_key, false, context );
        REQUIRE( mapped.has_value() );
        CHECK( *mapped == entry.id );
        CHECK( ch::key_dispatch_effect( entry.id, context ) != ch::key_effect::none );
    }

    character_test_scope scope;
    const std::vector<bionic_id> installed = install_fixture_bionics();
    REQUIRE( ch::visible_rows( ch::tab_kind::bionics ).size() == installed.size() );

    // Navigation keys move the selected row and wrap at the edges.
    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::selected_row_index() == 0 );
    REQUIRE( ch::handle_key( SDLK_DOWN, false, false ) );
    CHECK( ch::selected_row_index() == 1 );
    REQUIRE( ch::handle_key( SDLK_UP, false, false ) );
    CHECK( ch::selected_row_index() == 0 );
    REQUIRE( ch::handle_key( SDLK_UP, false, false ) );
    CHECK( ch::selected_row_index() == static_cast<int>( installed.size() ) - 1 );
    REQUIRE( ch::handle_key( SDLK_HOME, false, false ) );
    CHECK( ch::selected_row_index() == 0 );
    REQUIRE( ch::handle_key( SDLK_PAGEDOWN, false, false ) );
    CHECK( ch::selected_row_index() == 1 );
    REQUIRE( ch::handle_key( SDLK_PAGEUP, false, false ) );
    CHECK( ch::selected_row_index() == 0 );
    REQUIRE( ch::handle_key( SDLK_END, false, false ) );
    CHECK( ch::selected_row_index() == static_cast<int>( installed.size() ) - 1 );

    // Tab/Shift+Tab walk the explicit focus table and wrap around.
    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::focused_slot() == ch::focus_slot::list );
    REQUIRE( ch::selected_row().has_value() );
    REQUIRE( ch::selected_row()->switchable );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::row_switch );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::legacy );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::top );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::filter );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::list );
    REQUIRE( ch::handle_key( SDLK_TAB, true, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::filter );

    // Activate on the row switch queues the bionic toggle outside the frame
    // and keeps the row selected.
    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( ch::focused_slot() == ch::focus_slot::row_switch );
    const std::string row_key = ch::selected_row_key();
    const bool row_before = ch::bionic_enabled( bionic_id( row_key ) );
    REQUIRE( ch::handle_key( SDLK_SPACE, false, false ) );
    CHECK( ch::bionic_enabled( bionic_id( row_key ) ) == row_before );
    CHECK( ch::has_deferred_action() );
    CHECK( ch::selected_row_key() == row_key );
    REQUIRE( ch::take_deferred_action() );
    CHECK( ch::bionic_enabled( bionic_id( row_key ) ) == !row_before );
    CHECK( ch::selected_row_key() == row_key );
    CHECK_FALSE( ch::has_deferred_action() );

    // Activate on the persistent legacy button queues the legacy mutations UI.
    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    REQUIRE( ch::focused_slot() == ch::focus_slot::legacy );
    REQUIRE( ch::handle_key( SDLK_RETURN, false, false ) );
    CHECK( ch::has_deferred_action() );

    // F1 opens the table; F1 or Escape closes only that layer.
    reset_character_panel( ch::tab_kind::bionics );
    REQUIRE( ch::handle_key( SDLK_F1, false, false ) );
    CHECK( ch::keys_help_open() );
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( ch::keys_help_open() );
    CHECK( ch::is_open() );
    REQUIRE( ch::handle_key( SDLK_F1, false, false ) );
    CHECK( ch::keys_help_open() );
    REQUIRE( ch::handle_key( SDLK_F1, false, false ) );
    CHECK_FALSE( ch::keys_help_open() );
    CHECK( ch::is_open() );

    // F1 table last row opens the shared global bindings screen and returns.
    ch::activate_key_table_all_bindings();
    CHECK( ch::all_bindings_pending() );
    CHECK_FALSE( ch::keys_help_open() );
    CHECK( ch::has_deferred_action() );
    ch::reopen_key_table_after_all_bindings();
    CHECK_FALSE( ch::all_bindings_pending() );
    CHECK( ch::keys_help_open() );
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( ch::keys_help_open() );
    CHECK( ch::is_open() );
    ui2::all_bindings::abandon_request();
    ui2::all_bindings::take_reopen_request();

    // F10 is consumed for the overlay layer without touching panel state.
    reset_character_panel( ch::tab_kind::bionics );
    CHECK( ch::key_for_key( SDLK_F10, false, ch::keybar_context_now() ) ==
           ch::key_id::hide_overlay );
    REQUIRE( ch::handle_key( SDLK_F10, false, false ) );
    CHECK( ch::is_open() );

    // F1 and filter layers preserve selection and scroll; Escape unwinds them.
    reset_character_panel( ch::tab_kind::skills );
    character_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    const auto frame = []() {
        ImGui::NewFrame();
        ch::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    REQUIRE( ch::handle_key( SDLK_END, false, false ) );
    frame();
    frame();
    const int selected_skills = ch::selected_row_index();
    const int page_start_skills = ch::list_start_index();
    const float scroll_skills = ch::list_scroll_y();
    CHECK( page_start_skills > 0 );
    REQUIRE( ch::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    CHECK( has_window_named( "键位表" ) );
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
    frame();
    frame();
    CHECK( ch::selected_row_index() == selected_skills );
    CHECK( ch::list_start_index() == page_start_skills );
    CHECK( ch::list_scroll_y() == scroll_skills );
    REQUIRE( ch::handle_key( SDLK_TAB, true, false ) );
    REQUIRE( ch::focused_slot() == ch::focus_slot::filter );
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK( ch::is_open() );
    CHECK( ch::selected_row_index() == selected_skills );
    CHECK( ch::list_start_index() == page_start_skills );
    CHECK( ch::list_scroll_y() == scroll_skills );
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
    CHECK_FALSE( ch::is_open() );
}

TEST_CASE( "ui2 character mutation switches defer activation and passive rows have none",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;
    avatar &you = get_avatar();
    clear_character_traits_and_perks();
    const trait_id active_mut = find_activated_mutation();
    REQUIRE( active_mut.is_valid() );
    you.set_mutation( active_mut );
    you.set_mutation( trait_id( "PROF_SWAT" ) );

    const std::vector<ch::row_info> rows = ch::visible_rows( ch::tab_kind::traits );
    int active_index = -1;
    int passive_index = -1;
    for( size_t i = 0; i < rows.size(); ++i ) {
        if( rows[i].key == "trait:" + active_mut.str() ) {
            active_index = static_cast<int>( i );
            CHECK( rows[i].switchable );
        }
        if( rows[i].key == "trait:PROF_SWAT" ) {
            passive_index = static_cast<int>( i );
            CHECK_FALSE( rows[i].switchable );
        }
    }
    REQUIRE( active_index >= 0 );
    REQUIRE( passive_index >= 0 );

    reset_character_panel( ch::tab_kind::traits );
    REQUIRE( ch::selected_row_index() == 0 );
    for( int step = 0; step < active_index; ++step ) {
        REQUIRE( ch::handle_key( SDLK_DOWN, false, false ) );
    }
    REQUIRE( ch::selected_row_key() == "trait:" + active_mut.str() );
    REQUIRE( ch::selected_row()->switchable );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::row_switch );

    const bool before = ch::mutation_enabled( active_mut );
    const int index_before = ch::selected_row_index();
    REQUIRE( ch::handle_key( SDLK_SPACE, false, false ) );
    CHECK( ch::mutation_enabled( active_mut ) == before );
    CHECK( ch::has_deferred_action() );
    CHECK( ch::selected_row_index() == index_before );
    CHECK( ch::selected_row_key() == "trait:" + active_mut.str() );
    REQUIRE( ch::take_deferred_action() );
    CHECK( ch::mutation_enabled( active_mut ) == !before );
    CHECK_FALSE( ch::has_deferred_action() );
    CHECK( ch::selected_row_index() == index_before );
    CHECK( ch::selected_row_key() == "trait:" + active_mut.str() );

    // Passive mutations have no switch, so Tab skips the row_switch slot.
    reset_character_panel( ch::tab_kind::traits );
    for( int step = 0; step < passive_index; ++step ) {
        REQUIRE( ch::handle_key( SDLK_DOWN, false, false ) );
    }
    REQUIRE( ch::selected_row_key() == "trait:PROF_SWAT" );
    CHECK_FALSE( ch::selected_row()->switchable );
    REQUIRE( ch::handle_key( SDLK_TAB, false, false ) );
    CHECK( ch::focused_slot() == ch::focus_slot::legacy );
}

TEST_CASE( "ui2 character top focus switches tabs by keyboard",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;
    reset_character_panel( ch::tab_kind::stats );
    REQUIRE( ch::focused_slot() == ch::focus_slot::top );

    character_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    const auto frame = []() {
        ImGui::NewFrame();
        ch::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();
    CHECK( ch::focus_ring_visible() );
    CHECK( ch::keybar_shown_text().find( "← 上页签" ) != std::string::npos );
    CHECK( ch::keybar_shown_text().find( "→ 下页签" ) != std::string::npos );
    CHECK( ch::keybar_shown_text().find( "Enter / Space 切页签" ) != std::string::npos );

    REQUIRE( ch::handle_key( SDLK_RIGHT, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::skills );
    CHECK( ch::focused_slot() == ch::focus_slot::top );
    REQUIRE( ch::handle_key( SDLK_RIGHT, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::traits );
    REQUIRE( ch::handle_key( SDLK_LEFT, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::skills );
    REQUIRE( ch::handle_key( SDLK_LEFT, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::stats );
    REQUIRE( ch::handle_key( SDLK_LEFT, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::effects );
    REQUIRE( ch::handle_key( SDLK_RIGHT, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::stats );
    REQUIRE( ch::handle_key( SDLK_SPACE, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::skills );
    REQUIRE( ch::handle_key( SDLK_RETURN, false, false ) );
    CHECK( ch::current_tab() == ch::tab_kind::traits );
    CHECK( ch::focused_slot() == ch::focus_slot::top );
}

TEST_CASE( "ui2 character tab switch resets selection and page start",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;
    install_fixture_bionics();
    character_imgui_test_context imgui;
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    const auto frame = []() {
        ImGui::NewFrame();
        ch::draw();
        ImGui::EndFrame();
    };
    reset_character_panel( ch::tab_kind::skills );
    frame();
    frame();
    const int skill_count = static_cast<int>( ch::visible_rows( ch::tab_kind::skills ).size() );
    REQUIRE( skill_count > 2 );
    REQUIRE( ch::handle_key( SDLK_END, false, false ) );
    frame();
    frame();
    CHECK( ch::selected_row_index() == skill_count - 1 );
    const int skill_start = ch::list_start_index();
    CHECK( skill_start > 0 );

    // Switching to a tab with the same or different row count must reset the
    // selection and page start instead of preserving the previous tab's rows.
    ch::set_tab( ch::tab_kind::bionics );
    CHECK( ch::selected_row_index() == 0 );
    CHECK( ch::list_start_index() == 0 );
    frame();
    frame();
    CHECK( ch::selected_row_index() == 0 );
    CHECK( ch::list_start_index() == 0 );

    ch::set_tab( ch::tab_kind::skills );
    frame();
    frame();
    CHECK( ch::selected_row_index() == 0 );
    CHECK( ch::list_start_index() == 0 );

    // A filter change also resets the page start.
    REQUIRE( ch::handle_key( SDLK_END, false, false ) );
    frame();
    frame();
    CHECK( ch::list_start_index() > 0 );
    ch::set_filter( "fab" );
    CHECK( ch::selected_row_index() == 0 );
    CHECK( ch::list_start_index() == 0 );
    CHECK( ch::visible_rows( ch::tab_kind::skills ).size() == 1 );
}

TEST_CASE( "ui2 character 1366x768 keeps five tabs and keybar while list pages",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;
    const ch::panel_size full = ch::preferred_panel_size( 1920.0f, 1080.0f, 1.0f );
    CHECK( full.width == Approx( 1040.0f ) );
    CHECK( full.height == Approx( 640.0f ) );
    const ch::panel_size small = ch::preferred_panel_size( 1366.0f, 768.0f, 1.0f );
    CHECK( small.width == Approx( 1040.0f ) );
    CHECK( small.height == Approx( 640.0f ) );
    CHECK( small.width <= 1366.0f - 2.0f * 12.0f );
    CHECK( small.height <= 768.0f - 2.0f * 12.0f );
    const ch::panel_size scaled = ch::preferred_panel_size( 1366.0f, 768.0f, 1.5f );
    CHECK( scaled.width <= 1366.0f - 2.0f * 12.0f );
    CHECK( scaled.height <= 768.0f - 2.0f * 12.0f );

    character_imgui_test_context imgui( ImVec2( 1366.0f, 768.0f ) );
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    ImGuiIO &io = ImGui::GetIO();
    reset_character_panel( ch::tab_kind::skills );
    const auto frame = []() {
        ImGui::NewFrame();
        ch::draw();
        ImGui::EndFrame();
    };
    frame();
    frame();

    ImGuiWindow *panel = find_window_named( "人物总览" );
    REQUIRE( panel != nullptr );
    CHECK( panel->Pos.x >= 0.0f );
    CHECK( panel->Pos.y >= 0.0f );
    CHECK( panel->Pos.x + panel->Size.x <= 1366.0f + 0.5f );
    CHECK( panel->Pos.y + panel->Size.y <= 768.0f + 0.5f );
    CHECK_FALSE( ch::keybar_shown_text().empty() );
    CHECK( ch::keybar_shown_text().find( "F1 键位表" ) != std::string::npos );
    CHECK( ch::focus_ring_visible() );

    ImGuiWindow *list = find_window_named( "char_list" );
    REQUIRE( list != nullptr );
    CHECK( list->Size.y > 60.0f );
    CHECK( ch::list_page_size() >= 3 );
    const int page = ch::list_page_size();
    REQUIRE( ch::selected_row_index() == 0 );
    REQUIRE( ch::handle_key( SDLK_PAGEDOWN, false, false ) );
    CHECK( ch::selected_row_index() == page );
    frame();
    frame();
    CHECK( ch::keybar_shown_text().find( "↑ 上移" ) != std::string::npos );
    REQUIRE( ch::handle_key( SDLK_PAGEUP, false, false ) );
    CHECK( ch::selected_row_index() == 0 );

    // All five tabs still render at this size.
    for( const ch::tab_kind tab : { ch::tab_kind::stats, ch::tab_kind::skills,
                                    ch::tab_kind::traits, ch::tab_kind::bionics,
                                    ch::tab_kind::effects } ) {
        ch::set_tab( tab );
        frame();
        frame();
        CHECK( ch::current_tab() == tab );
        ImGuiWindow *panel_now = find_window_named( "人物总览" );
        REQUIRE( panel_now != nullptr );
        CHECK( panel_now->Pos.x + panel_now->Size.x <= 1366.0f + 0.5f );
        CHECK( panel_now->Pos.y + panel_now->Size.y <= 768.0f + 0.5f );
    }

    // The same panel fits 1920x1080 without clipping either.
    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    frame();
    frame();
    ImGuiWindow *full_panel = find_window_named( "人物总览" );
    REQUIRE( full_panel != nullptr );
    CHECK( full_panel->Pos.x >= 0.0f );
    CHECK( full_panel->Pos.y >= 0.0f );
    CHECK( full_panel->Pos.x + full_panel->Size.x <= 1920.0f + 0.5f );
    CHECK( full_panel->Pos.y + full_panel->Size.y <= 1080.0f + 0.5f );
    CHECK_FALSE( ch::keybar_shown_text().empty() );

    // F1 table is also clamped inside the 1366x768 draw space.
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    frame();
    frame();
    REQUIRE( ch::handle_key( SDLK_F1, false, false ) );
    frame();
    frame();
    ImGuiWindow *table = find_window_named( "键位表" );
    REQUIRE( table != nullptr );
    CHECK( table->Pos.x >= -0.5f );
    CHECK( table->Pos.y >= -0.5f );
    CHECK( table->Pos.x + table->Size.x <= 1366.0f + 0.5f );
    CHECK( table->Pos.y + table->Size.y <= 768.0f + 0.5f );
    REQUIRE( ch::handle_key( SDLK_ESCAPE, false, false ) );
}

TEST_CASE( "ui2 character multi-page bionics keeps row zero visible",
           "[ui][character][ui2_character]" )
{
    character_test_scope scope;
    avatar &you = get_avatar();
    you.my_bionics->clear();
    you.set_power_level( 0_kJ );
    you.set_max_power_level( 0_kJ );
    const std::vector<bionic_id> installed = {
        bionic_id( "bio_power_storage" ),
        bionic_id( "bio_flashlight" ),
        bionic_id( "bio_tools" ),
        bionic_id( "bio_adrenaline" ),
        bionic_id( "bio_ads" ),
        bionic_id( "bio_wings" ),
        bionic_id( "bio_alarm" ),
        bionic_id( "bio_ankles" ),
        bionic_id( "bio_armor_arms" ),
        bionic_id( "bio_armor_eyes" ),
        bionic_id( "bio_armor_head" ),
        bionic_id( "bio_armor_legs" ),
        bionic_id( "bio_armor_torso" ),
        bionic_id( "bio_batteries" ),
        bionic_id( "bio_blade" ),
        bionic_id( "bio_monowire" ),
        bionic_id( "bio_shotgun" ),
        bionic_id( "bio_blindfold" ),
        bionic_id( "bio_blood_anal" ),
        bionic_id( "bio_blood_filter" ),
        bionic_id( "bio_cable" ),
        bionic_id( "bio_cable_mkII" ),
        bionic_id( "bio_carbon" ),
        bionic_id( "bio_chain_lightning" ),
        bionic_id( "bio_claws" ),
        bionic_id( "bio_climate" ),
        bionic_id( "bio_cloak" ),
        bionic_id( "bio_cqb" ),
        bionic_id( "bio_deformity" ),
        bionic_id( "bio_dex_enhancer" ),
        bionic_id( "bio_digestion" ),
        bionic_id( "bio_dis_acid" ),
        bionic_id( "bio_dis_shock" ),
        bionic_id( "bio_drain" ),
        bionic_id( "bio_ears" ),
        bionic_id( "bio_emp_armgun" ),
        bionic_id( "bio_ethanol" ),
    };
    for( const bionic_id &id : installed ) {
        REQUIRE( id.is_valid() );
        you.add_bionic( id );
    }
    you.set_power_level( you.get_max_power_level() );

    character_imgui_test_context imgui( ImVec2( 1366.0f, 768.0f ) );
    REQUIRE( imgui.valid() );
    const override_option keybar( "UI2_KEYBAR", "true" );
    const auto frame = []() {
        ImGui::NewFrame();
        ch::draw();
        ImGui::EndFrame();
    };
    reset_character_panel( ch::tab_kind::bionics );
    frame();
    frame();
    REQUIRE( ch::visible_rows( ch::tab_kind::bionics ).size() >
             static_cast<size_t>( ch::list_page_size() ) );
    CHECK( ch::selected_row_key() == "bio_flashlight" );
    CHECK( ch::list_start_index() == 0 );
}

#endif // TILES
