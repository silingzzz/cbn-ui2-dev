#if defined( TILES )
#include <imgui.h>
#endif

#include "cata_imgui_ui2_list.h"

#include <algorithm>
#include <ranges>

#include "catacharset.h"
#include "string_formatter.h"

#if defined( TILES )
#include "cursesport.h"
#include "sdltiles.h"
#endif

namespace ui2
{
namespace list
{

namespace
{

/// A zero page size is a real input: a tiny window can measure zero rows
/// before the first layout pass. Treat it as one row so navigation never
/// divides by zero and the list stays usable.
auto page_size( int maxitems ) -> int
{
    return std::max( 1, maxitems );
}

} // namespace

auto viewport::prev_page( size_t total ) -> void
{
    if( total == 0 ) {
        selected = 0;
        start = 0;
        return;
    }
    const int page = page_size( maxitems );
    if( start > 0 ) {
        start -= page;
    } else {
        start = static_cast<int>( ( total - 1 ) / static_cast<size_t>( page ) ) * page;
    }
    selected = start;
}

auto viewport::next_page( size_t total ) -> void
{
    const int page = page_size( maxitems );
    if( start + page < static_cast<int>( total ) ) {
        start += page;
    } else {
        start = 0;
    }
    selected = start;
}

auto viewport::move_up( size_t total ) -> void
{
    if( total == 0 ) {
        selected = 0;
        start = 0;
        return;
    }
    const int page = page_size( maxitems );
    selected--;
    if( selected < 0 ) {
        selected = static_cast<int>( total ) - 1;
        start = static_cast<int>( total / static_cast<size_t>( page ) ) * page;
        if( start >= static_cast<int>( total ) ) {
            start -= page;
        }
    } else if( selected < start ) {
        start -= page;
    }
}

auto viewport::move_down( size_t total ) -> void
{
    const int page = page_size( maxitems );
    selected++;
    if( selected >= static_cast<int>( total ) ) {
        selected = 0;
        start = 0;
    } else if( selected >= start + page ) {
        start += page;
    }
}

auto viewport::focus( int display ) -> void
{
    const int page = page_size( maxitems );
    selected = display;
    start = ( display / page ) * page;
}

auto viewport::clamp_to_selection() -> void
{
    const int page = page_size( maxitems );
    start = selected - selected % page;
}

auto viewport::visible_end( size_t total ) const -> int
{
    return std::min( start + page_size( maxitems ), static_cast<int>( total ) );
}

auto filtered_indices( size_t count, const std::function<bool( size_t )> &keep )
-> std::vector<int>
{
    return std::views::iota( size_t{ 0 }, count )
           | std::views::filter( keep )
           | std::views::transform( []( size_t index ) {
        return static_cast<int>( index );
    } )
    | std::ranges::to<std::vector>();
}

auto all_indices( size_t count ) -> std::vector<int>
{
    return std::views::iota( size_t{ 0 }, count )
           | std::views::transform( []( size_t index ) {
        return static_cast<int>( index );
    } )
    | std::ranges::to<std::vector>();
}

auto valid( const std::vector<int> &indices, int display ) -> bool
{
    return display >= 0 && display < static_cast<int>( indices.size() );
}

auto true_index( const std::vector<int> &indices, int display ) -> int
{
    return valid( indices, display ) ? indices[static_cast<size_t>( display )] : -1;
}

auto reset_view( viewport &view ) -> void
{
    view.selected = 0;
    view.start = 0;
}

auto letter_cell( const std::string &label ) -> std::string
{
    auto cell = label;
    const auto width = static_cast<size_t>(
                           std::max( 0, std::min( 3, utf8_width( label ) ) ) );
    cell.append( 3 - width, ' ' );
    return cell;
}

auto parent_marker( bool has_parent ) -> std::string
{
    return has_parent ? "\\" : " ";
}

auto selection_mark( bool picked, bool counted ) -> std::string
{
    if( picked ) {
        return counted ? "# " : "+ ";
    }
    return "- ";
}

auto colors_for( bool focused, nc_color item_color, bool has_parent,
                 bool parent_picked, bool parent_all_children_picked,
                 bool picked ) -> row_colors
{
    row_colors colors;
    colors.letter = focused ? hilite( c_white ) : item_color;
    if( has_parent ) {
        colors.parent_marker = parent_picked ?
                               ( parent_all_children_picked ? c_light_blue : c_yellow ) :
                               c_dark_gray;
    }
    if( picked ) {
        colors.selection_mark = c_light_blue;
    }
    return colors;
}

#if defined( TILES )
/// Tiles render curses colors through windowsPalette. Map the ncurses pair
/// back to the exact RGB the legacy window would have shown.
auto imgui_color( const nc_color &color ) -> ImVec4
{
    const auto &pair = cata_cursesport::colorpairs[color.to_color_pair_index()];
    const SDL_Color rgb = windowsPalette[static_cast<size_t>( pair.FG )];
    return ImVec4( static_cast<float>( rgb.r ) / 255.0f,
                   static_cast<float>( rgb.g ) / 255.0f,
                   static_cast<float>( rgb.b ) / 255.0f, 1.0f );
}

auto imgui_text_color() -> ImVec4
{
    return ImGui::GetStyleColorVec4( ImGuiCol_Text );
}

auto draw_row( int display, float width, bool focused, const row_cells &cells,
               const row_colors &colors ) -> row_event
{
    row_event event;
    ImGui::PushID( display );
    const ImVec2 row_pos = ImGui::GetCursorScreenPos();
    const auto row_id = string_format( "##ui2_list_row%d", display );
    if( ImGui::Selectable( row_id.c_str(), focused, ImGuiSelectableFlags_None,
                           ImVec2( width, 0.0f ) ) ) {
        event.clicked = true;
    } else if( ImGui::IsItemHovered() ) {
        event.hovered = true;
    }
    // Colored segments keep the legacy cues: item color, hilited selected row,
    // parent marker state, picked mark and red theft `!`.
    auto pos = row_pos;
    const auto draw_segment = [&]( const ImVec4 &color, const std::string &text ) {
        if( text.empty() ) {
            return;
        }
        ImGui::GetWindowDrawList()->AddText(
            pos, ImGui::ColorConvertFloat4ToU32( color ), text.c_str() );
        pos.x += ImGui::CalcTextSize( text.c_str() ).x;
    };
    const auto default_color = imgui_text_color();
    const auto letter_color = imgui_color( colors.letter );
    draw_segment( letter_color, cells.letter );
    draw_segment( colors.parent_marker ? imgui_color( *colors.parent_marker ) :
                  default_color, cells.parent_marker );
    draw_segment( colors.selection_mark ? imgui_color( *colors.selection_mark ) :
                  default_color, cells.selection_mark );
    draw_segment( default_color, " " );
    if( cells.name.starts_with( "! " ) ) {
        draw_segment( imgui_color( c_light_red ), "! " );
        draw_segment( letter_color, cells.name.substr( 2 ) );
    } else {
        draw_segment( letter_color, cells.name );
    }
    ImGui::PopID();
    return event;
}
#endif

} // namespace list
} // namespace ui2
