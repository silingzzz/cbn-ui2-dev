#include "pickup.h"

#include "pickup_menu.h"

#if defined( TILES )
#include "cata_imgui_ui2_pickup.h"
#include "cata_imgui_ui2_shell.h"
#endif

#include "activity_actor.h"
#include "activity_actor_definitions.h"
#include "auto_pickup.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "character.h"
#include "color.h"
#include "coordinates.h"
#include "cursesdef.h"
#include "cursesport.h"
#include "debug.h"
#include "drop_token.h"
#include "enums.h"
#include "faction.h"
#include "game.h"
#include "input.h"
#include "int_id.h"
#include "item.h"
#include "item_contents.h"
#include "item_search.h"
#include "item_stack.h"
#include "json.h"
#include "line.h"
#include "make_static.h"
#include "map/map.h"
#include "map/map_selector.h"
#include "map/mapdata.h"
#include "messages.h"
#include "options.h"
#include "output.h"
#include "overmap/overmapbuffer.h"
#include "panels.h"
#include "pickup_token.h"
#include "player.h"
#include "player_activity.h"
#include "point.h"
#include "popup.h"
#include "ret_val.h"
#include "rot.h"
#include "string_formatter.h"
#include "string_input_popup.h"
#include "string_utils.h"
#include "translations.h"
#include "type_id.h"
#include "ui.h"
#include "ui_manager.h"
#include "units.h"
#include "units_utility.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vehicle_selector.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

static const trait_id trait_DEBUG_STORAGE( "DEBUG_STORAGE" );

using item_count = std::pair<item *, int>;
using pickup_map = std::map<std::string, item_count>;

static void show_pickup_message( const pickup_map &mapPickup );
static std::optional<tripoint_abs_omt> get_note_pos_from_item( const item &it );
static void maybe_remove_favorite_drop_note( const tripoint_abs_omt &note_pos,
        const std::string &item_name );

auto pickup::all_hotkey_chars() -> const std::string &
{
    static const std::string chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ:;";
    return chars;
}

auto pickup::register_actions( input_context &ctxt ) -> void
{
    ctxt.register_action( "UP" );
    ctxt.register_action( "DOWN" );
    ctxt.register_action( "RIGHT" );
    ctxt.register_action( "LEFT" );
    ctxt.register_action( "NEXT_TAB", to_translation( "Next page" ) );
    ctxt.register_action( "PREV_TAB", to_translation( "Previous page" ) );
    ctxt.register_action( "SCROLL_UP" );
    ctxt.register_action( "SCROLL_DOWN" );
    ctxt.register_action( "MOUSE_MOVE" );
    ctxt.register_action( "SELECT" );
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "SELECT_ALL" );
    ctxt.register_action( "QUIT", to_translation( "Cancel" ) );
    ctxt.register_action( "ANY_INPUT" );
    ctxt.register_action( "HELP_KEYBINDINGS" );
    ctxt.register_action( "FILTER" );
    ctxt.register_action( "WEAR", to_translation( "Wear" ) );
    ctxt.register_action( "WIELD", to_translation( "Wield" ) );
#if defined(__ANDROID__)
    ctxt.allow_text_entry = true; // allow user to specify pickup amount
#endif
}

auto pickup::uses_imgui_panel() -> bool
{
#if defined( TILES )
    return ui2::pickup_panel::available();
#else
    return false;
#endif
}

#if defined( TILES )
auto pickup::try_open_imgui_panel( const imgui_panel_request &request ) -> bool
{
    if( !request.panel_available ) {
        return false;
    }
    // The gate passed, so the overlay is the pickup screen now. Raising it here
    // keeps the decision and its effect together; open() only builds state.
    ui2::shell::open_standalone( ui2::shell::panel::pickup );
    const auto items_h = std::min( 25, TERMY / 2 );
    const auto border_rows = 3;
    const auto max_rows = TERMY - ( items_h + border_rows );
    return ui2::pickup_panel::open( {
        .rows = request.rows,
        .source = request.source,
        .rows_per_page = clamp<int>( static_cast<int>( request.rows.size() ), 9, max_rows ),
        .starting_pos = request.starting_pos,
    } );
}
#endif

static bool select_autopickup_items( const std::vector<std::list<item_stack::iterator>> &here,
                                     pickup::pickup_menu_model &menu )
{
    bool found_something = false;

    //Loop through Items lowest Volume first
    bool do_pickup = false;

    for( size_t rounded_volume = 0, num_checked = 0; num_checked < here.size(); rounded_volume++ ) {
        for( size_t i = 0; i < here.size(); i++ ) {
            do_pickup = false;
            item *begin = *here[i].front();
            if( begin->volume() / units::legacy_volume_factor == static_cast<int>( rounded_volume ) ) {
                num_checked++;
                const std::string item_name = begin->tname( 1, false );

                //Check the Pickup Rules
                if( get_auto_pickup().check_item( item_name ) == RULE_WHITELISTED ) {
                    do_pickup = true;
                } else if( begin->is_container() && !begin->is_container_empty() &&
                           get_auto_pickup().check_item( begin->get_contained().tname( 1, false ) ) == RULE_WHITELISTED ) {
                    do_pickup = true;
                } else if( get_auto_pickup().check_item( item_name ) != RULE_BLACKLISTED ) {
                    //No prematched pickup rule found
                    //check rules in more detail
                    get_auto_pickup().create_rule( begin );

                    if( get_auto_pickup().check_item( item_name ) == RULE_WHITELISTED ) {
                        do_pickup = true;
                    }
                }

                //Auto Pickup all items with Volume <= AUTO_PICKUP_VOL_LIMIT * 50 and Weight <= AUTO_PICKUP_ZERO * 50
                //items will either be in the autopickup list ("true") or unmatched ("")
                if( !do_pickup ) {
                    int weight_limit = get_option<int>( "AUTO_PICKUP_WEIGHT_LIMIT" );
                    int volume_limit = get_option<int>( "AUTO_PICKUP_VOL_LIMIT" );
                    if( weight_limit && volume_limit ) {
                        if( begin->volume() <= units::from_milliliter( volume_limit * 50 ) &&
                            begin->weight() <= weight_limit * 50_gram &&
                            get_auto_pickup().check_item( item_name ) != RULE_BLACKLISTED ) {
                            do_pickup = true;
                        }
                    }
                }
            }

            if( do_pickup ) {
                menu.set_picked( i, true );
                found_something = true;
            }
        }
    }
    return found_something;
}

enum pickup_answer : int {
    CANCEL = -1,
    WIELD,
    WEAR,
    SPILL,
    EMPTY,
    STASH,
    NUM_ANSWERS
};

