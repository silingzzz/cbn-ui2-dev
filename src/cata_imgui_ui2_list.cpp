#if defined( TILES )
#include <imgui.h>
#endif

#include "cata_imgui_ui2_list.h"

#include <algorithm>
#include <ranges>
#include <string_view>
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

/// Byte length of the UTF-8 code point starting at `at`, clamped to the string.
auto utf8_codepoint_length( std::string_view text, std::size_t at ) -> std::size_t
{
    if( at >= text.size() ) {
        return 0;
    }
    const auto lead = static_cast<unsigned char>( text[at] );
    if( lead < 0x80 ) {
        return 1;
    }
    if( ( lead & 0xE0 ) == 0xC0 ) {
        return std::min<std::size_t>( 2, text.size() - at );
    }
    if( ( lead & 0xF0 ) == 0xE0 ) {
        return std::min<std::size_t>( 3, text.size() - at );
    }
    if( ( lead & 0xF8 ) == 0xF0 ) {
        return std::min<std::size_t>( 4, text.size() - at );
    }
    return 1;
}

auto measured_width( const std::string &text, const text_measure &measure ) -> float
{
    return measure ? measure( text ) : 0.0f;
}

/// Shortest ellipsized prefix of `text` that fits in `max_width`.
auto ellipsize_to_width( const std::string &text, float max_width,
                         const text_measure &measure ) -> std::string
{
    constexpr std::string_view ellipsis = "…";
    if( max_width <= 0.0f ) {
        return {};
    }
    if( measured_width( text, measure ) <= max_width ) {
        return text;
    }
    const float ellipsis_width = measured_width( std::string( ellipsis ), measure );
    if( ellipsis_width > max_width ) {
        return {};
    }
    std::size_t cut = 0;
    std::size_t at = 0;
    while( at < text.size() ) {
        const std::size_t next = at + utf8_codepoint_length( text, at );
        if( measured_width( text.substr( 0, next ), measure ) + ellipsis_width > max_width ) {
            break;
        }
        cut = next;
        at = next;
    }
    return text.substr( 0, cut ) + std::string( ellipsis );
}

} // namespace

auto wrap_text_lines( const std::string &text, float max_width,
                      const text_measure &measure ) -> std::vector<text_line>
{
    std::vector<text_line> lines;
    if( text.empty() ) {
        lines.push_back( { .text = "", .width = 0.0f } );
        return lines;
    }
    if( max_width <= 0.0f || !measure ) {
        lines.push_back( { .text = text, .width = measured_width( text, measure ) } );
        return lines;
    }
    std::string current;
    std::size_t at = 0;
    while( at < text.size() ) {
        const std::size_t length = utf8_codepoint_length( text, at );
        const std::string candidate = current + text.substr( at, length );
        if( current.empty() || measure( candidate ) <= max_width ) {
            current = candidate;
            at += length;
        } else {
            lines.push_back( { .text = current, .width = measure( current ) } );
            current.clear();
        }
    }
    if( !current.empty() ) {
        lines.push_back( { .text = current, .width = measure( current ) } );
    }
    return lines;
}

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
namespace
{

void ( *g_row_draw_observer )( const row_layout & ) = nullptr;

auto measure_imgui_text( const std::string &text ) -> float
{
    return ImGui::CalcTextSize( text.c_str() ).x;
}

} // namespace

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

auto layout_row( const row_cells &cells, float width, const text_measure &measure ) -> row_layout
{
    row_layout layout;
    layout.row_width = width;
    float x = 0.0f;
    const auto place = [&x, &measure]( std::string text ) -> row_text_span {
        row_text_span span;
        span.text = std::move( text );
        span.x = x;
        span.width = measured_width( span.text, measure );
        x += span.width;
        return span;
    };
    layout.letter = place( cells.letter );
    layout.parent_marker = place( cells.parent_marker );
    layout.selection_mark = place( cells.selection_mark );
    layout.spacer = place( " " );
    const float name_x = x;
    // Keep the existing suffix geometry bit-for-bit when meta is empty: suffix
    // still occupies the far right and the name yields to it. Meta, when set,
    // claims its own whole right-aligned block immediately before that suffix.
    float detail_x = width;
    if( !cells.suffix.empty() ) {
        const float suffix_width = measured_width( cells.suffix, measure );
        layout.suffix.text = cells.suffix;
        layout.suffix.width = suffix_width;
        layout.suffix.x = std::max( name_x, width - suffix_width );
        detail_x = layout.suffix.x;
    } else {
        layout.suffix.x = width;
    }
    if( !cells.meta.empty() ) {
        const float meta_width = measured_width( cells.meta, measure );
        layout.meta.text = cells.meta;
        layout.meta.width = meta_width;
        layout.meta.x = std::max( name_x, detail_x - meta_width );
        detail_x = layout.meta.x;
    } else {
        layout.meta.x = detail_x;
    }
    const float name_limit = std::max( 0.0f, detail_x - name_x );
    layout.name.text = ellipsize_to_width( cells.name, name_limit, measure );
    layout.name.width = measured_width( layout.name.text, measure );
    layout.name.x = name_x;
    layout.name_truncated = layout.name.text != cells.name;
    return layout;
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
    const row_layout layout = layout_row( cells, width, &measure_imgui_text );
    if( g_row_draw_observer != nullptr ) {
        g_row_draw_observer( layout );
    }
    // Colored segments keep the legacy cues: item color, hilited selected row,
    // parent marker state, picked mark and red theft `!`.
    const auto draw_list = ImGui::GetWindowDrawList();
    const auto draw_segment = [&]( const ImVec4 &color, const row_text_span &span ) {
        if( span.text.empty() ) {
            return;
        }
        draw_list->AddText( ImVec2( row_pos.x + span.x, row_pos.y ),
                            ImGui::ColorConvertFloat4ToU32( color ), span.text.c_str() );
    };
    const auto default_color = imgui_text_color();
    const auto letter_color = imgui_color( colors.letter );
    draw_segment( letter_color, layout.letter );
    draw_segment( colors.parent_marker ? imgui_color( *colors.parent_marker ) :
                  default_color, layout.parent_marker );
    draw_segment( colors.selection_mark ? imgui_color( *colors.selection_mark ) :
                  default_color, layout.selection_mark );
    draw_segment( default_color, layout.spacer );
    if( layout.name.text.starts_with( "! " ) ) {
        const float bang_width = ImGui::CalcTextSize( "! " ).x;
        draw_list->AddText( ImVec2( row_pos.x + layout.name.x, row_pos.y ),
                            ImGui::ColorConvertFloat4ToU32( imgui_color( c_light_red ) ), "! " );
        if( layout.name.text.size() > 2 ) {
            draw_list->AddText( ImVec2( row_pos.x + layout.name.x + bang_width, row_pos.y ),
                                ImGui::ColorConvertFloat4ToU32( letter_color ),
                                layout.name.text.substr( 2 ).c_str() );
        }
    } else {
        draw_segment( letter_color, layout.name );
    }
    draw_segment( default_color, layout.meta );
    draw_segment( letter_color, layout.suffix );
    ImGui::PopID();
    return event;
}

void set_row_draw_observer_for_test( row_draw_observer observer )
{
    g_row_draw_observer = observer;
}
#endif

} // namespace list
} // namespace ui2
