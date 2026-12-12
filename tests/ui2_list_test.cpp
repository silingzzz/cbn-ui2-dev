#include "cata_imgui_ui2_list.h"
#include "catch/catch.hpp"

#include <optional>
#include <string>
#include <vector>

namespace
{

auto even_index( size_t index ) -> bool
{
    return index % 2 == 0;
}

} // namespace

TEST_CASE( "ui2 list filter keeps source order and skips non-matches", "[ui2_list]" )
{
    const auto filtered = ui2::list::filtered_indices( 6, &even_index );
    CHECK( filtered == std::vector<int>{ 0, 2, 4 } );

    const auto all = ui2::list::filtered_indices( 4, []( size_t ) {
        return true;
    } );
    CHECK( all == std::vector<int>{ 0, 1, 2, 3 } );

    const auto none = ui2::list::filtered_indices( 3, []( size_t ) {
        return false;
    } );
    CHECK( none.empty() );

    CHECK( ui2::list::all_indices( 3 ) == std::vector<int>{ 0, 1, 2 } );
}

TEST_CASE( "ui2 list display positions resolve through the filtered view", "[ui2_list]" )
{
    const auto view = ui2::list::filtered_indices( 6, &even_index );
    CHECK( ui2::list::valid( view, 0 ) );
    CHECK( ui2::list::valid( view, 2 ) );
    CHECK_FALSE( ui2::list::valid( view, 3 ) );
    CHECK_FALSE( ui2::list::valid( view, -1 ) );

    CHECK( ui2::list::true_index( view, 0 ) == 0 );
    CHECK( ui2::list::true_index( view, 2 ) == 4 );
    CHECK( ui2::list::true_index( view, 3 ) == -1 );
    CHECK( ui2::list::true_index( view, -1 ) == -1 );
}

TEST_CASE( "ui2 list viewport keeps the legacy page and wrap rules", "[ui2_list]" )
{
    ui2::list::viewport view;
    view.maxitems = 10;

    view.prev_page( 25 );
    CHECK( view.start == 20 );
    CHECK( view.selected == 20 );

    view.next_page( 25 );
    CHECK( view.start == 0 );
    CHECK( view.selected == 0 );

    view.next_page( 25 );
    CHECK( view.start == 10 );
    view.next_page( 25 );
    CHECK( view.start == 20 );
    view.next_page( 25 );
    CHECK( view.start == 0 );

    view.start = 10;
    view.prev_page( 25 );
    CHECK( view.start == 0 );

    view.start = 0;
    view.selected = 0;
    view.move_up( 25 );
    CHECK( view.selected == 24 );
    CHECK( view.start == 20 );

    view.move_down( 25 );
    CHECK( view.selected == 0 );
    CHECK( view.start == 0 );

    view.selected = 9;
    view.start = 0;
    view.move_down( 25 );
    CHECK( view.selected == 10 );
    CHECK( view.start == 10 );

    view.move_up( 25 );
    CHECK( view.selected == 9 );
    CHECK( view.start == 0 );

    view.selected = 13;
    view.start = 0;
    view.clamp_to_selection();
    CHECK( view.start == 10 );
}

TEST_CASE( "ui2 list focus and visible window cover the current page", "[ui2_list]" )
{
    ui2::list::viewport view;
    view.maxitems = 10;
    view.focus( 13 );
    CHECK( view.selected == 13 );
    CHECK( view.start == 10 );

    CHECK( view.visible_end( 25 ) == 20 );
    CHECK( view.visible_end( 17 ) == 17 );

    ui2::list::reset_view( view );
    CHECK( view.selected == 0 );
    CHECK( view.start == 0 );
}

TEST_CASE( "ui2 list row cells keep the legacy fixed layout", "[ui2_list]" )
{
    CHECK( ui2::list::letter_cell( "a" ) == "a  " );
    CHECK( ui2::list::letter_cell( "`aa" ) == "`aa" );
    CHECK( ui2::list::letter_cell( "`a" ) == "`a " );

    CHECK( ui2::list::parent_marker( true ) == "\\" );
    CHECK( ui2::list::parent_marker( false ) == " " );

    CHECK( ui2::list::selection_mark( true, false ) == "+ " );
    CHECK( ui2::list::selection_mark( true, true ) == "# " );
    CHECK( ui2::list::selection_mark( false, false ) == "- " );
}

TEST_CASE( "ui2 list row colors follow focus, parent and pick state", "[ui2_list]" )
{
    const auto focused = ui2::list::colors_for( true, c_green, false, false, false,
                          false );
    CHECK( focused.letter == hilite( c_white ) );
    CHECK_FALSE( focused.parent_marker.has_value() );
    CHECK_FALSE( focused.selection_mark.has_value() );

    const auto plain = ui2::list::colors_for( false, c_green, false, false, false,
                        false );
    CHECK( plain.letter == c_green );

    const auto parent_open = ui2::list::colors_for( false, c_green, true, true, false,
                             false );
    CHECK( parent_open.parent_marker.has_value() );
    CHECK( *parent_open.parent_marker == c_yellow );

    const auto parent_done = ui2::list::colors_for( false, c_green, true, true, true,
                             true );
    CHECK( parent_done.parent_marker.has_value() );
    CHECK( *parent_done.parent_marker == c_light_blue );
    CHECK( parent_done.selection_mark.has_value() );
    CHECK( *parent_done.selection_mark == c_light_blue );

    const auto parent_unpicked = ui2::list::colors_for( false, c_green, true, false,
                                  false, false );
    CHECK( parent_unpicked.parent_marker.has_value() );
    CHECK( *parent_unpicked.parent_marker == c_dark_gray );
}
