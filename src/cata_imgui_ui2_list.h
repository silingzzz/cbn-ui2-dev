#pragma once
#ifndef CATA_SRC_CATA_IMGUI_UI2_LIST_H
#define CATA_SRC_CATA_IMGUI_UI2_LIST_H

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "color.h"
#include "units.h"

#if defined( TILES )
// Only declared here: including imgui.h from this widely used header would put
// it after the game's DebugLog macro, which breaks ImGui's own DebugLog
// declaration in unrelated translation units.
struct ImVec4;
#endif

namespace ui2
{
namespace list
{

/// Focus and page state of a list window. Display positions address the
/// filtered view; the underlying rows are never reordered.
struct viewport {
    /// The focused display row.
    int selected = 0;
    /// The first visible display row.
    int start = 0;
    /// Rows per page.
    int maxitems = 0;

    auto prev_page( size_t total ) -> void;
    auto next_page( size_t total ) -> void;
    auto move_up( size_t total ) -> void;
    auto move_down( size_t total ) -> void;
    /// Focus `display` and scroll its page into view.
    auto focus( int display ) -> void;
    /// Clamp the first visible row after the window was resized.
    auto clamp_to_selection() -> void;
    /// Exclusive end of the visible window for `total` rows.
    auto visible_end( size_t total ) const -> int;
};

/// Display position -> source row index, in source order. `keep` decides what
/// belongs to the view.
auto filtered_indices( size_t count, const std::function<bool( size_t )> &keep )
-> std::vector<int>;

/// Identity view over every source row.
auto all_indices( size_t count ) -> std::vector<int>;

/// True when `display` addresses a row in `indices`.
auto valid( const std::vector<int> &indices, int display ) -> bool;

/// Source row index at `display`, or -1 when the display position is invalid.
auto true_index( const std::vector<int> &indices, int display ) -> int;

/// Put the focus back on the first row after the view was rebuilt.
auto reset_view( viewport &view ) -> void;

/// Keep the focus and page inside `total` rows after a rebuild or resize.
auto clamp_view( viewport &view, size_t total ) -> void;

/// Sort vocabulary shared by every ui2 list.
enum class sort_order {
    name = 0,
    weight,
    volume,
    count,
};

/// The comparable projection of one row into the shared list order. Only the
/// primary field for `sort_order` is compared; ties fall back to category and
/// name, and stable_sort keeps source order for complete ties.
struct sort_key {
    std::string category;
    std::string name;
    units::mass weight = 0_gram;
    units::volume volume = 0_ml;
    int count = 0;
};

/// Shared primary ordering: weight/volume/count descending, then category and
/// name ascending. `sort_order::name` orders by category and name only.
auto ordered_before( const sort_key &lhs, const sort_key &rhs, sort_order order ) -> bool;

/// Stable-sort display positions source rows by the shared order.
auto sorted_indices( std::vector<int> indices,
                     const std::function<sort_key( int )> &key_of,
                     sort_order order ) -> std::vector<int>;

/// Filter + sort query consumed by every list panel.
struct view_query {
    std::function<bool( size_t )> keep;
    std::function<sort_key( size_t )> key_of;
    sort_order order = sort_order::name;
    /// Optional containment: parent source row index, or -1 for a root row.
    /// When set, siblings share one sorted group under their surviving parent
    /// so a parent row always stays followed by its own children.
    std::function<int( size_t )> parent_of;
};

/// The shared list entry: source rows kept by filter and ordered by sort order.
auto view_indices( size_t count, const view_query &query ) -> std::vector<int>;

/// The fixed cells of a row skeleton. The owner fills them from its own model.
struct row_cells {
    /// Hotkey cell, padded to the legacy 3-column width.
    std::string letter;
    /// Parent marker: "\\" for a child row, " " for a root row.
    std::string parent_marker;
    /// Selection mark: "# " counted pick, "+ " whole pick, "- " unpicked.
    std::string selection_mark;
    /// Name with color tags already stripped.
    std::string name;
    /// Optional fixed column drawn immediately after the name and before
    /// suffix, e.g. recipe difficulty/steps. Left empty by every caller that
    /// only needs the original name + suffix row.
    std::string meta;
    /// Optional trailing columns such as count/weight/volume. They are drawn
    /// right-aligned and kept whole, so a long name is ellipsized instead of
    /// pushing them past the row edge.
    std::string suffix;
};

/// Pixel width of one rendered string. Production passes ImGui's font
/// measurement; tests can pass a deterministic model.
using text_measure = std::function<float( const std::string & )>;

/// One rendered line produced by the shared wrapper.
struct text_line {
    std::string text;
    float width = 0.0f;
};

/// Split `text` into lines whose measured width does not exceed `max_width`.
/// UTF-8 code points are never split; joining the lines restores `text`.
auto wrap_text_lines( const std::string &text, float max_width, const text_measure &measure )
-> std::vector<text_line>;

auto letter_cell( const std::string &label ) -> std::string;
auto parent_marker( bool has_parent ) -> std::string;
auto selection_mark( bool picked, bool counted ) -> std::string;

/// Colors of the row skeleton before mapping ncurses pairs to ImGui. An empty
/// optional means "the caller's default text color".
struct row_colors {
    nc_color letter = c_white;
    std::optional<nc_color> parent_marker;
    std::optional<nc_color> selection_mark;
};

/// Focused rows hilite the item color, a child marker follows its parent's
/// state, and a picked row marks in light blue.
auto colors_for( bool focused, nc_color item_color, bool has_parent,
                 bool parent_picked, bool parent_all_children_picked,
                 bool picked ) -> row_colors;

#if defined( TILES )
/// One laid-out text span relative to the row's left edge.
struct row_text_span {
    std::string text;
    float x = 0.0f;
    float width = 0.0f;
    auto right() const -> float {
        return x + width;
    }
};

/// The exact segments and geometry used to draw one row. `suffix` stays whole
/// and right-aligned; `name` is shortened with an ellipsis when it would
/// collide with it.
struct row_layout {
    row_text_span letter;
    row_text_span parent_marker;
    row_text_span selection_mark;
    row_text_span spacer;
    row_text_span name;
    /// Optional fixed column between name and suffix (empty for old callers).
    row_text_span meta;
    row_text_span suffix;
    float row_width = 0.0f;
    bool name_truncated = false;
};

/// Compute the row geometry before drawing. Exposed so tests can assert the
/// full suffix text and that no span leaves the row.
auto layout_row( const row_cells &cells, float width, const text_measure &measure ) -> row_layout;

/// What the caller must do after drawing a row.
struct row_event {
    bool clicked = false;
    bool hovered = false;
};

/// Draw one row through the shared skeleton. The caller owns the click/hover
/// effect; this only reports it.
auto draw_row( int display, float width, bool focused, const row_cells &cells,
               const row_colors &colors ) -> row_event;

/// Test hook: observe the exact layout draw_row submits to the draw list.
using row_draw_observer = void ( * )( const row_layout & );
void set_row_draw_observer_for_test( row_draw_observer observer );

/// Curses color mapped back to the RGB the legacy window would have shown.
/// Shared by every ImGui list so the palette conversion lives in one place.
auto imgui_color( const nc_color &color ) -> ImVec4;

/// The caller's default text color, used for unstyled segments.
auto imgui_text_color() -> ImVec4;
#endif

} // namespace list
} // namespace ui2

#endif // CATA_SRC_CATA_IMGUI_UI2_LIST_H