struct pick_one_up_options {
    pickup::pick_drop_selection &selection;
    bool &got_water;
    bool &offered_swap;
    pickup_map &map_pickup;
    bool autopickup = false;
    std::optional<pickup_answer> preferred_option;
};

static pickup_answer handle_problematic_pickup( const item &it, bool &offered_swap,
        bool has_children, const std::string &explain )
{
    if( offered_swap ) {
        return CANCEL;
    }

    player &u = g->u;

    uilist amenu;

    amenu.text = explain;

    offered_swap = true;
    // TODO: Gray out if not enough hands
    // TODO: Calculate required hands vs freed hands
    if( it.is_armor() ) {
        amenu.addentry( WEAR, u.can_wear( it ).success(), 'W', _( "Wear %s" ), it.display_name() );
    }
    if( u.is_armed() ) {
        amenu.addentry( WIELD, !u.primary_weapon().has_flag( STATIC( flag_id( "NO_UNWIELD" ) ) ), 'w',
                        _( "Dispose of %s and wield %s" ), u.primary_weapon().display_name(),
                        it.display_name() );
    } else {
        amenu.addentry( WIELD, true, 'w', _( "Wield %s" ), it.display_name() );
    }
    if( has_children ) {
        // TODO: Fix problematic pickup due to child weight when parent alone is also too heavy
        // Maybe-TODO: A short summary of contained items
        amenu.addentry( EMPTY, u.can_pick_volume( it ), 'e', _( "Pick up just %s, without contents" ),
                        it.display_name() );
    }
    if( it.is_bucket_nonempty() ) {
        amenu.addentry( SPILL, u.can_pick_volume( it ), 's', _( "Spill %s, then pick up %s" ),
                        it.contents.front().tname(), it.display_name() );
    }

    amenu.query();
    int choice = amenu.ret;

    if( choice <= CANCEL || choice >= NUM_ANSWERS ) {
        return CANCEL;
    }

    return static_cast<pickup_answer>( choice );
}

bool pickup::query_thief()
{
    player &u = g->u;
    const bool force_uc = get_option<bool>( "FORCE_CAPITAL_YN" );
    const auto &allow_key = force_uc ? input_context::disallow_lower_case
                            : input_context::allow_all_keys;
    std::string answer = query_popup()
                         .allow_cancel( false )
                         .context( "YES_NO_ALWAYS_NEVER" )
                         .message( "%s", force_uc
                                   ? _( "Picking up this item will be considered stealing, continue?  (Case sensitive)" )
                                   : _( "Picking up this item will be considered stealing, continue?" ) )
                         .option( "YES", allow_key ) // yes, steal all items in this location that is selected
                         .option( "NO", allow_key ) // no, pick up only what is free
                         .option( "ALWAYS", allow_key ) // Yes, steal all items and stop asking me this question
                         .option( "NEVER", allow_key ) // no, only grab free item and never ask me again
                         .cursor( 1 ) // default to the second option `NO`
                         .query()
                         .action; // retrieve the input action
    if( answer == "YES" ) {
        u.set_value( "THIEF_MODE", "THIEF_STEAL" );
        u.set_value( "THIEF_MODE_KEEP", "NO" );
        return true;
    } else if( answer == "NO" ) {
        u.set_value( "THIEF_MODE", "THIEF_HONEST" );
        u.set_value( "THIEF_MODE_KEEP", "NO" );
        return false;
    } else if( answer == "ALWAYS" ) {
        u.set_value( "THIEF_MODE", "THIEF_STEAL" );
        u.set_value( "THIEF_MODE_KEEP", "YES" );
        return true;
    } else if( answer == "NEVER" ) {
        u.set_value( "THIEF_MODE", "THIEF_HONEST" );
        u.set_value( "THIEF_MODE_KEEP", "YES" );
        return false;
    } else {
        // error
        debugmsg( "Not a valid option [ %s ]", answer );
    }
    return false;
}

