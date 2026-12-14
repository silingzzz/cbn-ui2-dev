#include "cata_imgui_ui2_text.h"
#include "catch/catch.hpp"

#include <string>

#include "item.h"

TEST_CASE( "ui2 plain text drops item colour markup", "[ui2][aim][trade][ui]" )
{
    // item::tname() and item::display_name() embed <color_*> tags for damage
    // bars, dirt levels and mod suffixes. The aim ground pane, the map hover
    // card, the vehicle cargo list and the trade panel all draw names through
    // ui2::plain_text, so the one entry has to leave no tag behind; otherwise
    // the panel shows the markup as text.
    const std::string raw = "<color_c_red>bleeding</color> <color_c_light_red>rag</color>";
    const std::string plain = ui2::plain_text( raw );
    CHECK( plain.find( "<color_" ) == std::string::npos );
    CHECK( plain.find( "</color>" ) == std::string::npos );
    CHECK( plain == "bleeding rag" );

    item it( "rock" );
    it.set_var( "name", raw );
    REQUIRE( it.tname().find( "<color_" ) != std::string::npos );

    // Ground pane input (tname) and trade panel input (display_name) converge
    // on the same plain result instead of each stripping tags its own way.
    const std::string ground_row = ui2::plain_text( it.tname() );
    const std::string trade_row = ui2::plain_text( it.display_name() );
    CHECK( ground_row.find( "<color_" ) == std::string::npos );
    CHECK( trade_row.find( "<color_" ) == std::string::npos );
    CHECK( ground_row == "bleeding rag" );
    CHECK( trade_row.starts_with( ground_row ) );
    // The cargo list stores a plain name and its draw site passes that stored
    // value back through the entry, so the entry must be idempotent.
    CHECK( ui2::plain_text( ground_row ) == ground_row );
}
