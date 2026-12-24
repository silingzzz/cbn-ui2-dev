#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_LAYOUT_H
#define CATA_SRC_CATA_IMGUI_UI2_LAYOUT_H

#if defined( TILES )

#include <algorithm>

#include <imgui.h>

/// Layout maths for the UI2 overlays.
///
/// Every size here is derived from the draw space (`ImGuiIO::DisplaySize`, the
/// same space the pointer is converted into) plus the live font scale. A design
/// resolution constant (the 1920x1080 screens these overlays were first checked
/// on) must never decide a window size: ImGui clamps a popup's *position* only,
/// so an oversized window is pinned top-left and its bottom rows are cut off.
namespace ui2
{
namespace layout
{

/// Inset kept between a panel and the edge of the draw space, in pixels. The
/// settings overlay is pinned bottom-right by this same value.
inline constexpr float panel_margin = 12.0f;

/// Largest panel that still fits the draw space with `margin` on every side.
/// A display smaller than twice the margin still yields a positive size, so a
/// caller never requests a zero-size window.
inline auto fit_panel( ImVec2 display, ImVec2 requested,
                       float margin = panel_margin ) -> ImVec2
{
    const float max_x = std::max( 1.0f, display.x - margin * 2.0f );
    const float max_y = std::max( 1.0f, display.y - margin * 2.0f );
    return ImVec2( std::min( requested.x, max_x ), std::min( requested.y, max_y ) );
}

/// Bounds for a business panel that must stay below the shell top bar.
struct fit_below_options {
    ImVec2 display;
    ImVec2 requested;
    float top = panel_margin;
    float margin = panel_margin;
};

/// Same clamp as fit_panel(), but reserves `top` for the shell top bar so the
/// panel neither overlaps its tabs nor runs past the bottom edge.
inline auto fit_panel_below( const fit_below_options &opts ) -> ImVec2
{
    const float min_top = std::max( opts.top, opts.margin );
    const float max_x = std::max( 1.0f, opts.display.x - opts.margin * 2.0f );
    const float max_y = std::max( 1.0f, opts.display.y - min_top - opts.margin );
    return ImVec2( std::min( opts.requested.x, max_x ), std::min( opts.requested.y, max_y ) );
}

/// Fixed-size or preferred-size placement clamped inside the workspace below
/// the shell top bar.
struct place_panel_options {
    ImVec2 display;
    ImVec2 preferred_pos;
    ImVec2 preferred_size;
    float top = panel_margin;
    float margin = panel_margin;
};

struct panel_placement {
    ImVec2 pos;
    ImVec2 size;
};

inline auto place_panel( const place_panel_options &opts ) -> panel_placement
{
    const float min_top = std::max( opts.top, opts.margin );
    const float wanted_y = std::max( opts.preferred_pos.y, min_top );
    const float max_w = std::max( 1.0f, opts.display.x - opts.margin * 2.0f );
    const float max_h = std::max( 1.0f, opts.display.y - wanted_y - opts.margin );
    const ImVec2 size( std::min( opts.preferred_size.x, max_w ),
                       std::min( opts.preferred_size.y, max_h ) );
    const float max_x = std::max( opts.margin, opts.display.x - size.x - opts.margin );
    const float max_y = std::max( min_top, opts.display.y - size.y - opts.margin );
    return {
        .pos = ImVec2( std::clamp( opts.preferred_pos.x, opts.margin, max_x ),
                       std::clamp( wanted_y, min_top, max_y ) ),
        .size = size,
    };
}

/// Center a panel inside the workspace area left below `top`.
struct centered_panel_options {
    ImVec2 display;
    ImVec2 size;
    float top = panel_margin;
    float margin = panel_margin;
};

/// Center a fixed or preferred-size panel inside the workspace below `top`,
/// clamping both its size and its position. Callers that pass a requested size
/// get the fitted size back in the same result, so a low display can never put
/// the panel above the top bar or push its bottom rows past the screen edge.
inline auto centered_panel_placement( const centered_panel_options &opts ) -> panel_placement
{
    const float min_top = std::max( opts.top, opts.margin );
    const float max_w = std::max( 1.0f, opts.display.x - opts.margin * 2.0f );
    const float avail_h = std::max( 1.0f, opts.display.y - min_top - opts.margin );
    const ImVec2 size( std::clamp( opts.size.x, 1.0f, max_w ),
                       std::clamp( opts.size.y, 1.0f, avail_h ) );
    const float max_x = std::max( opts.margin, opts.display.x - size.x - opts.margin );
    const float max_y = std::max( min_top, opts.display.y - size.y - opts.margin );
    return {
        .pos = ImVec2( std::clamp( ( opts.display.x - size.x ) * 0.5f, opts.margin, max_x ),
                       std::clamp( min_top + ( avail_h - size.y ) * 0.5f, min_top, max_y ) ),
        .size = size,
    };
}

/// Position-only variant kept for callers that already clamped their size with
/// fit_panel_below() and only need the centred origin. New code should use
/// centered_panel_placement() so size and position stay in one clamp.
inline auto centered_panel_pos( const centered_panel_options &opts ) -> ImVec2
{
    const panel_placement placement = centered_panel_placement( opts );
    return placement.pos;
}

/// Centre point of the workspace below `top`, for always-auto-resize modals
/// that are small enough to fit once their size is constrained by
/// fit_panel_below().
inline auto workspace_center( ImVec2 display, float top = panel_margin,
                              float margin = panel_margin ) -> ImVec2
{
    const float min_top = std::max( top, margin );
    const float avail_h = std::max( 0.0f, display.y - min_top - margin );
    return ImVec2( std::max( margin, display.x * 0.5f ), min_top + avail_h * 0.5f );
}

/// Settings overlay size. The design size 520x340 is a preference only: the
/// font scale grows it so 125% text keeps its three groups, `needed_height`
/// (the height the last frame's content asked for) grows it further so a CJK
/// font that wraps the hint does not hide its last line behind a scrollbar,
/// 86% of the display keeps the item list's upper-left area usable, and
/// `fit_panel` guarantees the window never reaches past the screen edge.
inline auto settings_overlay_size( ImVec2 display, float font_scale,
                                   float needed_height = 0.0f ) -> ImVec2
{
    const float scale = std::max( 1.0f, font_scale );
    const float wanted_height = std::max( 340.0f * scale, needed_height );
    return fit_panel( display,
                      ImVec2( std::min( display.x * 0.86f, 520.0f * scale ),
                              std::min( display.y * 0.86f, wanted_height ) ) );
}

/// F1 key table size. The design size 600x620 scales with the font so 125% text
/// still fits the widest row, and the display clamps it so the table is never
/// taller than the screen it is centred in.
inline auto key_table_size( ImVec2 display, float font_scale ) -> ImVec2
{
    const float scale = std::max( 1.0f, font_scale );
    return fit_panel( display, ImVec2( 600.0f * scale, 620.0f * scale ) );
}

/// Height an F1 table keeps free under its scrolling body for the footer rows it
/// draws there. `buttons` counts widget rows (a button plus its SameLine hint),
/// `texts` counts standalone hint lines. Both are drawn after the body child, so
/// a body sized to the window height pushes the last footer row past the popup's
/// bottom edge, where ImGui clips it and the player cannot see it.
inline auto key_table_footer_height( int buttons, int texts ) -> float
{
    const ImGuiStyle &style = ImGui::GetStyle();
    const auto button_rows = static_cast<float>( buttons ) *
                             ImGui::GetFrameHeightWithSpacing();
    const auto text_rows = static_cast<float>( texts ) *
                           ImGui::GetTextLineHeightWithSpacing();
    // Two separators (one above, one between the rows) plus the item spacing
    // above and below each of them.
    const auto separator_rows = style.ItemSpacing.y * 6.0f;
    return button_rows + text_rows + separator_rows;
}

} // namespace layout
} // namespace ui2

#endif // TILES

#endif // CATA_SRC_CATA_IMGUI_UI2_LAYOUT_H