// Returns false if pickup caused a prompt and the player selected to cancel pickup
static auto pick_one_up( const pick_one_up_options &opts ) -> bool
{
    auto &selection = opts.selection;
    auto &got_water = opts.got_water;
    auto &offered_swap = opts.offered_swap;
    auto &map_pickup = opts.map_pickup;
    player &u = get_avatar();
    int moves_taken = 100;
    bool picked_up = false;
    pickup_answer option = CANCEL;

    // We already checked in do_pickup if this was a nullptr
    item *loc = &*selection.target;
    const bool note_item_favorite = loc->is_favorite;
    const std::string note_item_name = loc->display_name();
    const std::optional<tripoint_abs_omt> note_item_pos = note_item_favorite
            ? get_note_pos_from_item( *loc )
            : std::nullopt;

    const std::optional<int> &quantity = selection.quantity;
    // If the faction would murder you on sight, we no longer care about stealing from them since it can't make things worse
    if( !loc->is_owned_by( g->u, true ) && loc->get_owner()->likes_u >= -10 ) {
        // Has the player given input on if stealing is ok?
        if( u.get_value( "THIEF_MODE" ) == "THIEF_ASK" ) {
            pickup::query_thief();
        }
        if( u.get_value( "THIEF_MODE" ) == "THIEF_HONEST" ) {
            return true; // Since we are honest, return no problem before picking up
        }
    }

    if( loc->invlet != '\0' &&
        u.invlet_to_item( loc->invlet ) != nullptr ) {
        // Existing invlet is not re-usable, remove it and let the code in player.cpp/inventory.cpp
        // add a new invlet, otherwise keep the (usable) invlet.
        loc->invlet = '\0';
    }

    std::vector<safe_reference<item>> &children = selection.children;
    auto children_volume = 0_ml;
    auto children_weight = 0_gram;
    for( const safe_reference<item> &child : children ) {
        if( !child ) {
            continue;
        }
        children_volume += child->volume();
        children_weight += child->weight();
    }

    bool did_prompt = false;

    auto with_det = [&]( detached_ptr<item> &&newloc ) {

        // Ammo can sometimes be picked up into containers
        if( !opts.preferred_option ) {
            newloc = u.i_add_to_container( std::move( newloc ), false );
        }

        if( !newloc || ( newloc->count_by_charges() && newloc->charges == 0 ) ) {
            // We've picked up everything into containers, skip the options part
            picked_up = true;
            option = NUM_ANSWERS;
        } else if( newloc->made_of( LIQUID ) ) {
            got_water = true;
        } else if( opts.preferred_option ) {
            option = *opts.preferred_option;
        } else if( !u.can_pick_weight( newloc->weight() + children_weight, false ) ) {
            if( !opts.autopickup ) {
                const std::string &explain = string_format( _( "The %s is too heavy!" ),
                                             newloc->display_name() );
                option = handle_problematic_pickup( *newloc, offered_swap, !children.empty(), explain );
                did_prompt = true;
            } else {
                option = CANCEL;
            }
        } else if( newloc->is_bucket() && !newloc->is_container_empty() ) {
            if( !opts.autopickup ) {
                const std::string &explain = string_format( _( "Can't stash %s while it's not empty" ),
                                             newloc->display_name() );
                option = handle_problematic_pickup( *newloc, offered_swap, !children.empty(), explain );
                did_prompt = true;
            } else {
                option = CANCEL;
            }
        } else if( !u.can_pick_volume( newloc->volume() + children_volume ) ) {
            if( !opts.autopickup ) {
                const std::string &explain = string_format( _( "Not enough capacity to stash %s" ),
                                             newloc->display_name() );
                option = handle_problematic_pickup( *newloc, offered_swap, !children.empty(), explain );
                did_prompt = true;
            } else {
                option = CANCEL;
            }
        } else {
            option = STASH;
        }


        switch( option ) {
            case NUM_ANSWERS:
                // Some other option
                break;
            case CANCEL:
                picked_up = false;
                break;
            case WEAR:
                newloc = u.wear_item( std::move( newloc ) );
                picked_up = !newloc;
                break;
            case WIELD: {
                const ret_val<bool> wield_check = u.can_wield( *newloc );
                if( wield_check.success() ) {

                    newloc = u.wield( std::move( newloc ) );

                    picked_up = !newloc;
                    if( u.primary_weapon().invlet ) {
                        add_msg( m_info, _( "Wielding %c - %s" ), u.primary_weapon().invlet,
                                 u.primary_weapon().display_name() );
                    } else {
                        add_msg( m_info, _( "Wielding - %s" ), u.primary_weapon().display_name() );
                    }
                } else {
                    add_msg( m_neutral, "%s", wield_check.c_str() );
                }
                break;
            }
            case SPILL: {
                if( newloc->is_container_empty() ) {
                    debugmsg( "Tried to spill contents from an empty container" );
                    break;
                }
                //using original item, possibly modifying it
                picked_up = newloc->spill_contents( u );
                if( !picked_up ) {
                    break;
                }
            }
            // Intentional fallthrough
            case EMPTY:
            // Handled later
            case STASH: {
                auto &entry = map_pickup[newloc->tname()];
                entry.second += newloc->count();
                entry.first = &*newloc;
                u.i_add( std::move( newloc ) );
                picked_up = true;
                break;
            }
        }
        // NOLINTNEXTLINE(bugprone-use-after-move)
        return std::move( newloc );
    };

    if( quantity && loc->count_by_charges() ) {
        loc->attempt_split( *quantity, with_det );
    } else {
        loc->attempt_detach( with_det );
    }


    if( picked_up ) {
        // Children have to be picked up first, since removing parent would re-index the stack
        if( option != EMPTY ) {
            for( safe_reference<item> &child_loc : children ) {
                if( !child_loc ) {
                    continue;
                }
                item &added = *child_loc;
                const bool child_favorite = added.is_favorite;
                const std::string child_note_name = added.display_name();
                const std::optional<tripoint_abs_omt> child_note_pos = child_favorite
                        ? get_note_pos_from_item( added )
                        : std::nullopt;
                auto &pickup_entry = map_pickup[added.tname()];
                pickup_entry.first = &added;
                pickup_entry.second += added.count();
                u.i_add( added.detach() );
                if( child_favorite && child_note_pos ) {
                    maybe_remove_favorite_drop_note( *child_note_pos, child_note_name );
                }
            }
        }
        u.moves -= moves_taken;
        if( note_item_favorite && note_item_pos ) {
            maybe_remove_favorite_drop_note( *note_item_pos, note_item_name );
        }
    }

    return picked_up || !did_prompt;
}

namespace pickup
{

bool do_pickup( std::vector<pick_drop_selection> &targets, bool autopickup )
{
    bool got_water = false;
    Character &u = get_avatar();
    bool weight_was_okay = ( u.weight_carried() <= u.weight_capacity() );
    bool volume_was_okay = ( u.volume_carried() <= u.volume_capacity() );
    bool offered_swap = false;

    // Map of items picked up so we can output them all at the end and
    // merge dropping items with the same name.
    pickup_map map_pickup;

    bool problem = false;
    while( !problem && u.get_moves() >= 0 && !targets.empty() ) {
        pick_drop_selection current_target = targets.back();
        // Whether we pick the item up or not, we're done trying to do so,
        // so remove it from the list.
        targets.pop_back();
        if( !current_target.target ) {
            continue;
        }

        // TODO: This invocation is very ugly, should get a proper structure or something
        problem = !pick_one_up( pick_one_up_options{ .selection = current_target,
                                .got_water = got_water,
                                .offered_swap = offered_swap,
                                .map_pickup = map_pickup,
                                .autopickup = autopickup,
                                .preferred_option = std::nullopt } );
    }

    if( !map_pickup.empty() ) {
        show_pickup_message( map_pickup );
    }

    if( got_water ) {
        add_msg( m_info, _( "You can't pick up a liquid!" ) );
    }
    if( weight_was_okay && u.weight_carried() > u.weight_capacity() ) {
        add_msg( m_bad, _( "You're overburdened!" ) );
    }
    if( volume_was_okay && u.volume_carried() > u.volume_capacity() ) {
        add_msg( m_bad, _( "You struggle to carry such a large volume!" ) );
    }

    return !problem;
}

struct parent_child_check_t {
    bool parent_exists = false;
    bool child_exists = false;
};

struct unstacked_items {
    std::optional<item_stack::iterator> parent;
    std::list<item_stack::iterator> unstacked_children;
};

std::vector<stacked_items> stack_for_pickup_ui( const
        std::vector<item_stack::iterator> &unstacked )
{
    const std::pair<time_point, int> no_parent = std::make_pair(
                calendar::before_time_starts, 0 );
    std::map<std::pair<time_point, int>, parent_child_check_t> parent_child_check;
    // First, we need to check which parent-child groups exist
    for( const item_stack::iterator &it : unstacked ) {
        const auto &token = *( *it )->drop_token;
        if( token.drop_number > 0 ) {
            std::pair<time_point, int> turn_and_drop = std::make_pair( token.turn, token.drop_number );
            parent_child_check[turn_and_drop].parent_exists = true;
        }
        if( token.parent_number != token.drop_number && token.parent_number > 0 ) {
            std::pair<time_point, int> turn_and_parent = std::make_pair( token.turn, token.parent_number );
            parent_child_check[turn_and_parent].child_exists = true;
        }
    }

    // Second pass: we group children and parents together, but only if both sides are known to exist
    std::map<std::pair<time_point, int>, unstacked_items> children_by_parent;
    for( const item_stack::iterator &it : unstacked ) {
        const auto &token = *( *it )->drop_token;
        std::pair<time_point, int> turn_and_drop = std::make_pair( token.turn, token.drop_number );
        if( token.drop_number > 0 && parent_child_check[turn_and_drop].child_exists ) {
            children_by_parent[turn_and_drop].parent = it;
            continue;
        }

        std::pair<time_point, int> turn_and_parent = std::make_pair( token.turn, token.parent_number );
        if( token.parent_number > 0 && token.parent_number != token.drop_number &&
            parent_child_check[turn_and_parent].parent_exists ) {
            children_by_parent[turn_and_parent].unstacked_children.push_back( it );
        } else {
            children_by_parent[no_parent].unstacked_children.push_back( it );
        }
    }

    std::vector<stacked_items> restacked_with_parents;
    for( const auto &pr : children_by_parent ) {
        std::vector<std::list<item_stack::iterator>> restacked_children;
        for( const item_stack::iterator &it : pr.second.unstacked_children ) {
            bool found_stack = false;
            for( std::list<item_stack::iterator> &stack : restacked_children ) {
                const item &stack_top = **stack.front();
                if( stack_top.display_stacked_with( **it ) ) {
                    stack.push_back( it );
                    found_stack = true;
                    break;
                }
            }
            if( !found_stack ) {
                restacked_children.emplace_back( std::list<item_stack::iterator>( { it } ) );
            }
        }

        // Each sub-stack has to be sorted separately
        std::ranges::sort( restacked_children,
        []( const std::list<item_stack::iterator> &lhs, const std::list<item_stack::iterator> &rhs ) {
            return **lhs.front() < **rhs.front();
        } );
        restacked_with_parents.emplace_back( stacked_items{ pr.second.parent, restacked_children } );
    }

    // Sorting by parent is a bit arbitrary (parent-less go last) - sort by count?
    std::ranges::sort( restacked_with_parents,
    []( const stacked_items & lhs, stacked_items & rhs ) {
        return lhs.parent.has_value() && ( !rhs.parent.has_value() || **lhs.parent < **rhs.parent );
    } );


    return restacked_with_parents;
}

std::vector<std::list<item_stack::iterator>> flatten( const std::vector<stacked_items> &stacked )
{
    std::vector<std::list<item_stack::iterator>> flat;
    for( const stacked_items &s : stacked ) {
        if( s.parent ) {
            flat.emplace_back( std::list<item_stack::iterator>( { *s.parent } ) );
        }

        flat.insert( flat.end(), s.stacked_children.begin(), s.stacked_children.end() );
    }

    return flat;
}

} // namespace pickup

