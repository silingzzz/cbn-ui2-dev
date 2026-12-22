#if defined( TILES )
#include <imgui.h>
#endif

#include "cata_imgui_ui2_list.h"

#include <algorithm>
#include <ranges>
#include <utility>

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

auto clamp_view( viewport &view, size_t total ) -> void
{
    if( total == 0 ) {
        view.selected = 0;
        view.start = 0;
        return;
    }
    const int count = static_cast<int>( total );
    const int page = page_size( view.maxitems );
    view.selected = std::clamp( view.selected, 0, count - 1 );
    const int max_start = ( ( count - 1 ) / page ) * page;
    view.start = std::clamp( view.start, 0, max_start );
    if( view.selected < view.start || view.selected >= view.start + page ) {
        view.start = ( view.selected / page ) * page;
    }
}

auto ordered_before( const sort_key &lhs, const sort_key &rhs, sort_order order ) -> bool
{
    switch( order ) {
        case sort_order::weight:
            if( lhs.weight != rhs.weight ) {
                return lhs.weight > rhs.weight;
            }
            break;
        case sort_order::volume:
            if( lhs.volume != rhs.volume ) {
                return lhs.volume > rhs.volume;
            }
            break;
        case sort_order::count:
            if( lhs.count != rhs.count ) {
                return lhs.count > rhs.count;
            }
            break;
        case sort_order::name:
            break;
    }
    if( lhs.category != rhs.category ) {
        return lhs.category < rhs.category;
    }
    return lhs.name < rhs.name;
}

auto sorted_indices( std::vector<int> indices,
                     const std::function<sort_key( int )> &key_of,
                     sort_order order ) -> std::vector<int>
{
    if( !key_of || indices.size() < 2 ) {
        return indices;
    }
    std::stable_sort( indices.begin(), indices.end(),
    [&key_of, order]( int lhs, int rhs ) {
        return ordered_before( key_of( lhs ), key_of( rhs ), order );
    } );
    return indices;
}

auto view_indices( size_t count, const view_query &query ) -> std::vector<int>
{
    std::vector<int> kept = filtered_indices( count, query.keep );
    if( !query.key_of || kept.size() < 2 ) {
        return kept;
    }
    const auto key_of_index = [&query]( int index ) {
        return query.key_of( static_cast<size_t>( index ) );
    };
    if( !query.parent_of ) {
        return sorted_indices( std::move( kept ), key_of_index, query.order );
    }
    // Tree order: sort siblings inside each parent subtree and keep every
    // surviving parent ahead of its children. A child whose parent was filtered
    // out is promoted to the root group instead of disappearing.
    std::vector<int> parents( count, -1 );
    for( const int kept_index : kept ) {
        const auto index = static_cast<size_t>( kept_index );
        if( index < count ) {
            parents[index] = query.parent_of( index );
        }
    }
    std::vector<int> position( count, -1 );
    for( std::size_t pos = 0; pos < kept.size(); ++pos ) {
        position[static_cast<size_t>( kept[pos] )] = static_cast<int>( pos );
    }
    std::vector<std::vector<int>> children( kept.size() );
    std::vector<int> roots;
    for( std::size_t pos = 0; pos < kept.size(); ++pos ) {
        int parent = parents[static_cast<size_t>( kept[pos] )];
        while( parent >= 0 ) {
            if( parent < static_cast<int>( count ) &&
                position[static_cast<size_t>( parent )] >= 0 ) {
                children[static_cast<size_t>( position[static_cast<size_t>( parent )] )]
                .push_back( static_cast<int>( pos ) );
                break;
            }
            parent = parent < static_cast<int>( count ) ?
                     parents[static_cast<size_t>( parent )] : -1;
        }
        if( parent < 0 ) {
            roots.push_back( static_cast<int>( pos ) );
        }
    }
    std::vector<int> ordered;
    ordered.reserve( kept.size() );
    std::function<void( std::vector<int> )> append_group =
    [&]( std::vector<int> group ) {
        std::stable_sort( group.begin(), group.end(),
        [&]( int lhs, int rhs ) {
            return ordered_before( key_of_index( kept[static_cast<std::size_t>( lhs )] ),
                                   key_of_index( kept[static_cast<std::size_t>( rhs )] ),
                                   query.order );
        } );
        for( const int pos : group ) {
            ordered.push_back( kept[static_cast<std::size_t>( pos )] );
            if( !children[static_cast<std::size_t>( pos )].empty() ) {
                append_group( std::move( children[static_cast<std::size_t>( pos )] ) );
            }
        }
    };
    append_group( std::move( roots ) );
    return ordered;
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
