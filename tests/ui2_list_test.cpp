#include "cata_imgui_ui2_list.h"
#include "catch/catch.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if defined( TILES )
#include <imgui.h>
#endif

namespace
{

auto even_index( size_t index ) -> bool
{
    return index % 2 == 0;
}

/// Deterministic pixel model: ASCII glyphs are 9px, CJK/fullwidth glyphs are
/// 18px. Iterates whole UTF-8 code points so CJK text is measured like the
/// game's font without depending on the test ImGui atlas.
auto fixed_text_width( const std::string &text ) -> float
{
    float width = 0.0f;
    std::size_t at = 0;
    while( at < text.size() ) {
        const auto lead = static_cast<unsigned char>( text[at] );
        std::size_t length = 1;
        if( lead >= 0xF0 ) {
            length = 4;
        } else if( lead >= 0xE0 ) {
            length = 3;
        } else if( lead >= 0xC0 ) {
            length = 2;
        }
        at = std::min( text.size(), at + length );
        width += lead < 0x80 ? 9.0f : 18.0f;
    }
    return width;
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

TEST_CASE( "ui2 list meta column keeps fixed geometry and leaves suffix callers untouched",
           "[ui2_list]" )
{
    // Fixed pixel model: ASCII 9px, CJK/fullwidth 18px. These expectations are
    // literal geometry, not a snapshot derived from the implementation.
    const ui2::list::row_cells craft_cells{
        .letter = ui2::list::letter_cell( " " ),
        .parent_marker = ui2::list::parent_marker( false ),
        .selection_mark = ui2::list::selection_mark( false, false ),
        .name = "绷带",
        .meta = "难度 2 ｜ 3 步",
    };
    const auto craft_layout =
        ui2::list::layout_row( craft_cells, 300.0f, &fixed_text_width );
    CHECK( craft_layout.letter.text == "   " );
    CHECK( craft_layout.letter.width == 27.0f );
    CHECK( craft_layout.name.x == 63.0f );
    CHECK( craft_layout.name.text == "绷带" );
    CHECK( craft_layout.name.width == 36.0f );
    CHECK_FALSE( craft_layout.name_truncated );
    CHECK( craft_layout.name.right() == 99.0f );
    CHECK( craft_layout.meta.text == "难度 2 ｜ 3 步" );
    CHECK( craft_layout.meta.width == 126.0f );
    CHECK( craft_layout.meta.x == 174.0f );
    CHECK( craft_layout.meta.right() == 300.0f );
    CHECK( craft_layout.suffix.text.empty() );
    CHECK( craft_layout.suffix.x == 300.0f );

    // A long name yields with an ellipsis to the fixed meta block.
    const ui2::list::row_cells long_name{
        .letter = craft_cells.letter,
        .parent_marker = craft_cells.parent_marker,
        .selection_mark = craft_cells.selection_mark,
        .name = "abcdefghijklmno",
        .meta = "难度 2 ｜ 3 步",
    };
    const auto long_layout =
        ui2::list::layout_row( long_name, 300.0f, &fixed_text_width );
    CHECK( long_layout.meta.x == 174.0f );
    CHECK( long_layout.name_truncated );
    CHECK( long_layout.name.text == "abcdefghij…" );
    CHECK( long_layout.name.width == 108.0f );
    CHECK( long_layout.name.right() == 171.0f );
    CHECK( long_layout.name.right() <= long_layout.meta.x + 0.01f );

    // Both optional columns stay whole, right-aligned and non-overlapping.
    const ui2::list::row_cells both_columns{
        .letter = craft_cells.letter,
        .parent_marker = craft_cells.parent_marker,
        .selection_mark = craft_cells.selection_mark,
        .name = "绷带",
        .meta = "难度 2 ｜ 3 步",
        .suffix = " ×2",
    };
    const auto both_layout =
        ui2::list::layout_row( both_columns, 300.0f, &fixed_text_width );
    CHECK( both_layout.suffix.text == " ×2" );
    CHECK( both_layout.suffix.width == 36.0f );
    CHECK( both_layout.suffix.x == 264.0f );
    CHECK( both_layout.meta.x == 138.0f );
    CHECK( both_layout.meta.right() == 264.0f );
    CHECK( both_layout.name.text == "绷带" );
    CHECK( both_layout.name.right() == 99.0f );
    CHECK( both_layout.name.right() <= both_layout.meta.x + 0.01f );
    CHECK( both_layout.meta.right() <= both_layout.suffix.x + 0.01f );

    // Empty meta preserves the pickup/container suffix-only geometry exactly.
    const ui2::list::row_cells suffix_only{
        .letter = craft_cells.letter,
        .parent_marker = craft_cells.parent_marker,
        .selection_mark = craft_cells.selection_mark,
        .name = "绷带",
        .suffix = " ×2",
    };
    const auto suffix_layout =
        ui2::list::layout_row( suffix_only, 300.0f, &fixed_text_width );
    CHECK( suffix_layout.meta.text.empty() );
    CHECK( suffix_layout.meta.x == suffix_layout.suffix.x );
    CHECK( suffix_layout.meta.width == 0.0f );
    CHECK( suffix_layout.suffix.x == 264.0f );
    CHECK( suffix_layout.name.x == 63.0f );
    CHECK( suffix_layout.name.right() == 99.0f );
    CHECK_FALSE( suffix_layout.name_truncated );
}

TEST_CASE( "ui2 list wrap keeps every code point inside the max width", "[ui2_list]" )
{
    const std::string notice =
        "容器·背包[9] ｜ 装有 3 件物品的 信使包 → 背包：拒绝搬运：超出体积上限"
        "（本批 0.01 L，已装 8.06 / 6.50 L）；物品留在原位";
    for( const float width : { 600.0f, 900.0f, 1156.0f } ) {
        const auto lines = ui2::list::wrap_text_lines( notice, width, &fixed_text_width );
        REQUIRE_FALSE( lines.empty() );
        std::string joined;
        for( const auto &line : lines ) {
            CHECK( fixed_text_width( line.text ) <= width + 0.01f );
            CHECK( line.width <= width + 0.01f );
            joined += line.text;
        }
        CHECK( joined == notice );
        CHECK( joined.ends_with( "物品留在原位" ) );
    }
}

TEST_CASE( "ui2 list viewport is safe with a zero page size", "[ui2_list]" )
{
    // A window can measure zero rows before its first layout pass. Navigation
    // must not divide by zero and must still move by one row.
    ui2::list::viewport view;
    view.maxitems = 0;

    view.prev_page( 5 );
    CHECK( view.start == 4 );
    CHECK( view.selected == 4 );

    view.next_page( 5 );
    CHECK( view.start == 0 );
    CHECK( view.selected == 0 );

    view.move_up( 5 );
    CHECK( view.selected == 4 );
    CHECK( view.start == 4 );

    view.move_down( 5 );
    CHECK( view.selected == 0 );
    CHECK( view.start == 0 );

    view.focus( 3 );
    CHECK( view.selected == 3 );
    CHECK( view.start == 3 );

    view.clamp_to_selection();
    CHECK( view.start == 3 );
    CHECK( view.visible_end( 5 ) == 4 );

    // Empty lists are no-ops rather than invalid indices.
    ui2::list::viewport empty;
    empty.maxitems = 0;
    empty.prev_page( 0 );
    CHECK( empty.start == 0 );
    empty.move_up( 0 );
    CHECK( empty.selected == 0 );
    CHECK( empty.visible_end( 0 ) == 0 );
}

TEST_CASE( "ui2 list sorting frees weight volume and count by fixed order", "[ui2_list]" )
{
    // Fixed keys, not derived from any live snapshot: ties fall back to
    // category then name and keep source order only for complete ties.
    const std::vector<ui2::list::sort_key> keys = {
        { .category = "a", .name = "b", .weight = 2_gram, .volume = 10_ml, .count = 1 },
        { .category = "a", .name = "a", .weight = 2_gram, .volume = 20_ml, .count = 3 },
        { .category = "b", .name = "c", .weight = 5_gram, .volume = 5_ml, .count = 2 },
    };
    const auto key_of = [&keys]( std::size_t index ) {
        return keys[index];
    };
    const auto all = []( std::size_t ) {
        return true;
    };

    const auto by_name = ui2::list::view_indices( keys.size(), {
        .keep = all,
        .key_of = key_of,
        .order = ui2::list::sort_order::name,
    } );
    CHECK( by_name == std::vector<int>{ 1, 0, 2 } );

    const auto by_weight = ui2::list::view_indices( keys.size(), {
        .keep = all,
        .key_of = key_of,
        .order = ui2::list::sort_order::weight,
    } );
    CHECK( by_weight == std::vector<int>{ 2, 1, 0 } );

    const auto by_volume = ui2::list::view_indices( keys.size(), {
        .keep = all,
        .key_of = key_of,
        .order = ui2::list::sort_order::volume,
    } );
    CHECK( by_volume == std::vector<int>{ 1, 0, 2 } );

    const auto by_count = ui2::list::view_indices( keys.size(), {
        .keep = all,
        .key_of = key_of,
        .order = ui2::list::sort_order::count,
    } );
    CHECK( by_count == std::vector<int>{ 1, 2, 0 } );

    // Filtering and name ordering share the same entry truly: an already
    // name-ordered source returns the exact indices filtered_indices() keeps.
    const auto keep_middle = []( std::size_t index ) {
        return index == 0 || index == 2;
    };
    const auto filtered = ui2::list::filtered_indices( keys.size(), keep_middle );
    CHECK( filtered == std::vector<int>{ 0, 2 } );
    const auto shared = ui2::list::view_indices( keys.size(), {
        .keep = keep_middle,
        .key_of = key_of,
        .order = ui2::list::sort_order::name,
    } );
    CHECK( shared == filtered );
}

TEST_CASE( "ui2 list tree sort keeps a parent ahead of its own children", "[ui2_list]" )
{
    // Rows are in storage pre-order: 0 and 3 are roots, 1/2 belong to 0 and
    // 4 belongs to 3. Sorting by name must reorder sibling groups without
    // separating a parent from its children.
    const std::vector<std::pair<ui2::list::sort_key, int>> rows = {
        { { .category = "c", .name = "b" }, -1 },
        { { .category = "c", .name = "z" }, 0 },
        { { .category = "c", .name = "a" }, 0 },
        { { .category = "c", .name = "a" }, -1 },
        { { .category = "c", .name = "m" }, 3 },
        { { .category = "c", .name = "c" }, -1 },
    };
    const auto all = []( std::size_t ) {
        return true;
    };
    const auto nonempty = [&rows]( std::size_t index ) {
        return index < rows.size();
    };
    const auto key_of = [&rows]( std::size_t index ) {
        return rows[index].first;
    };
    const auto parent_of = [&rows]( std::size_t index ) {
        return rows[index].second;
    };
    const auto ordered = ui2::list::view_indices( rows.size(), {
        .keep = all,
        .key_of = key_of,
        .order = ui2::list::sort_order::name,
        .parent_of = parent_of,
    } );
    CHECK( ordered == std::vector<int>{ 3, 4, 0, 2, 1, 5 } );

    // A child whose parent was filtered out is promoted to the root group,
    // so filtering still finds the matching item instead of dropping it.
    const auto keep_children = [&]( std::size_t index ) {
        return nonempty( index ) && ( index == 1 || index == 2 );
    };
    const auto promoted = ui2::list::view_indices( rows.size(), {
        .keep = keep_children,
        .key_of = key_of,
        .order = ui2::list::sort_order::name,
        .parent_of = parent_of,
    } );
    CHECK( promoted == std::vector<int>{ 2, 1 } );
}

TEST_CASE( "ui2 list clamp keeps focus and page valid over thirty rows", "[ui2_list]" )
{
    ui2::list::viewport view;
    view.maxitems = 10;
    view.selected = 27;
    view.start = 0;
    ui2::list::clamp_view( view, 35 );
    CHECK( view.selected == 27 );
    CHECK( view.start == 20 );

    // Shrinking the page keeps the selected row visible instead of resetting it.
    view.maxitems = 20;
    ui2::list::clamp_view( view, 35 );
    CHECK( view.selected == 27 );
    CHECK( view.start == 20 );

    // Stale selection and start are clamped when the filtered view shrinks.
    view.maxitems = 10;
    view.selected = 27;
    view.start = 20;
    ui2::list::clamp_view( view, 12 );
    CHECK( view.selected == 11 );
    CHECK( view.start == 10 );

    // Paging over 35 rows follows the shared wrap rules; the checked key is
    // owned outside the viewport so flipping pages cannot clear it.
    view.maxitems = 10;
    view.selected = 0;
    view.start = 0;
    view.next_page( 35 );
    CHECK( view.start == 10 );
    CHECK( view.selected == 10 );
    view.next_page( 35 );
    CHECK( view.start == 20 );
    view.next_page( 35 );
    CHECK( view.start == 30 );
    view.next_page( 35 );
    CHECK( view.start == 0 );
    view.prev_page( 35 );
    CHECK( view.start == 30 );
    CHECK( view.selected == 30 );
    ui2::list::clamp_view( view, 0 );
    CHECK( view.selected == 0 );
    CHECK( view.start == 0 );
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

#if defined( TILES )
namespace
{

/// Throwaway ImGui context: no renderer backend exists in the test binary, so
/// the font atlas is built by hand before NewFrame touches it.
struct list_imgui_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    list_imgui_context() {
        if( context == nullptr ) {
            return;
        }
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( 800.0f, 600.0f );
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        int width = 0;
        int height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &width, &height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~list_imgui_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    list_imgui_context( const list_imgui_context & ) = delete;
    auto operator=( const list_imgui_context & ) -> list_imgui_context & = delete;

    auto valid() const -> bool {
        return context != nullptr && font_pixels != nullptr;
    }
};

} // namespace

TEST_CASE( "ui2 list draw_row submits a real row in an ImGui frame", "[ui2_list][frame]" )
{
    list_imgui_context imgui;
    REQUIRE( imgui.valid() );

    const ui2::list::row_cells cells{
        .letter = ui2::list::letter_cell( "a" ),
        .parent_marker = ui2::list::parent_marker( false ),
        .selection_mark = ui2::list::selection_mark( true, false ),
        .name = "bandages",
    };
    const ui2::list::row_colors colors =
        ui2::list::colors_for( true, c_green, false, false, false, true );

    for( int frame = 0; frame < 2; ++frame ) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
        ImGui::SetNextWindowSize( ImVec2( 400.0f, 300.0f ) );
        ImGui::Begin( "list_row", nullptr, ImGuiWindowFlags_NoSavedSettings );
        const ui2::list::row_event event =
            ui2::list::draw_row( 0, 220.0f, true, cells, colors );
        const ImVec2 size = ImGui::GetItemRectSize();
        // Selectable pads the requested width by the style spacing; the point is
        // that the skeleton submitted a real full-width row this frame.
        CHECK( size.x >= 220.0f );
        CHECK( size.y > 0.0f );
        CHECK_FALSE( event.clicked );
        CHECK_FALSE( event.hovered );
        ImGui::End();
        ImGui::EndFrame();
    }
}

TEST_CASE( "ui2 list long name yields to the right-aligned volume column", "[ui2_list][truncation]" )
{
    const ui2::list::row_cells cells{
        .letter = ui2::list::letter_cell( " " ),
        .parent_marker = ui2::list::parent_marker( false ),
        .selection_mark = ui2::list::selection_mark( false, false ),
        .name = "装有 2 件物品的 牛仔裤（不合身）",
        .suffix = " ×1 ｜ 0.88 kg ｜ 1.00 L",
    };
    const std::string volume_tag = " ｜ 1.00 L";
    for( const float width : { 534.0f, 560.0f } ) {
        const auto layout = ui2::list::layout_row( cells, width, &fixed_text_width );
        CHECK( layout.name_truncated );
        CHECK( layout.name.text.ends_with( "…" ) );
        CHECK( layout.name.text.starts_with( "装有 2 件物品的" ) );
        CHECK( layout.name.right() <= layout.suffix.x + 0.01f );
        CHECK( layout.suffix.text == cells.suffix );
        CHECK( layout.suffix.text.ends_with( volume_tag ) );
        CHECK( layout.suffix.right() <= width + 0.01f );
        CHECK( layout.suffix.x >= layout.name.x );
        // Weight and volume stay inside the contiguous suffix, so the name
        // can never intrude on the weight column or push volume out.
        const auto weight_offset = cells.suffix.find( "0.88 kg" );
        REQUIRE( weight_offset != std::string::npos );
        const float volume_right = layout.suffix.x +
                                   fixed_text_width( cells.suffix.substr( 0, weight_offset ) ) +
                                   fixed_text_width( "0.88 kg ｜ 1.00 L" );
        CHECK( volume_right <= width + 0.01f );
    }
}

namespace
{

std::optional<ui2::list::row_layout> g_observed_row_layout;

void capture_row_layout( const ui2::list::row_layout &layout )
{
    g_observed_row_layout = layout;
}

struct row_observer_guard {
    ~row_observer_guard() {
        ui2::list::set_row_draw_observer_for_test( nullptr );
        g_observed_row_layout.reset();
    }
};

} // namespace

TEST_CASE( "ui2 list draw_row keeps the full suffix inside the row", "[ui2_list][frame][truncation]" )
{
    list_imgui_context imgui;
    REQUIRE( imgui.valid() );
    const row_observer_guard guard;
    ui2::list::set_row_draw_observer_for_test( &capture_row_layout );

    const ui2::list::row_cells cells{
        .letter = ui2::list::letter_cell( "a" ),
        .parent_marker = ui2::list::parent_marker( false ),
        .selection_mark = ui2::list::selection_mark( false, false ),
        .name = "a very long container display name that would reach past the edge",
        .suffix = " x1 | 0.88 kg | 1.00 L",
    };
    const ui2::list::row_colors colors =
        ui2::list::colors_for( false, c_green, false, false, false, false );
    const float width = 300.0f;

    ImGui::NewFrame();
    ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
    ImGui::SetNextWindowSize( ImVec2( 420.0f, 300.0f ) );
    ImGui::Begin( "list_row_suffix", nullptr, ImGuiWindowFlags_NoSavedSettings );
    const ui2::list::row_event event = ui2::list::draw_row( 0, width, false, cells, colors );
    CHECK_FALSE( event.clicked );
    ImGui::End();
    ImGui::EndFrame();

    REQUIRE( g_observed_row_layout.has_value() );
    const ui2::list::row_layout observed = *g_observed_row_layout;
    CHECK( observed.name_truncated );
    CHECK( observed.name.text.ends_with( "…" ) );
    CHECK( observed.suffix.text == cells.suffix );
    CHECK( observed.suffix.text.ends_with( "| 1.00 L" ) );
    CHECK( observed.suffix.right() <= width + 0.01f );
    CHECK( observed.name.right() <= observed.suffix.x + 0.01f );
}
#endif