namespace
{

auto append_item_iterators( item_stack &stack, std::vector<item_stack::iterator> &items ) -> void
{
    // The pickup UI needs stable item_stack iterators so selected items can be detached later.
    std::ranges::for_each( std::views::iota( stack.begin(), stack.end() ), [&]( const auto iter ) {
        items.emplace_back( iter );
    } );
}

auto pick_up_from_items( const std::vector<item_stack::iterator> &here, const int min,
                         const std::optional<tripoint_bub_ms> &starting_pos ) -> void
{
    if( here.empty() ) {
        return;
    }

    // Not many items, just grab them
    if( pickup::within_min_quick_path( here.size(), min ) ) {
        g->u.assign_activity( std::make_unique<player_activity>( std::make_unique<pickup_activity_actor>(
        std::vector<pickup::pick_drop_selection> { { *here.front(), std::nullopt, {} } },
        starting_pos ) ) );
        return;
    }

    const auto stacked_here_new = pickup::stack_for_pickup_ui( here );
    // To avoid having to rewrite things.
    // TODO: Remove flattening
    const auto stacked_here = pickup::flatten( stacked_here_new );
    const auto source = starting_pos ? pickup::pickup_source::ground :
                                         pickup::pickup_source::cargo;

    if( min != -1 ) {
#if defined( TILES )
        // UI 2.0 reskin: the same model and the same action set, drawn by ImGui.
        // The legacy window below stays as the fallback when the overlay is off.
        // The gate is read once, here, and handed to the only branch chooser.
        if( pickup::try_open_imgui_panel( {
                .rows = stacked_here,
                .source = source,
                .starting_pos = starting_pos,
                .panel_available = pickup::uses_imgui_panel(),
            } ) ) {
            return;
        }
#endif
    }

    pickup::pickup_menu_model menu( stacked_here, pickup::pickup_hotkeys( pickup::all_hotkey_chars() ),
                                    source );

    if( min == -1 ) { //Auto Pickup, select matching items
        if( !select_autopickup_items( stacked_here, menu ) ) {
            // If we didn't find anything, bail out now.
            return;
        }
    } else {
        g->temp_exit_fullscreen();

        pickup::pickup_viewport viewport;
        // The rest of this function keeps using these names; the state lives in the viewport model.
        int &start = viewport.start;
        int &selected = viewport.selected;
        int &maxitems = viewport.maxitems;
        int pickupH = 0;
        int pickupW = 44;
        int pickupX = 0;
        catacurses::window w_pickup;
        catacurses::window w_item_info;

        ui_adaptor ui;
        ui.on_screen_resize( [&]( ui_adaptor & ui ) {
            const int itemsH = std::min( 25, TERMY / 2 );
            const int pickupBorderRows = 3;

            // The pickup list may consume the entire terminal, minus space needed for its
            // header/footer and the item info window.
            const int minleftover = itemsH + pickupBorderRows;
            const int maxmaxitems = TERMY - minleftover;
            const int minmaxitems = 9;
            maxitems = clamp<int>( stacked_here.size(), minmaxitems, maxmaxitems );

            viewport.clamp_to_selection();

            pickupH = maxitems + pickupBorderRows;

            //find max length of item name and resize pickup window width
            for( const std::list<item_stack::iterator> &cur_list : stacked_here ) {
                const item &this_item = **cur_list.front();
                const int item_len = utf8_width( remove_color_tags( this_item.display_name() ) ) + 10;
                if( item_len > pickupW && item_len < TERMX ) {
                    pickupW = item_len;
                }
            }

            pickupX = 0;
            std::string position = get_option<std::string>( "PICKUP_POSITION" );
            if( position == "left" ) {
                pickupX = panel_manager::get_manager().get_width_left();
            } else if( position == "right" ) {
                pickupX = TERMX - panel_manager::get_manager().get_width_right() - pickupW;
            } else if( position == "overlapping" ) {
                if( get_option<std::string>( "SIDEBAR_POSITION" ) == "right" ) {
                    pickupX = TERMX - pickupW;
                }
            }

            w_pickup = catacurses::newwin( pickupH, pickupW, point( pickupX, 0 ) );
            w_item_info = catacurses::newwin( TERMY - pickupH, pickupW,
                                              point( pickupX, pickupH ) );

            ui.position( point( pickupX, 0 ), point( pickupW, TERMY ) );
        } );
        ui.mark_resize();

        std::string action;
        int raw_input_char = ' ';
        input_context ctxt( "PICKUP" );
        pickup::register_actions( ctxt );

        bool update = true;
        int iScrollPos = 0;

        std::string filter;
        std::string new_filter;
        // Indexes of items that match the filter
        std::vector<int> matches;
        bool filter_changed = true;

        units::mass weight_predict = 0_gram;
        units::volume volume_predict = 0_ml;

        ui.on_redraw( [&]( const ui_adaptor & ) {
            const item &selected_item = **stacked_here[matches[selected]].front();

            if( selected >= 0 && selected <= static_cast<int>( stacked_here.size() ) - 1 ) {
                item *loc = *stacked_here[matches[selected]].front();
                temperature_flag temperature = rot::temp::for_location( get_map(), *loc );

                std::vector<iteminfo> this_item = selected_item.info( temperature );

                item_info_data dummy( {}, {}, this_item, {}, iScrollPos );
                dummy.without_getch = true;
                dummy.without_border = true;

                draw_item_info( w_item_info, dummy );
            } else {
                werase( w_item_info );
                wnoutrefresh( w_item_info );
            }
            draw_custom_border( w_item_info, 0 );

            // print info window title: < item name >
            mvwprintw( w_item_info, point( 2, 0 ), "< " );
            trim_and_print( w_item_info, point( 4, 0 ), pickupW - 8, selected_item.color_in_inventory(),
                            selected_item.display_name() );
            wprintw( w_item_info, " >" );
            wnoutrefresh( w_item_info );

            menu.set_hotkeys( ctxt.get_available_single_char_hotkeys( pickup::all_hotkey_chars() ) );

            werase( w_pickup );
            for( int cur_it = start; cur_it < start + maxitems; cur_it++ ) {
                if( cur_it < static_cast<int>( matches.size() ) ) {
                    int true_it = matches[cur_it];
                    const item &this_item = **stacked_here[true_it].front();
                    nc_color icolor = this_item.color_in_inventory();
                    if( cur_it == selected ) {
                        icolor = hilite( c_white );
                    }

                    const std::string letter = menu.hotkeys().label( static_cast<size_t>( cur_it ) );
                    if( letter.size() == 1 && letter != " " ) {
                        mvwputch( w_pickup, point( 0, 1 + ( cur_it % maxitems ) ), icolor, letter[0] );
                    } else if( letter.size() > 1 ) {
                        mvwprintz( w_pickup, point( 0, 1 + ( cur_it % maxitems ) ), icolor, "%s",
                                   letter.c_str() );
                    } else {
                        mvwputch( w_pickup, point( 0, 1 + ( cur_it % maxitems ) ), icolor, ' ' );
                    }
                    const pickup::pickup_row &row = menu.row( static_cast<size_t>( true_it ) );
                    if( row.parent ) {
                        const pickup::pickup_row &parent = menu.row( *row.parent );
                        nc_color color = parent.pick ?
                                         ( parent.all_children_picked ? c_light_blue : c_yellow ) :
                                         c_dark_gray;
                        // TODO: Cute symbol here
                        wprintz( w_pickup, color, "\\" );
                    } else {
                        wprintw( w_pickup, " " );
                    }
                    if( row.pick ) {
                        if( row.count ) {
                            wprintz( w_pickup, c_light_blue, "# " );
                        } else {
                            wprintz( w_pickup, c_light_blue, "+ " );
                        }
                    } else {
                        wprintw( w_pickup, "- " );
                    }
                    const std::string item_name = menu.row_name( g->u,
                                                   static_cast<size_t>( true_it ),
                                                   get_option<bool>( "ITEM_SYMBOLS" ) );

                    trim_and_print( w_pickup, point( 6, 1 + ( cur_it % maxitems ) ), pickupW - 4, icolor,
                                    item_name );
                }
            }

            mvwprintw( w_pickup, point( 0, maxitems + 1 ), _( "[%s] Unmark" ),
                       ctxt.get_desc( "LEFT", 1 ) );

            center_print( w_pickup, maxitems + 1, c_light_gray, string_format( _( "[%s] Help" ),
                          ctxt.get_desc( "HELP_KEYBINDINGS", 1 ) ) );

            right_print( w_pickup, maxitems + 1, 0, c_light_gray, string_format( _( "[%s] Mark" ),
                         ctxt.get_desc( "RIGHT", 1 ) ) );

            mvwprintw( w_pickup, point( 0, maxitems + 2 ), _( "[%s] Prev" ),
                       ctxt.get_desc( "PREV_TAB", 1 ) );

            center_print( w_pickup, maxitems + 2, c_light_gray, string_format( _( "[%s] All" ),
                          ctxt.get_desc( "SELECT_ALL", 1 ) ) );

            right_print( w_pickup, maxitems + 2, 0, c_light_gray, string_format( _( "[%s] Next" ),
                         ctxt.get_desc( "NEXT_TAB", 1 ) ) );

            const std::string fmted_weight_predict = colorize(
                        string_format( "%.1f", round_up( convert_weight( weight_predict ), 1 ) ),
                        weight_predict > g->u.weight_capacity() ? c_red : c_white );
            const std::string fmted_weight_capacity = string_format(
                        "%.1f", round_up( convert_weight( g->u.weight_capacity() ), 1 ) );
            const std::string fmted_volume_predict = colorize(
                        format_volume( volume_predict ),
                        volume_predict > g->u.volume_capacity() ? c_red : c_white );
            const std::string fmted_volume_capacity = format_volume( g->u.volume_capacity() );

            trim_and_print( w_pickup, point_zero, pickupW, c_white,
                            string_format( _( "PICK Wgt %1$s/%2$s  Vol %3$s/%4$s" ),
                                           fmted_weight_predict, fmted_weight_capacity,
                                           fmted_volume_predict, fmted_volume_capacity ) );

            wnoutrefresh( w_pickup );
        } );

        // Now print the two lists; those on the ground and about to be added to inv
        // Continue until we hit return or space
        do {
            menu.set_hotkeys( ctxt.get_available_single_char_hotkeys( pickup::all_hotkey_chars() ) );
            int idx = -1;

            if( action == "ANY_INPUT" &&
                raw_input_char >= '0' && raw_input_char <= '9' ) {
                menu.accumulate_digit( static_cast<char>( raw_input_char ) );
            } else if( action == "SCROLL_UP" ) {
                iScrollPos--;
            } else if( action == "SCROLL_DOWN" ) {
                iScrollPos++;
            } else if( action == "MOUSE_MOVE" || action == "SELECT" ) {
                const point cell = mouse_pixel_to_cell( ctxt.get_raw_input().mouse_pos );
                const point local( cell.x - getbegx( w_pickup ),
                                   cell.y - getbegy( w_pickup ) );
                if( local.x >= 0 && local.x < pickupW &&
                    local.y >= 1 && local.y <= maxitems ) {
                    const int row = start + local.y - 1;
                    if( row >= 0 && row < static_cast<int>( matches.size() ) ) {
                        selected = row;
                        if( action == "SELECT" ) {
                            idx = row;
                            iScrollPos = 0;
                        }
                    }
                }
            } else if( action == "PREV_TAB" ) {
                viewport.prev_page( matches.size() );
            } else if( action == "NEXT_TAB" ) {
                viewport.next_page( matches.size() );
                iScrollPos = 0;
            } else if( action == "UP" ) {
                viewport.move_up( matches.size() );
                iScrollPos = 0;
            } else if( action == "DOWN" ) {
                viewport.move_down( matches.size() );
                iScrollPos = 0;
            } else if( selected >= 0 && selected < static_cast<int>( matches.size() ) &&
                       ( ( action == "RIGHT" &&
                           !menu.row( static_cast<size_t>( matches[selected] ) ).pick ) ||
                         ( action == "LEFT" &&
                           menu.row( static_cast<size_t>( matches[selected] ) ).pick ) ) ) {
                idx = selected;
            } else if( action == "FILTER" ) {
                new_filter = filter;
                string_input_popup popup;
                popup
                .title( _( "Set filter" ) )
                .width( 30 )
                .edit( new_filter );
                if( !popup.canceled() ) {
                    filter_changed = true;
                }
            } else if( selected >= 0 && selected < static_cast<int>( matches.size() ) &&
                       ( action == "WEAR" || action == "WIELD" ) ) {
                const auto true_idx = matches[selected];
                const auto &selected_item = **stacked_here[true_idx].front();
                const auto preferred_option = action == "WEAR" ? WEAR : WIELD;
                const auto can_handle = preferred_option == WEAR ? g->u.can_wear( selected_item ) :
                                        g->u.can_wield( selected_item );
                if( !can_handle.success() ) {
                    add_msg( m_info, "%s", can_handle.c_str() );
                } else {
                    auto direct_locations = pickup::direct_action_items(
                                                menu, static_cast<size_t>( true_idx ) );
                    auto direct_quantities = std::vector<int>( direct_locations.size(), 0 );

                    auto direct_targets = pickup::optimize_pickup( direct_locations, direct_quantities );
                    if( !direct_targets.empty() ) {
                        auto direct_got_water = false;
                        auto direct_offered_swap = false;
                        auto direct_map_pickup = pickup_map{};
                        auto direct_target = direct_targets.front();
                        const auto handled = pick_one_up( pick_one_up_options{ .selection = direct_target,
                                                          .got_water = direct_got_water,
                                                          .offered_swap = direct_offered_swap,
                                                          .map_pickup = direct_map_pickup,
                                                          .autopickup = false,
                                                          .preferred_option = preferred_option } );
                        if( !direct_map_pickup.empty() ) {
                            show_pickup_message( direct_map_pickup );
                        }
                        if( direct_got_water ) {
                            add_msg( m_info, _( "You can't pick up a liquid!" ) );
                        }
                        if( handled ) {
                            g->reenter_fullscreen();
                            return;
                        }
                    }
                }
            } else if( action == "ANY_INPUT" && raw_input_char == '`' ) {
                std::string ext = string_input_popup()
                                  .title( _( "Enter 2 letters (case sensitive):" ) )
                                  .width( 3 )
                                  .max_length( 2 )
                                  .query_string();
                if( ext.size() == 2 ) {
                    const int mapped = menu.hotkeys().index_for_two_chars( ext.at( 0 ), ext.at( 1 ) );
                    if( mapped != -1 ) {
                        idx = mapped;
                    }
                }
            } else if( action == "ANY_INPUT" ) {
                idx = ( raw_input_char <= 127 ) ?
                      menu.hotkeys().index_for_char( static_cast<char>( raw_input_char ) ) : -1;
                iScrollPos = 0;
            } else if( action == "SELECT_ALL" ) {
                menu.select_all( matches );
                update = true;
            }

            if( idx >= 0 && idx < static_cast<int>( matches.size() ) ) {
                const auto true_idx = static_cast<size_t>( matches[idx] );
                const auto mode = action == "RIGHT" ? pickup::pickup_menu_model::toggle_mode::mark :
                                  ( action == "LEFT" ? pickup::pickup_menu_model::toggle_mode::unmark :
                                    pickup::pickup_menu_model::toggle_mode::flip );
                menu.toggle_row( true_idx, mode );
                if( mode == pickup::pickup_menu_model::toggle_mode::flip ) {
                    selected = idx;
                    start = ( idx / maxitems ) * maxitems;
                }

                update = true;
            }
            if( filter_changed ) {
                matches.clear();
                while( matches.empty() ) {
                    auto filter_func = item_filter_from_string( new_filter );
                    for( size_t index = 0; index < stacked_here.size(); index++ ) {
                        if( filter_func( **stacked_here[index].front() ) ) {
                            matches.push_back( index );
                        }
                    }
                    if( matches.empty() ) {
                        popup( _( "Your filter returned no results" ) );
                        // The filter must have results, or simply be emptied or canceled,
                        // as this screen can't be reached without there being
                        // items available
                        string_input_popup popup;
                        popup
                        .title( _( "Set filter" ) )
                        .width( 30 )
                        .edit( new_filter );
                        if( popup.canceled() ) {
                            new_filter = filter;
                            filter_changed = false;
                        }
                    }
                }
                if( filter_changed ) {
                    filter = new_filter;
                    filter_changed = false;
                    selected = 0;
                    start = 0;
                    iScrollPos = 0;
                }
            }

            if( update ) { // Update weight & volume information
                update = false;
                const pickup::pickup_prediction prediction = menu.prediction( g->u );
                weight_predict = prediction.weight;
                volume_predict = prediction.volume;
            }

            ui_manager::redraw();
            action = ctxt.handle_input();
            raw_input_char = ctxt.get_raw_input().get_first_input();

        } while( action != "QUIT" && action != "CONFIRM" );

        const bool item_selected = menu.any_picked();
        if( action != "CONFIRM" || !item_selected ) {
            add_msg( _( "Never mind." ) );
            g->reenter_fullscreen();
            return;
        }
    }

    // At this point we've selected our items, register an activity to pick them up.
    pickup::assign_pickup_activity( menu.commit_plan(), starting_pos, min == -1 );
}

} // namespace

