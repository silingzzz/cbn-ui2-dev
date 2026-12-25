#include "cata_imgui_ui2_settings.h"

#if defined( TILES )

#include <algorithm>
#include <string>
#include <vector>

#include <imgui.h>

#include "cata_imgui.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "options.h"
#include "translations.h"

namespace ui2
{
namespace settings
{

namespace
{

/// Option ids the overlay writes. They are the same ids the native options page
/// uses, which is what makes "no second state" true by construction.
constexpr const char *OPT_UI2 = "IMGUI_PROTOTYPE";
constexpr const char *OPT_SCALE = "UI2_FONT_SCALE";
constexpr const char *OPT_KEYBAR = "UI2_KEYBAR";

bool g_open = false;
/// Only a real player edit writes the file; tests turn this off so a regression
/// run cannot rewrite the machine's options.json.
bool g_persist = true;
overlay_rect g_geometry;
/// Height the last drawn frame's content asked for. A CJK font at 125% wraps
/// the disabled hint onto a second line, so the design height is a starting
/// point, not a cap: the next frame grows to this and the display clamps it.
float g_needed_height = 0.0f;

void persist_if_changed()
{
    if( g_persist ) {
        get_options().save();
    }
}

void set_option( const char *name, const std::string &value )
{
    get_options().get_option( name ).setValue( value );
}

/// One inline radio row. Radios (not checkboxes and not a tri-state combo) are
/// why the overlay cannot show an "unset" answer: the option is a bool or a
/// fixed three-value select, so exactly one button is drawn as chosen.
auto radio_row( int count, int selected, int *picked, const char *const *texts ) -> void
{
    for( int i = 0; i < count; ++i ) {
        if( i > 0 ) {
            ImGui::SameLine();
        }
        if( ImGui::RadioButton( texts[i], selected == i ) ) {
            *picked = i;
        }
    }
}

/// The scale steps come from the option's own item list, so a value added to
/// UI2_FONT_SCALE reaches this overlay without a second constant table.
struct scale_choice {
    std::string value;
    std::string label;
};

auto scale_choices() -> std::vector<scale_choice>
{
    std::vector<scale_choice> out;
    const auto items = get_options().get_option( OPT_SCALE ).getItems();
    out.reserve( items.size() );
    for( const options_manager::id_and_option &item : items ) {
        out.push_back( { .value = item.first, .label = item.second.translated() } );
    }
    return out;
}

auto window_title() -> std::string
{
    return std::string( _( "设置" ) ) + "##ui2_settings";
}

} // namespace

void open( entry from )
{
    if( g_open ) {
        return;
    }
    cata_imgui::trace_note( from == entry::shell ? "ui2_settings_open shell" :
                            "ui2_settings_open aim_key_table" );
    set_open( true );
}

auto is_open() -> bool
{
    return g_open;
}

void set_open( bool open )
{
    const bool changed = g_open != open;
    g_open = open;
    if( changed ) {
        // The overlay owns the keyboard while visible, so both switching it on
        // and dropping it have to hand the keys to the new owner immediately.
        if( !open ) {
            cata_imgui::clear_widget_focus();
        }
        cata_imgui::sync_text_input_to_owner();
    }
}

void close()
{
    set_open( false );
}

auto handle_escape( bool text_input ) -> bool
{
    if( !g_open || text_input ) {
        return false;
    }
    // A popup opened from this overlay would own the key first (none today).
    if( ImGui::GetCurrentContext() != nullptr &&
        ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ) {
        return false;
    }
    close();
    return true;
}

auto ui2_enabled() -> bool
{
    return get_option<bool>( OPT_UI2 );
}

void set_ui2_enabled( bool enabled )
{
    set_option( OPT_UI2, enabled ? "true" : "false" );
    // Only a player edit earns "the stored value wins over CBN_IMGUI"; a
    // still-default options.json keeps letting the environment force the
    // overlay on. `g_persist` is off in regression runs, so they cannot touch
    // the marker either.
    cata_imgui::mark_prototype_explicit( g_persist );
    // Off lands on the next start, not on this frame. The ImGui context is
    // created once by sdl_setup(); cata_imgui::shutdown() destroys it together
    // with the SDL text-input owner and every open panel's session state, and
    // nothing re-creates it in a running session. Hiding the live overlay
    // instead would leave a switch with no tested way back, so the hint below
    // says "next start" and means it.
    persist_if_changed();
}

auto font_scale_percent() -> int
{
    return ui2::style::font_scale_percent( get_option<std::string>( OPT_SCALE ) );
}

void set_font_scale_percent( int percent )
{
    set_option( OPT_SCALE, std::to_string( percent ) );
    // Same entry point the options cache uses, so a step changed here reaches
    // the live ImGui style exactly like a change made in the native options.
    cata_imgui::refresh_ui2_font_scale();
    if( ImGui::GetCurrentContext() != nullptr ) {
        // That refresh is a no-op before the overlay is initialized (a context
        // the tests create, or a hand-edited file read at startup), so apply the
        // same value here through the one parser that owns the accepted steps.
        ui2::style::apply_font_scale( percent );
    }
    persist_if_changed();
}

auto keybar_visible() -> bool
{
    return get_option<bool>( OPT_KEYBAR );
}

void set_keybar_visible( bool visible )
{
    set_option( OPT_KEYBAR, visible ? "true" : "false" );
    persist_if_changed();
}

auto ui2_disabled_hint() -> std::string
{
    return _( "重启后生效。可在 原生 选项 → graphics → IMGUI_PROTOTYPE 重新开启（无需修改文件或环境变量）。" );
}

void set_persist_for_test( bool persist )
{
    g_persist = persist;
}

void draw()
{
    if( !g_open || ImGui::GetCurrentContext() == nullptr ) {
        g_geometry = {};
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    // Sized from the draw space, never from a design resolution: FontScaleMain
    // grows the bounds so 125% text keeps its three groups, and the display
    // clamps them so the window never reaches past the screen edge.
    const ImVec2 requested = layout::settings_overlay_size(
                                 display, ImGui::GetStyle().FontScaleMain, g_needed_height );
    const ImVec2 size = layout::fit_panel_below( {
        .display = display,
        .requested = requested,
        .top = ui2::shell::workspace_top(),
    } );
    // Bottom-right instead of centered: the item list keeps the whole upper-left
    // area usable, and this window is not modal, so a click outside it still
    // reaches the panel underneath. Pinned like the shell bar, so a display or
    // font-scale change re-anchors it on screen instead of leaving it offscreen.
    ImGui::SetNextWindowPos(
        ImVec2( display.x - layout::panel_margin, display.y - layout::panel_margin ),
        ImGuiCond_Always, ImVec2( 1.0f, 1.0f ) );
    // Bottom-anchored; the fitted height keeps its top edge below the shell bar.
    ImGui::SetNextWindowSize( size, ImGuiCond_Always );
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings;
    const bool was_open = g_open;
    if( !ImGui::Begin( window_title().c_str(), &g_open, flags ) ) {
        ImGui::End();
        g_geometry = {};
        if( was_open && !g_open ) {
            cata_imgui::clear_widget_focus();
            cata_imgui::sync_text_input_to_owner();
        }
        return;
    }
    ImGui::TextDisabled( "%s", _( "Esc 关闭设置，返回当前面板。" ) );

    ImGui::SeparatorText( _( "UI2 界面" ) );
    {
        const bool enabled = ui2_enabled();
        const char *const texts[] = { _( "开" ), _( "关" ) };
        int picked = enabled ? 0 : 1;
        const int drawn = picked;
        radio_row( 2, drawn, &picked, texts );
        if( ( picked == 0 ) != enabled ) {
            set_ui2_enabled( picked == 0 );
        }
    }
    if( !ui2_enabled() ) {
        ImGui::TextWrapped( "%s", ui2_disabled_hint().c_str() );
    }

    ImGui::SeparatorText( _( "字体/行高缩放" ) );
    {
        const std::vector<scale_choice> choices = scale_choices();
        const std::string current = get_option<std::string>( OPT_SCALE );
        for( std::size_t i = 0; i < choices.size(); ++i ) {
            if( i > 0 ) {
                ImGui::SameLine();
            }
            if( ImGui::RadioButton( choices[i].label.c_str(), choices[i].value == current ) ) {
                set_font_scale_percent( std::stoi( choices[i].value ) );
            }
        }
    }

    ImGui::SeparatorText( _( "键位条" ) );
    {
        const bool visible = keybar_visible();
        const char *const texts[] = { _( "显示" ), _( "隐藏" ) };
        int picked = visible ? 0 : 1;
        const int drawn = picked;
        radio_row( 2, drawn, &picked, texts );
        if( ( picked == 0 ) != visible ) {
            set_keybar_visible( picked == 0 );
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled( "%s", _( "改动立即生效，不离开当前面板。" ) );
    {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 window_size = ImGui::GetWindowSize();
        // `clipped`: the content needs more room than the window got, so the
        // bottom line is behind a scrollbar instead of visible. The layout
        // assertions read this, so a size that does not fit the display at
        // 125% fails a test instead of being found on a real run.
        g_geometry = { .valid = true, .clipped = ImGui::GetScrollMaxY() > 0.0f,
                       .x0 = pos.x, .y0 = pos.y,
                       .x1 = pos.x + window_size.x, .y1 = pos.y + window_size.y };
        // The window that would show every line: what it got plus what still
        // scrolls. Next frame's request uses it, so the last line is visible
        // without a manual scroll on any font scale.
        g_needed_height = window_size.y + std::max( 0.0f, ImGui::GetScrollMaxY() );
    }
    ImGui::End();

    if( was_open && !g_open ) {
        // Closed with the window's X: hand the keyboard back now rather than on
        // the next render, the same rule closing a panel follows.
        cata_imgui::clear_widget_focus();
        cata_imgui::sync_text_input_to_owner();
    }
}

void reset_session()
{
    g_open = false;
    g_geometry = {};
    g_needed_height = 0.0f;
}

auto overlay_geometry() -> overlay_rect
{
    return g_geometry;
}

} // namespace settings
} // namespace ui2

#endif // TILES
