#include "item_move_skip.h"

#include "character.h"
#include "faction.h"
#include "item.h"

auto item_move_skip_reason( const Character &who, const item &it ) -> item_move_skip
{
    if( it.made_of( LIQUID ) ) {
        return item_move_skip::liquid;
    }
    // An item owned by another faction is only taken when that owner already
    // hates the character enough to be hostile; otherwise it is left alone.
    if( !( it.is_owned_by( who, true ) || it.get_owner()->likes_u < -10 ) ) {
        return item_move_skip::not_owned;
    }
    return item_move_skip::none;
}