auto pickup::assign_pickup_activity( const std::vector<pickup::pickup_pick_value> &pick_values,
                                     const std::optional<tripoint_bub_ms> &starting_pos,
                                     bool auto_resume ) -> void
{
    std::vector<item *> locations;
    std::vector<int> quantities;

    for( const pickup::pickup_pick_value &iter_qty : pick_values ) {
        item *loc = *iter_qty.iter;
        locations.push_back( loc );
        quantities.push_back( iter_qty.quantity );
    }

    std::vector<pickup::pick_drop_selection> targets = pickup::optimize_pickup( locations, quantities );
    g->u.assign_activity( std::make_unique<player_activity>( std::make_unique<pickup_activity_actor>
                          ( targets,
                            starting_pos ) ) );
    if( auto_resume ) {
        // Auto pickup will need to auto resume since there can be several of them on the stack.
        g->u.activity->auto_resume = true;
    }

    g->reenter_fullscreen();
}

auto pickup::execute_direct_action( const std::vector<item *> &locations, bool wear ) -> bool
{
    if( locations.empty() ) {
        return false;
    }
    const auto &selected_item = *locations.front();
    const auto preferred_option = wear ? WEAR : WIELD;
    const auto can_handle = wear ? g->u.can_wear( selected_item ) :
                            g->u.can_wield( selected_item );
    if( !can_handle.success() ) {
        add_msg( m_info, "%s", can_handle.c_str() );
        return false;
    }

    auto quantities = std::vector<int>( locations.size(), 0 );
    auto targets = pickup::optimize_pickup( locations, quantities );
    if( targets.empty() ) {
        return false;
    }

    auto got_water = false;
    auto offered_swap = false;
    auto map_pickup = pickup_map{};
    auto target = targets.front();
    const auto handled = pick_one_up( pick_one_up_options{ .selection = target,
                                                           .got_water = got_water,
                                                           .offered_swap = offered_swap,
                                                           .map_pickup = map_pickup,
                                                           .autopickup = false,
                                                           .preferred_option = preferred_option } );
    if( !map_pickup.empty() ) {
        show_pickup_message( map_pickup );
    }
    if( got_water ) {
        add_msg( m_info, _( "You can't pick up a liquid!" ) );
    }
    if( handled ) {
        g->reenter_fullscreen();
        return true;
    }
    return false;
}

