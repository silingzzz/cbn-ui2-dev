#pragma once

#include <list>
#include <optional>
#include <string>
#include <vector>

#include "item_stack.h"
#include "units.h"

class Character;
class item;

namespace pickup
{

/// Where the rows of a pickup menu came from.
enum class pickup_source : int {
    ground = 0,
    cargo,
};

/// One displayed row of the pickup menu: a stack of items plus its selection state.
struct pickup_row {
    std::list<item_stack::iterator> stack;
    bool pick = false;
    /// nullopt means the whole stack, non-nullopt is an explicit quantity.
    std::optional<int> count;
    std::optional<size_t> parent;
    std::vector<size_t> children;
    bool all_children_picked = false;
};

/// What one row shows, independent of terminal drawing.
///
/// This is the row snapshot the UI is expected to render. Everything the
/// legacy window needs (letter, name, quantity marker, parent marker, actions)
/// is computed here so it can be locked down by tests.
struct pickup_row_snapshot {
    std::string letter;
    std::string name;
    pickup_source source = pickup_source::ground;
    std::optional<int> quantity;
    bool picked = false;
    bool counted = false;
    bool has_parent = false;
    bool parent_picked = false;
    bool parent_all_children_picked = false;
    bool wearable = false;
    bool wieldable = false;
};

/// The pool of single-character hotkeys pickup rows are addressed by.
class pickup_hotkeys
{
    public:
        explicit pickup_hotkeys( std::string chars );

        auto chars() const -> const std::string &;
        /// Updates the pool, e.g. after the player rebinds keys in this screen.
        auto set_chars( std::string chars ) -> void;

        /// The letter shown for the row at display position `index`:
        /// one character, a "`xy" two-character code, or a single space.
        auto label( size_t index ) const -> std::string;
        /// Position in the pool addressed by a single typed character, or -1.
        auto index_for_char( char c ) const -> int;
        /// Position in the pool addressed by a two-character code, or -1.
        auto index_for_two_chars( char first, char second ) const -> int;

    private:
        std::string chars_;
};

struct pickup_prediction {
    units::mass weight = 0_gram;
    units::volume volume = 0_ml;
};

/// One item to pick up together with the number of charges taken from it.
struct pickup_pick_value {
    item_stack::iterator iter;
    int quantity = 0;
};

/// Paging state of the pickup list (Tab / PgUp / PgDn / arrows).
struct pickup_viewport {
    int selected = 0;
    int start = 0;
    int maxitems = 0;

    auto prev_page( size_t total ) -> void;
    auto next_page( size_t total ) -> void;
    auto move_up( size_t total ) -> void;
    auto move_down( size_t total ) -> void;
    /// Clamp the first visible row after the window was resized.
    auto clamp_to_selection() -> void;
};

/// Pure model of the pickup menu: rows, letters, selection, load prediction and
/// the final list of items to pick up. It must not draw or read input.
class pickup_menu_model
{
    public:
        pickup_menu_model( std::vector<std::list<item_stack::iterator>> stacked,
                           pickup_hotkeys hotkeys, pickup_source source );

        auto rows() const -> const std::vector<pickup_row> &;
        auto row( size_t index ) const -> const pickup_row &;
        auto row( size_t index ) -> pickup_row &;
        auto size() const -> size_t;
        auto empty() const -> bool;
        auto source() const -> pickup_source;
        auto hotkeys() const -> const pickup_hotkeys &;
        auto set_hotkeys( std::string chars ) -> void;

        auto snapshot( const Character &who, bool item_symbols, size_t index ) const
        -> pickup_row_snapshot;
        auto snapshots( const Character &who, bool item_symbols ) const
        -> std::vector<pickup_row_snapshot>;
        /// The name shown on a row, including money, stack count, symbol and theft marker.
        auto row_name( const Character &who, size_t index, bool item_symbols ) const -> std::string;
        /// Front item of the row.
        auto front_item( size_t index ) const -> const item &;

        /// True while the player has typed a numeric quantity prefix.
        auto has_quantity_input() const -> bool;
        auto quantity_input() const -> int;
        /// Feed one typed decimal digit into the quantity prefix.
        auto accumulate_digit( char digit ) -> bool;
        auto reset_quantity_input() -> void;

        auto set_picked( size_t index, bool picked ) -> void;
        auto any_picked() const -> bool;

        enum class toggle_mode : int {
            flip = 0,
            mark,
            unmark,
        };
        /// Toggle a row and propagate the selection to its children and parent.
        auto toggle_row( size_t index, toggle_mode mode ) -> void;
        /// Mark every row in `matches`; when all rows were already picked, clear everything.
        auto select_all( const std::vector<int> &matches ) -> void;

        auto prediction( const Character &who ) const -> pickup_prediction;
        auto commit_plan() const -> std::vector<pickup_pick_value>;

    private:
        std::vector<pickup_row> rows_;
        pickup_hotkeys hotkeys_;
        pickup_source source_;
        std::optional<int> quantity_input_;
};

/// True when the caller may skip the menu and pick a single stack directly.
auto within_min_quick_path( size_t item_count, int min ) -> bool;

/// Row front item followed by the front items of all its children, in order.
auto direct_action_items( const pickup_menu_model &model, size_t index ) -> std::vector<item *>;

} // namespace pickup