// Pick up items at (pos).
auto pickup::pick_up( const tripoint_bub_ms &p, int min, from_where get_items_from ) -> void
{
    auto cargo_part = -1;

    const auto vp = g->m.veh_at( p );
    auto *const veh = veh_pointer_or_null( vp );
    auto from_vehicle = false;

    if( min != -1 ) {
        if( veh != nullptr && get_items_from == prompt ) {
            const auto carg = vp.part_with_feature( "CARGO", false );
            const auto veh_has_items = carg && !veh->get_items( carg->part_index() ).empty();
            const auto map_has_items = g->m.has_items( p );
            if( veh_has_items && map_has_items ) {
                auto amenu = uilist( _( "Get items from where?" ), { _( "Get items from vehicle cargo" ),
                                     _( "Get items on the ground" )
                                                                   } );
                if( amenu.ret == UILIST_CANCEL ) {
                    return;
                }
                get_items_from = static_cast<from_where>( amenu.ret );
            } else if( veh_has_items ) {
                get_items_from = from_cargo;
            }
        }
        if( get_items_from == from_cargo ) {
            const auto carg = vp.part_with_feature( "CARGO", false );
            cargo_part = carg ? carg->part_index() : -1;
            from_vehicle = cargo_part >= 0;
        } else {
            // Nothing to change, default is to pick from ground anyway.
            if( g->m.has_flag( "SEALED", p ) ) {
                return;
            }
        }
    }

    if( !from_vehicle ) {
        auto isEmpty = ( g->m.i_at( p ).empty() );

        // Hide the pickup window if this is a toilet and there's nothing here
        // but non-frozen water.
        if( ( !isEmpty ) && g->m.furn( p ) == f_toilet ) {
            isEmpty = true;
            for( const auto *const maybe_water : g->m.i_at( p ) ) {
                if( maybe_water->typeId() != itype_id( "water" ) ) {
                    isEmpty = false;
                    break;
                }
            }
        }

        if( isEmpty && ( min != -1 || !get_option<bool>( "AUTO_PICKUP_ADJACENT" ) ) ) {
            return;
        }
    }

    // which items are we grabbing?
    auto here = std::vector<item_stack::iterator> {};
    if( from_vehicle ) {
        auto vehitems = veh->get_items( cargo_part );
        append_item_iterators( vehitems, here );
    } else {
        auto mapitems = g->m.i_at( p );
        append_item_iterators( mapitems, here );
    }

    if( min == -1 ) {
        // Recursively pick up adjacent items if that option is on.
        if( get_option<bool>( "AUTO_PICKUP_ADJACENT" ) && g->u.bub_pos() == p ) {
            //Autopickup adjacent
            const auto adjacentDir = std::array{ direction::NORTH, direction::NORTHEAST,
                                                 direction::EAST, direction::SOUTHEAST, direction::SOUTH,
                                                 direction::SOUTHWEST, direction::WEST, direction::NORTHWEST };
            for( const auto elem : adjacentDir ) {
                pick_up( p + displace_XY( elem ), min );
            }
        }

        // Bail out if this square cannot be auto-picked-up
        if( g->check_zone( zone_type_id( "NO_AUTO_PICKUP" ), p ) ) {
            return;
        } else if( g->m.has_flag( "SEALED", p ) ) {
            return;
        }
    }

    const auto starting_pos = from_vehicle ? std::nullopt : std::make_optional( g->u.bub_pos() );
    pick_up_from_items( here, min, starting_pos );
}

auto pickup::nearby_items_for_pickup( const tripoint_bub_ms &center ) -> nearby_pickup_items
{
    auto result = nearby_pickup_items{};
    auto &here = get_map();
    for( const tripoint_bub_ms &pos : here.points_in_radius( center, 1 ) ) {
        if( here.obstructed_by_vehicle_rotation( center, pos ) ) {
            continue;
        }

        if( !here.has_flag( "SEALED", pos ) ) {
            auto mapitems = here.i_at( pos );
            if( !mapitems.empty() ) {
                result.has_ground_items = true;
                append_item_iterators( mapitems, result.items );
            }
        }

        const auto vp = here.veh_at( pos );
        if( !vp ) {
            continue;
        }
        const auto carg = vp.part_with_feature( "CARGO", false );
        if( !carg ) {
            continue;
        }
        auto vehitems = carg->vehicle().get_items( carg->part_index() );
        append_item_iterators( vehitems, result.items );
    }
    return result;
}

auto pickup::pickup_items_at( const tripoint_bub_ms &p ) -> std::vector<item *>
{
    std::vector<item *> result;
    map &here = get_map();
    if( !here.inbounds( p ) ) {
        return result;
    }
    if( !here.has_flag( "SEALED", p ) ) {
        map_stack ground = here.i_at( p );
        for( item *&it : ground ) {
            result.push_back( it );
        }
    }
    if( const optional_vpart_position vp = here.veh_at( p ) ) {
        const auto cargo = vp.part_with_feature( "CARGO", false );
        if( cargo ) {
            vehicle_stack cargo_items = cargo->vehicle().get_items( cargo->part_index() );
            for( item *&it : cargo_items ) {
                result.push_back( it );
            }
        }
    }
    return result;
}

auto pickup::pick_up_all_at( const tripoint_bub_ms &p ) -> bool
{
    const std::vector<item *> items = pickup_items_at( p );
    if( items.empty() ) {
        return false;
    }
    std::vector<int> quantities( items.size(), 0 );
    std::vector<pick_drop_selection> targets = optimize_pickup( items, quantities );
    do_pickup( targets, false );
    return pickup_items_at( p ).empty();
}

auto pickup::pick_up_all_nearby() -> void
{
    const auto nearby = nearby_items_for_pickup( g->u.bub_pos() );
    if( nearby.items.empty() ) {
        add_msg( _( "There is nothing to pick up nearby." ) );
        return;
    }

    const auto starting_pos = nearby.has_ground_items ? std::make_optional(
                                  g->u.bub_pos() ) : std::nullopt;
    pick_up_from_items( nearby.items, 0, starting_pos );
}

//helper function for Pickup::pick_up
void show_pickup_message( const pickup_map &mapPickup )
{
    for( auto &entry : mapPickup ) {
        if( entry.second.first->invlet != 0 ) {
            add_msg( _( "You pick up: %d %s [%c]" ), entry.second.second,
                     entry.second.first->display_name( entry.second.second ), entry.second.first->invlet );
        } else {
            add_msg( _( "You pick up: %d %s" ), entry.second.second,
                     entry.second.first->display_name( entry.second.second ) );
        }
    }
}

static std::optional<tripoint_abs_omt> get_note_pos_from_item( const item &it )
{
    if( !it.has_position() ) {
        return std::nullopt;
    }
    return tripoint_abs_omt( project_to<coords::omt>( it.abs_pos() ) );
}

static void maybe_remove_favorite_drop_note( const tripoint_abs_omt &note_pos,
        const std::string &item_name )
{
    if( !get_option<bool>( "AUTO_NOTES_DROPPED_FAVORITES" ) ) {
        return;
    }
    if( !get_overmapbuffer( get_avatar().get_dimension() ).has_note( note_pos ) ) {
        return;
    }
    const std::string note_text = get_overmapbuffer( get_avatar().get_dimension() ).note( note_pos );
    std::vector<std::string> tokens = string_split( note_text, ';' );
    std::vector<std::string> kept;
    kept.reserve( tokens.size() );
    bool removed = false;
    for( std::string &token : tokens ) {
        std::string trimmed = trim_whitespaces( token );
        if( trimmed.empty() ) {
            continue;
        }
        if( trimmed == item_name ) {
            removed = true;
            continue;
        }
        kept.push_back( std::move( trimmed ) );
    }
    if( !removed ) {
        return;
    }
    if( kept.empty() || ( kept.size() == 1 && kept.front().starts_with( "SPRITE:" ) ) ) {
        get_overmapbuffer( get_avatar().get_dimension() ).delete_note( note_pos );
        return;
    }
    std::string updated = kept.front();
    for( size_t i = 1; i < kept.size(); ++i ) {
        updated += "; ";
        updated += kept[i];
    }
    get_overmapbuffer( get_avatar().get_dimension() ).add_note( note_pos, updated );
}

detached_ptr<item> pickup::handle_spillable_contents( Character &c, detached_ptr<item> &&it,
        map &m )
{
    if( it->is_bucket_nonempty() ) {
        const item &it_cont = it->contents.front();
        int num_charges = it_cont.charges;
        while( !it->spill_contents( c ) ) {
            if( num_charges > it_cont.charges ) {
                num_charges = it_cont.charges;
            } else {
                break;
            }
        }

        // If bucket is still not empty then player opted not to handle the
        // rest of the contents
        if( it->is_bucket_nonempty() ) {
            c.add_msg_player_or_npc(
                _( "To avoid spilling its contents, you set your %1$s on the %2$s." ),
                _( "To avoid spilling its contents, <npcname> sets their %1$s on the %2$s." ),
                it->display_name(), m.name( c.bub_pos() )
            );
            m.add_item_or_charges( c.bub_pos(), std::move( it ) );
            return detached_ptr<item>();
        }
    }

    return std::move( it );
}

int pickup::cost_to_move_item( const Character &who, const item &it )
{
    // Do not involve inventory capacity, it's not like you put it in backpack
    int ret = 50;
    if( who.is_armed() ) {
        // No free hand? That will cost you extra
        ret += 20;
    }
    if( who.has_trait( trait_DEBUG_STORAGE ) ) {
        return ret;
    }

    const int delta_weight = units::to_gram( it.weight() - who.weight_capacity() );
    // Is it too heavy? It'll take 10 moves per kg over limit
    ret += std::max( 0, delta_weight / 100 );

    // Keep it sane - it's not a long activity
    return std::min( 400, ret );
}

namespace pickup
{

void pick_drop_selection::serialize( JsonOut &jsout ) const
{
    jsout.start_object();

    jsout.member( "target", target );
    jsout.member( "quantity", quantity );
    jsout.member( "children", children );

    jsout.end_object();
}

void pick_drop_selection::deserialize( JsonIn &jin )
{
    JsonObject jo = jin.get_object();
    jo.read( "target", target );
    jo.read( "quantity", quantity );
    jo.read( "children", children );
}

std::vector<pick_drop_selection> optimize_pickup( const std::vector<item *> &targets,
        const std::vector<int> &quantities )
{
    // This is essentially legacy code handling, so checks are good design
    if( targets.size() != quantities.size() ) {
        debugmsg( "Sizes of targets and quantity vectors don't match: %x != %x",
                  targets.size(), quantities.size() );
        return {};
    }
    item_drop_token last_token;
    std::vector<pick_drop_selection> optimized;
    for( size_t i = 0; i < targets.size(); i++ ) {
        item *loc = targets[i];
        // If it was possible, the two locations should be required to be consecutive
        if( loc->drop_token->is_child_of( last_token ) ) {
            optimized.back().children.emplace_back( loc );
        } else {
            last_token = *loc->drop_token;
            std::optional<int> q = quantities[i] != 0 ? quantities[i] : std::optional<int>();
            optimized.push_back( {loc, q, {}} );
        }
    }

    return optimized;
}

} // namespace pickup
