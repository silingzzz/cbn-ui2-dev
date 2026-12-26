#include "cata_imgui_ui2_consume.h"

#if defined( TILES )

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "avatar.h"
#include "avatar_action.h"
#include "bionics.h"
#include "calendar.h"
#include "cata_imgui.h"
#include "cata_imgui_ui2.h"
#include "cata_imgui_ui2_all_bindings.h"
#include "cata_imgui_ui2_interaction.h"
#include "cata_imgui_ui2_layout.h"
#include "cata_imgui_ui2_list.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "character.h"
#include "character_functions.h"
#include "character_martial_arts.h"
#include "color.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "item_category.h"
#include "item_contents.h"
#include "item_stack.h"
#include "iteminfo_query.h"
#include "itype.h"
#include "line.h"
#include "map/map.h"
#include "messages.h"
#include "options.h"
#include "output.h"
#include "ret_val.h"
#include "skill.h"
#include "string_formatter.h"
#include "string_utils.h"
#include "translations.h"
#include "units_utility.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"

namespace ui2
{
namespace
{

enum class entry_source : int {
    wielded = 0,
    worn = 1,
    inventory = 2,
    ground = 3,
    vehicle = 4,
};

auto source_badge( entry_source source ) -> std::string
{
    switch( source ) {
        case entry_source::wielded:
            return _( "持握" );
        case entry_source::worn:
            return _( "穿戴" );
        case entry_source::inventory:
            return _( "背包" );
        case entry_source::ground:
            return _( "地面" );
        case entry_source::vehicle:
            return _( "载具" );
    }
    return _("背包");
}

auto contains_icase( const std::string &haystack, const std::string &needle ) -> bool
{
    return needle.empty() || lcmatch( haystack, needle );
}

auto format_item_detail_text( const item &it ) -> std::string
{
    std::string out;
    for( const iteminfo &ii : it.info() ) {
        std::string line = ii.bDrawName ? ii.sName : "";
        if( ii.sType != "DESCRIPTION" ) {
            const std::string &fmt = ii.sFmt;
            const auto num_pos = fmt.find( "<num>" );
            if( num_pos != std::string::npos ) {
                line += fmt.substr( 0, num_pos );
                if( ii.sValue != "-999" ) {
                    line += ii.sValue;
                }
                line += fmt.substr( num_pos + 5 );
            } else {
                line += fmt;
            }
        }
        line = remove_color_tags( line );
        if( !line.empty() ) {
            if( !out.empty() ) {
                out.push_back( '\n' );
            }
            out += line;
        }
    }
    return out;
}

auto row_suffix_for( const consume_common::entry_info &entry ) -> std::string
{
    if( !entry.usable ) {
        return string_format( "[%s]", _( "不可用" ) );
    }
    if( entry.counted_by_charges ) {
        return string_format( "(%d)", entry.charges );
    }
    if( entry.count > 1 ) {
        return string_format( "x%d", entry.count );
    }
    return {};
}

auto rot_freshness_text( const item &it ) -> std::string
{
    if( !it.goes_bad() ) {
        return _( "不适用" );
    }
    const double rot_progress = it.get_relative_rot();
    if( it.is_fresh() ) {
        return _( "新鲜" );
    } else if( rot_progress < 0.3 ) {
        return _( "相当新鲜" );
    } else if( rot_progress < 0.5 ) {
        return _( "接近中期" );
    } else if( rot_progress < 0.7 ) {
        return _( "已过中期" );
    } else if( rot_progress < 0.9 ) {
        return _( "渐老" );
    } else if( !it.rotten() ) {
        return _( "陈旧" );
    }
    return _( "腐烂" );
}

auto consume_denial( avatar &you, const item &loc, const item &eff ) -> std::string
{
    map &here = get_map();
    if( loc.made_of( LIQUID ) && !here.has_flag( "LIQUIDCONT", loc.bub_pos() ) ) {
        return _( "不能饮用洒出的液体" );
    }
    if( eff.is_medication() && !you.can_use_heal_item( eff ) && !eff.is_craft() ) {
        return _( "你的生理结构与该药品不兼容" );
    }
    const auto res = you.can_eat( eff );
    const auto cbm = you.get_cbm_rechargeable_with( eff );
    if( !res.success() && cbm == rechargeable_cbm::none ) {
        const std::string reason = trim( remove_color_tags( res.str() ) );
        return reason.empty() ? std::string( _( "当前无法食用/服用" ) ) : reason;
    }
    if( cbm == rechargeable_cbm::other && you.get_fuel_capacity( eff.typeId() ) <= 0 ) {
        return string_format( _( "没有空间储存更多 %s" ), eff.tname() );
    }
    return {};
}

auto consumable_effective_item( avatar &you, item &loc ) -> item & // *NOPAD*
{
    item &eff = you.get_consumable_from( loc );
    return &eff == &null_item_reference() ? loc : eff;
}

auto make_consume_entry( avatar &you, item &loc, entry_source source,
                         const std::string &detail, int count, int ordinal ) -> consume_common::entry_info
{
    item &eff = consumable_effective_item( you, loc );
    consume_common::entry_info entry;
    entry.key = string_format( "%d:%s:%d", static_cast<int>( source ), loc.typeId().str(), ordinal );
    entry.source_label = detail.empty() ? source_badge( source ) : detail;
    entry.ptr = &loc;
    entry.invlet = loc.invlet;
    entry.name = remove_color_tags( count > 1 ? loc.display_name( count ) : loc.display_name() );
    entry.count = std::max( 1, count );
    entry.charges = loc.charges;
    entry.counted_by_charges = loc.count_by_charges();
    entry.color = loc.color_in_inventory();

    const bool use_eat_verb = eff.has_flag( flag_USE_EAT_VERB );
    entry.in_meds = eff.is_medication();
    entry.in_drink = eff.is_comestible() &&
                     eff.get_comestible()->comesttype == "DRINK" && !use_eat_verb;
    entry.in_food = ( eff.is_comestible() && eff.get_comestible()->comesttype == "FOOD" ) ||
                    use_eat_verb;
    if( entry.in_meds ) {
        entry.category_name = _( "药品" );
    } else if( entry.in_drink ) {
        entry.category_name = _( "饮料" );
    } else if( entry.in_food ) {
        entry.category_name = _( "食物" );
    } else {
        entry.category_name = remove_color_tags( loc.get_category().name() );
    }

    entry.denial = remove_color_tags( consume_denial( you, loc, eff ) );
    entry.usable = entry.denial.empty();
    entry.fun = you.fun_for( eff ).first;
    entry.kcal = you.compute_effective_nutrients( eff ).kcal;
    if( eff.is_comestible() ) {
        const islot_comestible &com = *eff.get_comestible();
        entry.quench = com.quench;
        entry.stim = com.stim;
        entry.healthy = com.healthy;
        if( com.spoils > 0_turns ) {
            entry.shelf_life_text = to_string_clipped( com.spoils );
            entry.freshness_text = you.can_estimate_rot() ? rot_freshness_text( eff ) : _( "未知" );
        } else {
            entry.shelf_life_text = _( "永久（不腐坏）" );
            entry.freshness_text = _( "不适用" );
        }
        std::vector<std::string> risks;
        if( eff.rotten() ) {
            risks.emplace_back( _( "已腐烂（高风险）" ) );
        } else {
            if( com.parasites > 0 && !eff.has_flag( flag_NO_PARASITES ) ) {
                risks.push_back( string_format( _( "寄生虫约 %d%%" ),
                                                std::max( 1, 100 / com.parasites ) ) );
            }
            if( !com.contamination.empty() ) {
                risks.push_back( string_format( _( "疾病污染 %d 项" ),
                                                static_cast<int>( com.contamination.size() ) ) );
            }
        }
        if( risks.empty() ) {
            entry.poison_risk_text = _( "无" );
        } else {
            for( std::size_t i = 0; i < risks.size(); ++i ) {
                if( i > 0 ) {
                    entry.poison_risk_text += _( "；" );
                }
                entry.poison_risk_text += risks[i];
            }
        }
    } else {
        entry.shelf_life_text = _( "不适用" );
        entry.freshness_text = _( "不适用" );
        entry.poison_risk_text = _( "无" );
    }

    std::vector<std::string> lines;
    lines.push_back( string_format( _( "热量：%d 千卡" ), entry.kcal ) );
    lines.push_back( string_format( _( "水分：%+d" ), entry.quench ) );
    lines.push_back( string_format( _( "保质期：%s" ), entry.shelf_life_text.c_str() ) );
    lines.push_back( string_format( _( "新鲜度：%s" ), entry.freshness_text.c_str() ) );
    lines.push_back( string_format( _( "兴奋度：%+d" ), entry.stim ) );
    lines.push_back( string_format( _( "健康：%+d" ), entry.healthy ) );
    lines.push_back( string_format( _( "中毒风险：%s" ), entry.poison_risk_text.c_str() ) );
    lines.push_back( string_format( _( "乐趣：%+d" ), entry.fun ) );
    for( std::size_t i = 0; i < lines.size(); ++i ) {
        if( i > 0 ) {
            entry.detail_text.push_back( '\n' );
        }
        entry.detail_text += lines[i];
    }
    const std::string extra = format_item_detail_text( eff );
    if( !extra.empty() ) {
        entry.detail_text += "\n\n";
        entry.detail_text += extra;
    }
    return entry;
}

auto make_read_entry( avatar &you, item &loc, entry_source source,
                      const std::string &detail, int count, int ordinal ) -> consume_common::entry_info
{
    const islot_book &book = *loc.type->book;
    consume_common::entry_info entry;
    entry.key = string_format( "%d:%s:%d", static_cast<int>( source ), loc.typeId().str(), ordinal );
    entry.source_label = detail.empty() ? source_badge( source ) : detail;
    entry.ptr = &loc;
    entry.invlet = loc.invlet;
    entry.name = remove_color_tags( count > 1 ? loc.display_name( count ) : loc.display_name() );
    entry.count = std::max( 1, count );
    entry.charges = loc.charges;
    entry.counted_by_charges = loc.count_by_charges();
    entry.color = loc.color_in_inventory();
    entry.category_name = remove_color_tags( loc.get_category().name() );
    entry.fun_value = character_funcs::get_book_fun_for( you, loc );

    std::vector<std::string> reasons;
    const Character *reader = you.get_book_reader( loc, reasons );

    entry.has_skill = static_cast<bool>( book.skill );
    entry.has_martial_art = !book.martial_art.is_null();
    if( book.skill ) {
        entry.skill_name = book.skill->name();
        entry.skill_req = book.req;
        entry.skill_train_level = book.level;
        entry.skill_current_level = you.get_skill_level( book.skill );
    } else if( !book.martial_art.is_null() ) {
        entry.skill_name = book.martial_art->name.translated();
    }

    entry.in_skill = entry.has_skill || entry.has_martial_art ||
                     loc.type->can_use( "MA_MANUAL" );
    entry.in_entertainment = book.fun != 0 || entry.fun_value != 0 ||
                             ( book.chapters > 0 && !entry.in_skill );
    entry.in_recipes_ref = !book.recipes.empty() ||
                           ( !entry.in_skill && book.fun == 0 && entry.fun_value == 0 );
    for( const book_recipe &br : book.recipes ) {
        if( !you.knows_recipe( br.recipe ) ) {
            ++entry.unlearned_recipes;
        }
    }

    std::string denial;
    if( book.skill && entry.skill_current_level >= book.level ) {
        denial = string_format( _( "%s 技能已满（%d/%d）" ), book.skill->name(),
                                entry.skill_current_level, book.level );
    } else if( !book.martial_art.is_null() &&
               you.martial_arts_data->has_martialart( book.martial_art ) ) {
        denial = string_format( _( "已掌握武术：%s" ), book.martial_art->name.translated() );
    } else if( reader == nullptr ) {
        std::string joined;
        for( const std::string &reason : reasons ) {
            const std::string clean = remove_color_tags( reason );
            if( clean.empty() ) {
                continue;
            }
            if( !joined.empty() ) {
                joined += _( "；" );
            }
            joined += clean;
        }
        denial = joined.empty() ? std::string( _( "当前无法阅读" ) ) : joined;
    }
    entry.denial = remove_color_tags( denial );
    entry.usable = entry.denial.empty();

    if( book.chapters > 0 ) {
        const int total = book.chapters;
        const int remaining = std::clamp( loc.get_remaining_chapters( you ), 0, total );
        const int read = total - remaining;
        entry.progress_text = string_format( _( "阅读进度：章节已读 %d / %d（剩余 %d）" ),
                                             read, total, remaining );
    } else if( book.skill ) {
        if( entry.skill_current_level < book.level ) {
            entry.progress_text = string_format( _( "阅读进度：技能当前 %d 级（可提升至 %d 级）" ),
                                                 entry.skill_current_level, book.level );
        } else {
            entry.progress_text = string_format( _( "阅读进度：技能已满（%d / %d）" ),
                                                 entry.skill_current_level, book.level );
        }
    } else if( !book.martial_art.is_null() ) {
        entry.progress_text = you.martial_arts_data->has_martialart( book.martial_art ) ?
                              std::string( _( "阅读进度：武术已掌握" ) ) :
                              std::string( _( "阅读进度：武术尚未掌握" ) );
    } else if( !book.recipes.empty() ) {
        entry.progress_text = string_format( _( "阅读进度：尚有 %d 项配方未学会" ),
                                             entry.unlearned_recipes );
    } else {
        entry.progress_text = _( "阅读进度：无章节进度" );
    }

    if( book.skill && entry.skill_current_level < book.req ) {
        entry.comprehension_text = string_format( _( "理解度：需 %s %d 级（当前 %d 级）" ),
                                     book.skill->name(), book.req,
                                     entry.skill_current_level );
    } else if( book.skill ) {
        entry.comprehension_text = _( "理解度：已满足技能要求" );
    } else if( !book.martial_art.is_null() ) {
        entry.comprehension_text = _( "理解度：武术图谱，可直接参悟" );
    } else {
        entry.comprehension_text = _( "理解度：无需前置技能" );
    }
    if( book.intel > you.get_int() ) {
        entry.comprehension_text += string_format(
                                        _( "；智力不足（需 %d，当前 %d），阅读耗时增加" ),
                                        book.intel, you.get_int() );
    } else if( book.intel > 0 ) {
        entry.comprehension_text += _( "；智力足够" );
    }

    if( reader != nullptr ) {
        const int moves = you.time_to_read( loc, *reader );
        const int turns = std::max( 1, moves / std::max( 1, to_moves<int>( 1_turns ) ) );
        entry.time_text = to_string_approx( time_duration::from_turns( turns ), false );
    } else {
        entry.time_text = string_format( _( "约 %d 分钟/章" ), book.time );
    }
    const bool fine_vision = character_funcs::can_see_fine_details( you );
    const float vision = character_funcs::fine_detail_vision_mod( you );
    entry.light_text = fine_vision ?
                       string_format( _( "光照条件：充足（视亮度 %.1f）" ), vision ) :
                       string_format( _( "光照条件：不足（视亮度 %.1f）" ), vision );

    std::vector<std::string> lines;
    if( book.skill ) {
        lines.push_back( string_format( _( "对应技能：%s（可提升至 %d 级，当前 %d 级，需 %d 级理解）" ),
                                        book.skill->name(), book.level, entry.skill_current_level,
                                        book.req ) );
    } else if( !book.martial_art.is_null() ) {
        lines.push_back( string_format( _( "对应武术：%s（可学习）" ),
                                        book.martial_art->name.translated() ) );
    } else {
        lines.push_back( _( "对应技能：无（参考/娱乐读物）" ) );
    }
    lines.push_back( entry.progress_text );
    lines.push_back( entry.comprehension_text );
    lines.push_back( string_format( _( "耗时：%s（每章约 %d 分钟）" ),
                                    entry.time_text.c_str(), book.time ) );
    lines.push_back( entry.light_text );
    lines.push_back( string_format( _( "乐趣：%+d" ), entry.fun_value ) );
    if( !book.recipes.empty() ) {
        lines.push_back( string_format( _( "可学配方：%d 项（未学会 %d 项）" ),
                                        static_cast<int>( book.recipes.size() ),
                                        entry.unlearned_recipes ) );
    }
    for( std::size_t i = 0; i < lines.size(); ++i ) {
        if( i > 0 ) {
            entry.detail_text.push_back( '\n' );
        }
        entry.detail_text += lines[i];
    }
    const std::string extra = format_item_detail_text( loc );
    if( !extra.empty() ) {
        entry.detail_text += "\n\n";
        entry.detail_text += extra;
    }
    return entry;
}

struct consume_traits {
    using category_tab = consume::category_tab;
    static constexpr int tab_count = 4;

    static auto tab_label( category_tab tab ) -> const char *
    {
        switch( tab ) {
            case category_tab::all:
                return _( "全部" );
            case category_tab::food:
                return _( "食物" );
            case category_tab::drink:
                return _( "饮料" );
            case category_tab::meds:
                return _( "药品" );
        }
        return _( "全部" );
    }
    static auto window_title() -> std::string
    {
        return std::string( _( "食用 / 服用" ) ) + " (E)##ui2_consume";
    }
    static auto id_name() -> const char *
    {
        return "consume";
    }
    static auto key_table_title() -> std::string
    {
        return std::string( _( "键位表" ) ) + "##consume_keytable";
    }
    static auto key_table_note() -> const char *
    {
        return _( "键位表 · Esc 关闭，不离开食用/服用面板" );
    }
    static auto key_table_footer_note() -> const char *
    {
        return _( "关闭后选中行、分类与过滤状态保持不变。" );
    }
    static auto primary_label() -> const char *
    {
        return _( "食用/服用" );
    }
    static auto filter_hint() -> const char *
    {
        return _( "按名称、分类、来源或效果筛选…" );
    }
    static auto empty_all() -> const char *
    {
        return _( "你没有任何可以食用或服用的物品。" );
    }
    static auto empty_filtered() -> const char *
    {
        return _( "当前分类或过滤条件下没有匹配的物品。" );
    }
    static auto select_hint() -> const char *
    {
        return _( "选择左侧物品查看营养与风险说明。" );
    }
    static auto prepared_text() -> const char *
    {
        return _( "准备食用/服用：%s" );
    }
    static auto invlet_action() -> const char *
    {
        return _( "按物品热键（invlet）直接食用/服用" );
    }
    static auto enter_action() -> const char *
    {
        return _( "食用/服用当前物品或触发聚焦控件" );
    }
    static auto enter_bar() -> const char *
    {
        return _( "食用/服用" );
    }
    static auto accept( avatar &you, const item &loc ) -> bool
    {
        return you.can_consume( loc ) &&
               ( loc.where() != item_location_type::container ||
                 ( loc.parent_item() != nullptr && loc.parent_item()->is_container() ) );
    }
    static auto make_entry( avatar &you, item &loc, entry_source source,
                            const std::string &detail, int count, int ordinal )
    -> consume_common::entry_info
    {
        return make_consume_entry( you, loc, source, detail, count, ordinal );
    }
    static auto matches_tab( const consume_common::entry_info &entry, category_tab tab ) -> bool
    {
        switch( tab ) {
            case category_tab::all:
                return true;
            case category_tab::food:
                return entry.in_food;
            case category_tab::drink:
                return entry.in_drink;
            case category_tab::meds:
                return entry.in_meds;
        }
        return true;
    }
    static auto sort_key( const consume_common::entry_info &entry ) -> ui2::list::sort_key
    {
        return {
            .category = entry.source_label + ":" + entry.category_name,
            .name = entry.name,
            .count = entry.count,
        };
    }
    static auto execute( avatar &you, item &loc ) -> void
    {
        avatar_action::eat( you, &loc );
    }
};

struct read_traits {
    using category_tab = read::category_tab;
    static constexpr int tab_count = 4;

    static auto tab_label( category_tab tab ) -> const char *
    {
        switch( tab ) {
            case category_tab::all:
                return _( "全部" );
            case category_tab::skill:
                return _( "技能书" );
            case category_tab::entertainment:
                return _( "娱乐读物" );
            case category_tab::recipes_ref:
                return _( "配方与参考" );
        }
        return _( "全部" );
    }
    static auto window_title() -> std::string
    {
        return std::string( _( "阅读 / 学习" ) ) + " (R)##ui2_read";
    }
    static auto id_name() -> const char *
    {
        return "read";
    }
    static auto key_table_title() -> std::string
    {
        return std::string( _( "键位表" ) ) + "##read_keytable";
    }
    static auto key_table_note() -> const char *
    {
        return _( "键位表 · Esc 关闭，不离开阅读面板" );
    }
    static auto key_table_footer_note() -> const char *
    {
        return _( "关闭后选中行、分类与过滤状态保持不变。" );
    }
    static auto primary_label() -> const char *
    {
        return _( "阅读" );
    }
    static auto filter_hint() -> const char *
    {
        return _( "按书名、技能、分类或来源筛选…" );
    }
    static auto empty_all() -> const char *
    {
        return _( "你没有任何可以阅读的物品。" );
    }
    static auto empty_filtered() -> const char *
    {
        return _( "当前分类或过滤条件下没有匹配的书籍。" );
    }
    static auto select_hint() -> const char *
    {
        return _( "选择左侧书籍查看技能、进度与阅读条件。" );
    }
    static auto prepared_text() -> const char *
    {
        return _( "准备阅读：%s" );
    }
    static auto invlet_action() -> const char *
    {
        return _( "按物品热键（invlet）直接阅读" );
    }
    static auto enter_action() -> const char *
    {
        return _( "阅读当前书籍或触发聚焦控件" );
    }
    static auto enter_bar() -> const char *
    {
        return _( "阅读" );
    }
    static auto accept( avatar & /*you*/, const item &loc ) -> bool
    {
        return loc.is_book();
    }
    static auto make_entry( avatar &you, item &loc, entry_source source,
                            const std::string &detail, int count, int ordinal )
    -> consume_common::entry_info
    {
        return make_read_entry( you, loc, source, detail, count, ordinal );
    }
    static auto matches_tab( const consume_common::entry_info &entry, category_tab tab ) -> bool
    {
        switch( tab ) {
            case category_tab::all:
                return true;
            case category_tab::skill:
                return entry.in_skill;
            case category_tab::entertainment:
                return entry.in_entertainment;
            case category_tab::recipes_ref:
                return entry.in_recipes_ref;
        }
        return true;
    }
    static auto sort_key( const consume_common::entry_info &entry ) -> ui2::list::sort_key
    {
        return {
            .category = entry.source_label + ":" + entry.category_name,
            .name = entry.name,
            .count = entry.count,
        };
    }
    static auto execute( avatar &you, item &loc ) -> void
    {
        if( loc.type->can_use( "learn_spell" ) ) {
            item &spell_book = loc;
            spell_book.get_use( "learn_spell" )->call( you, spell_book, spell_book.is_active(),
                    you.bub_pos() );
        } else {
            you.read( &loc );
        }
    }
};

template<typename Traits>
class panel_engine
{
    public:
        using category_tab = typename Traits::category_tab;
        using entry_info = consume_common::entry_info;
        using row_action_id = consume_common::row_action_id;
        using row_action_query = consume_common::row_action_query;
        using row_action_item = consume_common::row_action_item;
        using context_menu_rect = consume_common::context_menu_rect;
        using row_rect = consume_common::row_rect;
        using detail_action_rect = consume_common::detail_action_rect;
        using tab_rect = consume_common::tab_rect;
        using context_menu_item_state = consume_common::context_menu_item_state;
        using context_menu_state = consume_common::context_menu_state;
        using key_group = consume_common::key_group;
        using key_id = consume_common::key_id;
        using key_entry = consume_common::key_entry;
        using focus_slot = consume_common::focus_slot;
        using keybar_context = consume_common::keybar_context;
        using key_effect = consume_common::key_effect;

        static auto instance() -> panel_engine &
        {
            static panel_engine engine;
            return engine;
        }

        auto available() const -> bool
        {
            return ui2::is_enabled() && cata_imgui::initialized();
        }

        auto collect( avatar &you ) -> std::vector<entry_info>
        {
            you.inv_restack();
            std::vector<entry_info> out;
            int ordinal = 0;
            you.visit_items( [&]( item * it ) {
                if( it == nullptr ) {
                    return VisitResponse::NEXT;
                }
                if( you.is_wielding( *it ) ) {
                    if( Traits::accept( you, *it ) ) {
                        out.push_back( Traits::make_entry( you, *it, entry_source::wielded, {},
                                                          1, ordinal++ ) );
                    }
                } else if( you.is_worn( *it ) ) {
                    if( Traits::accept( you, *it ) ) {
                        out.push_back( Traits::make_entry( you, *it, entry_source::worn, {},
                                                          1, ordinal++ ) );
                    }
                }
                return VisitResponse::NEXT;
            } );

            for( const auto &slice : you.inv_const_slice() ) {
                if( slice == nullptr || slice->empty() ) {
                    continue;
                }
                item *front = slice->front();
                if( front == nullptr || !Traits::accept( you, *front ) ) {
                    continue;
                }
                const int count = front->count_by_charges() ? 1 :
                                  static_cast<int>( slice->size() );
                out.push_back( Traits::make_entry( you, *front, entry_source::inventory, {},
                                                   count, ordinal++ ) );
            }

            map &here = get_map();
            for( const tripoint_bub_ms &pos : closest_points_first( you.bub_pos(), 1 ) ) {
                if( you.bub_pos() != pos &&
                    !here.clear_path( you.bub_pos(), pos, rl_dist( you.bub_pos(), pos ), 1, 100 ) ) {
                    continue;
                }
                if( here.accessible_items( pos ) ) {
                    const auto tile_name = remove_color_tags( here.name( pos ) );
                    const auto label = tile_name.empty() ? source_badge( entry_source::ground ) :
                                       string_format( _( "地面 · %s" ), tile_name );
                    std::vector<std::vector<item *>> stacks;
                    for( item *const it : here.i_at( pos ) ) {
                        if( it == nullptr || !Traits::accept( you, *it ) ) {
                            continue;
                        }
                        bool merged = false;
                        for( auto &group : stacks ) {
                            if( group.front()->stacks_with( *it ) ) {
                                group.push_back( it );
                                merged = true;
                                break;
                            }
                        }
                        if( !merged ) {
                            stacks.push_back( { it } );
                        }
                    }
                    for( const auto &group : stacks ) {
                        item *front = group.front();
                        const int count = front->count_by_charges() ? 1 :
                                          static_cast<int>( group.size() );
                        out.push_back( Traits::make_entry( you, *front, entry_source::ground, label,
                                                           count, ordinal++ ) );
                    }
                }
                const std::optional<vpart_reference> vp =
                    here.veh_at( pos ).part_with_feature( "CARGO", true );
                if( vp ) {
                    vehicle &veh = vp->vehicle();
                    const int part = vp->part_index();
                    const auto part_name = remove_color_tags( veh.part( part ).name() );
                    const auto label = part_name.empty() ? source_badge( entry_source::vehicle ) :
                                       string_format( _( "载具 · %s" ), part_name );
                    std::vector<std::vector<item *>> stacks;
                    for( item *const it : veh.get_items( part ) ) {
                        if( it == nullptr || !Traits::accept( you, *it ) ) {
                            continue;
                        }
                        bool merged = false;
                        for( auto &group : stacks ) {
                            if( group.front()->stacks_with( *it ) ) {
                                group.push_back( it );
                                merged = true;
                                break;
                            }
                        }
                        if( !merged ) {
                            stacks.push_back( { it } );
                        }
                    }
                    for( const auto &group : stacks ) {
                        item *front = group.front();
                        const int count = front->count_by_charges() ? 1 :
                                          static_cast<int>( group.size() );
                        out.push_back( Traits::make_entry( you, *front, entry_source::vehicle,
                                                           label, count, ordinal++ ) );
                    }
                }
            }
            return out;
        }

        auto try_open_for_avatar( avatar &you ) -> bool
        {
            if( !available() ) {
                return false;
            }
            return open( you );
        }

        auto open( avatar &you ) -> bool
        {
            clear_layer_state();
            pending = {};
            tab = category_tab::all;
            applied_tab = category_tab::all;
            filter_buf.fill( '\0' );
            applied_filter.clear();
            status.clear();
            status_error = false;
            details_viewed_key.clear();
            entries_list = collect( you );
            is_open_flag = true;
            viewport = {};
            viewport.maxitems = 12;
            rebuild_visible( true );
            ensure_focus_valid();
            cata_imgui::sync_text_input_to_owner();
            return true;
        }

        auto refresh( avatar &you ) -> void
        {
            entries_list = collect( you );
            rebuild_visible( false );
            ensure_focus_valid();
        }

        auto is_open() const -> bool
        {
            return is_open_flag;
        }

        auto set_open( bool open_flag ) -> void
        {
            if( !open_flag ) {
                close();
                return;
            }
            if( !is_open_flag ) {
                if( g != nullptr ) {
                    open( get_avatar() );
                } else {
                    is_open_flag = true;
                    cata_imgui::sync_text_input_to_owner();
                }
            }
        }

        auto close() -> void
        {
            const bool was_open = is_open_flag;
            is_open_flag = false;
            entries_list.clear();
            visible.clear();
            viewport = {};
            clear_layer_state();
            if( was_open ) {
                cata_imgui::clear_widget_focus();
                cata_imgui::sync_text_input_to_owner();
            }
        }

        auto on_overlay_hidden() -> void
        {
            if( is_open_flag ) {
                close();
            }
        }

        auto reset_session() -> void
        {
            is_open_flag = false;
            entries_list.clear();
            visible.clear();
            viewport = {};
            tab = category_tab::all;
            applied_tab = category_tab::all;
            filter_buf.fill( '\0' );
            applied_filter.clear();
            list_scroll_y = 0.0f;
            status.clear();
            status_error = false;
            details_viewed_key.clear();
            pending = {};
            clear_layer_state();
        }

        auto has_deferred_action() const -> bool
        {
            return ui2::all_bindings::is_pending() || pending.active;
        }

        auto take_deferred_action() -> bool
        {
            if( ui2::all_bindings::is_pending() ) {
                ui2::all_bindings::take();
                return true;
            }
            if( !pending.active ) {
                return false;
            }
            const queued_action req = pending;
            pending = {};
            if( req.cancel_only ) {
                add_msg( _( "Never mind." ) );
                return true;
            }
            if( g == nullptr ) {
                return true;
            }
            avatar &you = get_avatar();
            const std::vector<entry_info> fresh = collect( you );
            const auto found = std::ranges::find_if( fresh, [&req]( const entry_info & e ) {
                return e.ptr != nullptr && e.ptr == req.ptr;
            } );
            if( found == fresh.end() ) {
                add_msg( m_info, "%s", _( "该物品已移走或失效，取消操作。" ) );
                return true;
            }
            if( !found->usable ) {
                add_msg( m_info, "%s", found->denial.empty() ?
                         std::string( _( "该物品当前不可用" ) ) : found->denial );
                return true;
            }
            {
                cata_imgui::legacy_popup_scope imgui_gate;
                Traits::execute( you, *found->ptr );
            }
            return true;
        }

        auto set_tab( category_tab new_tab ) -> void
        {
            if( tab == new_tab ) {
                return;
            }
            tab = new_tab;
            rebuild_visible( true );
            ensure_focus_valid();
        }

        auto current_tab() const -> category_tab
        {
            return tab;
        }

        auto set_filter( const std::string &text ) -> void
        {
            filter_buf.fill( '\0' );
            const auto copy_len = std::min( text.size(), filter_buf.size() - 1 );
            std::copy_n( text.begin(), copy_len, filter_buf.begin() );
            rebuild_visible( true );
            ensure_focus_valid();
        }

        auto filter_text() const -> std::string
        {
            return std::string( filter_buf.data() );
        }

        auto filter_focused_now() const -> bool
        {
            return filter_focused || focus == focus_slot::filter;
        }

        auto entries() const -> const std::vector<entry_info> &
        {
            return entries_list;
        }

        auto visible_indices() const -> const std::vector<int> &
        {
            return visible;
        }

        auto visible_entries() const -> std::vector<entry_info>
        {
            using namespace std::views;
            namespace ranges = std::ranges;
            return visible
                   | filter( [this]( int idx ) {
                return idx >= 0 && static_cast<std::size_t>( idx ) < entries_list.size();
            } )
                   | transform( [this]( int idx ) {
                return entries_list[static_cast<std::size_t>( idx )];
            } )
                   | ranges::to<std::vector>();
        }

        auto selected_display_index() const -> int
        {
            return visible.empty() ? -1 : viewport.selected;
        }

        auto selected_entry() const -> std::optional<entry_info>
        {
            const entry_info *entry = selected_entry_ptr();
            return entry != nullptr ? std::optional<entry_info>( *entry ) : std::nullopt;
        }

        auto list_scroll_y_now() const -> float
        {
            return list_scroll_y;
        }

        auto row_action_query_now() -> row_action_query
        {
            return query_for_entry( selected_entry_ptr() );
        }

        auto row_action_items( const row_action_query &query ) -> std::vector<row_action_item>
        {
            std::vector<row_action_item> items;
            const bool primary_enabled = query.has_selection && query.usable;
            const std::string primary_reason = !query.has_selection
                                               ? std::string( _( "未选择物品" ) )
                                               : ( query.usable
                                                   ? std::string()
                                                   : ( query.denial.empty()
                                                       ? std::string( _( "该物品当前不可用" ) )
                                                       : query.denial ) );
            items.push_back( {
                .id = row_action_id::primary,
                .action_id = "primary",
                .label = Traits::primary_label(),
                .enabled = primary_enabled,
                .reason = primary_reason,
            } );
            items.push_back( {
                .id = row_action_id::details,
                .action_id = "details",
                .label = _( "查看详情" ),
                .enabled = query.has_selection,
                .reason = query.has_selection ? std::string() : std::string( _( "未选择物品" ) ),
            } );
            return items;
        }

        auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>
        {
            return row_action_items( query );
        }

        auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
        {
            if( !query.has_selection || query.key.empty() ) {
                return false;
            }
            const entry_info *entry = find_entry_by_key( query.key );
            if( entry == nullptr ) {
                return false;
            }
            const entry_info copy = *entry;
            switch( id ) {
                case row_action_id::primary:
                    return queue_primary_entry( copy );
                case row_action_id::details:
                    return trigger_details_for( copy.key );
            }
            return false;
        }

        auto apply_invlet( char invlet ) -> bool
        {
            if( !is_open_flag || invlet == '\0' || context_menu_active() ||
                help_layer_open() || filter_focused_now() ) {
                return false;
            }
            for( std::size_t display = 0; display < visible.size(); ++display ) {
                const auto idx = static_cast<std::size_t>( visible[display] );
                if( idx < entries_list.size() && entries_list[idx].invlet == invlet ) {
                    select_display_row( static_cast<int>( display ) );
                    const entry_info copy = entries_list[idx];
                    if( !copy.usable ) {
                        set_denial_status( copy );
                        return true;
                    }
                    return queue_primary_entry( copy );
                }
            }
            return false;
        }

        auto key_catalog() -> std::vector<key_entry>
        {
            return {
                {
                    .id = key_id::nav_up,
                    .group = key_group::nav,
                    .label = "↑",
                    .action = _( "上移选中物品" ),
                    .bar_action = _( "上移" ),
                    .sdl_key = SDLK_UP,
                },
                {
                    .id = key_id::nav_down,
                    .group = key_group::nav,
                    .label = "↓",
                    .action = _( "下移选中物品" ),
                    .bar_action = _( "下移" ),
                    .sdl_key = SDLK_DOWN,
                },
                {
                    .id = key_id::page_prev,
                    .group = key_group::nav,
                    .label = "PgUp",
                    .action = _( "向上翻页" ),
                    .bar_action = _( "上页" ),
                    .sdl_key = SDLK_PAGEUP,
                },
                {
                    .id = key_id::page_next,
                    .group = key_group::nav,
                    .label = "PgDn",
                    .action = _( "向下翻页" ),
                    .bar_action = _( "下页" ),
                    .sdl_key = SDLK_PAGEDOWN,
                },
                {
                    .id = key_id::first_row,
                    .group = key_group::nav,
                    .label = "Home",
                    .action = _( "跳到首项" ),
                    .bar_action = _( "首项" ),
                    .sdl_key = SDLK_HOME,
                },
                {
                    .id = key_id::last_row,
                    .group = key_group::nav,
                    .label = "End",
                    .action = _( "跳到末项" ),
                    .bar_action = _( "末项" ),
                    .sdl_key = SDLK_END,
                },
                {
                    .id = key_id::tab_prev,
                    .group = key_group::nav,
                    .label = "←",
                    .action = _( "上一分类页签" ),
                    .bar_action = _( "左页签" ),
                    .sdl_key = SDLK_LEFT,
                },
                {
                    .id = key_id::tab_next,
                    .group = key_group::nav,
                    .label = "→",
                    .action = _( "下一分类页签" ),
                    .bar_action = _( "右页签" ),
                    .sdl_key = SDLK_RIGHT,
                },
                {
                    .id = key_id::invlet_use,
                    .group = key_group::action,
                    .label = _( "字母" ),
                    .action = Traits::invlet_action(),
                    .bar_action = _( "热键直选" ),
                    .sdl_key = 0,
                },
                {
                    .id = key_id::activate_focus,
                    .group = key_group::action,
                    .label = "Enter",
                    .action = Traits::enter_action(),
                    .bar_action = Traits::enter_bar(),
                    .sdl_key = SDLK_RETURN,
                },
                {
                    .id = key_id::focus_next,
                    .group = key_group::panel,
                    .label = "Tab / Shift+Tab",
                    .action = _( "在页签、过滤框、列表、操作按钮间切换焦点" ),
                    .bar_action = _( "切焦点" ),
                    .sdl_key = SDLK_TAB,
                },
                {
                    .id = key_id::help_keys,
                    .group = key_group::panel,
                    .label = "F1",
                    .action = _( "打开或关闭本面板键位表" ),
                    .bar_action = _( "键位表" ),
                    .sdl_key = SDLK_F1,
                },
                {
                    .id = key_id::dismiss,
                    .group = key_group::panel,
                    .label = "Esc",
                    .action = _( "依次关闭右键菜单、键位表、退出过滤或关闭面板" ),
                    .bar_action = _( "关闭" ),
                    .sdl_key = SDLK_ESCAPE,
                },
                {
                    .id = key_id::hide_overlay,
                    .group = key_group::panel,
                    .label = "F10",
                    .action = _( "隐藏 UI2 覆盖层并返回地图" ),
                    .bar_action = _( "隐藏" ),
                    .sdl_key = SDLK_F10,
                },
                key_table_all_bindings(),
            };
        }

        auto key_table_entries() -> std::vector<key_entry>
        {
            return key_catalog();
        }

        auto key_table_all_bindings() -> key_entry
        {
            return {
                .id = key_id::all_bindings,
                .group = key_group::panel,
                .label = {},
                .action = ui2::all_bindings::action_text(),
                .bar_action = {},
                .sdl_key = 0,
                .hint = ui2::all_bindings::hint_text(),
            };
        }

        auto open_key_table_all_bindings() -> void
        {
            help_open = false;
            help_open_requested = false;
            help_close_requested = true;
            ui2::all_bindings::request_open();
        }

        auto all_bindings_pending() -> bool
        {
            return ui2::all_bindings::is_pending();
        }

        auto reopen_key_table_after_all_bindings() -> void
        {
            help_open = true;
            help_open_requested = true;
            help_close_requested = false;
        }

        auto key_handles( key_id id, const keybar_context &context ) -> bool
        {
            if( id == key_id::all_bindings ) {
                return false;
            }
            if( context.menu_open ) {
                return id == key_id::nav_up || id == key_id::nav_down ||
                       id == key_id::activate_focus || id == key_id::dismiss;
            }
            if( context.help_open ) {
                return id == key_id::help_keys || id == key_id::dismiss;
            }
            if( context.filter_focused ) {
                return id == key_id::focus_next || id == key_id::help_keys ||
                       id == key_id::dismiss;
            }
            switch( id ) {
                case key_id::nav_up:
                case key_id::nav_down:
                case key_id::page_prev:
                case key_id::page_next:
                case key_id::first_row:
                case key_id::last_row:
                    return context.has_rows && context.focus == focus_slot::list;
                case key_id::tab_prev:
                case key_id::tab_next:
                    return context.focus == focus_slot::tabs || context.focus == focus_slot::list;
                case key_id::invlet_use:
                    return context.has_rows && context.has_invlets;
                case key_id::activate_focus:
                    if( context.focus == focus_slot::list ||
                        context.focus == focus_slot::action_button ) {
                        return context.has_rows && context.selected_usable;
                    }
                    return context.focus == focus_slot::tabs ||
                           context.focus == focus_slot::detail ||
                           context.focus == focus_slot::close_button;
                case key_id::focus_next:
                case key_id::help_keys:
                case key_id::dismiss:
                case key_id::hide_overlay:
                    return true;
                case key_id::all_bindings:
                    return false;
            }
            return false;
        }

        auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect
        {
            if( !key_handles( id, context ) ) {
                return key_effect::none;
            }
            switch( id ) {
                case key_id::nav_up:
                case key_id::nav_down:
                case key_id::page_prev:
                case key_id::page_next:
                case key_id::first_row:
                case key_id::last_row:
                case key_id::tab_prev:
                case key_id::tab_next:
                case key_id::focus_next:
                    return key_effect::changed;
                case key_id::invlet_use:
                case key_id::activate_focus:
                    return key_effect::activate;
                case key_id::help_keys:
                    return key_effect::help;
                case key_id::dismiss:
                    return key_effect::dismiss;
                case key_id::hide_overlay:
                    return key_effect::overlay;
                case key_id::all_bindings:
                    return key_effect::none;
            }
            return key_effect::none;
        }

        auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
        {
            using namespace std::views;
            namespace ranges = std::ranges;
            return key_catalog()
                   | filter( [this, &context]( const key_entry & entry ) {
                return entry.id != key_id::hide_overlay && key_handles( entry.id, context );
            } )
                   | ranges::to<std::vector>();
        }

        auto bar_action_for( const key_entry &entry, const keybar_context &context ) const
        -> std::string
        {
            if( entry.id == key_id::dismiss ) {
                if( context.menu_open ) {
                    return _( "关闭菜单" );
                }
                if( context.help_open ) {
                    return _( "关闭键位表" );
                }
                if( context.filter_focused ) {
                    return _( "退出过滤" );
                }
                return entry.bar_action;
            }
            if( entry.id == key_id::activate_focus ) {
                if( context.menu_open ) {
                    return _( "确认菜单项" );
                }
                switch( context.focus ) {
                    case focus_slot::tabs:
                        return _( "切页签" );
                    case focus_slot::close_button:
                        return _( "关闭面板" );
                    case focus_slot::detail:
                        return _( "查看详情" );
                    case focus_slot::list:
                    case focus_slot::action_button:
                    case focus_slot::filter:
                    default:
                        return entry.bar_action;
                }
            }
            return entry.bar_action;
        }

        auto keybar_text( const keybar_context &context ) -> std::string
        {
            std::string out;
            for( const auto &entry : keybar_entries( context ) ) {
                if( !out.empty() ) {
                    out += " · ";
                }
                out += entry.label;
                out.push_back( ' ' );
                out += bar_action_for( entry, context );
            }
            return out;
        }

        auto context_from_state() -> keybar_context
        {
            namespace ranges = std::ranges;
            const entry_info *sel = selected_entry_ptr();
            const bool has_invlets = ranges::any_of( visible, [this]( int idx ) {
                return idx >= 0 && static_cast<std::size_t>( idx ) < entries_list.size() &&
                       entries_list[static_cast<std::size_t>( idx )].invlet != '\0';
            } );
            return {
                .has_rows = !visible.empty(),
                .has_invlets = has_invlets,
                .selected_usable = sel != nullptr && sel->usable,
                .filter_focused = filter_focused || focus == focus_slot::filter,
                .help_open = help_layer_open(),
                .menu_open = context_menu_active(),
                .focus = focus,
            };
        }

        auto keybar_context_now() -> keybar_context
        {
            return context_from_state();
        }

        auto key_for_key( int sdl_key, bool /*shift*/, const keybar_context &context )
        -> std::optional<key_id>
        {
            if( sdl_key == SDLK_RETURN || sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ) {
                return key_handles( key_id::activate_focus, context )
                       ? std::optional<key_id>( key_id::activate_focus )
                       : std::nullopt;
            }
            if( sdl_key == SDLK_SPACE && !context.filter_focused && !context.help_open &&
                !context.menu_open ) {
                return key_handles( key_id::activate_focus, context )
                       ? std::optional<key_id>( key_id::activate_focus )
                       : std::nullopt;
            }
            for( const auto &entry : key_catalog() ) {
                if( entry.sdl_key != 0 && entry.sdl_key == sdl_key &&
                    key_handles( entry.id, context ) ) {
                    return entry.id;
                }
            }
            return std::nullopt;
        }

        auto keybar_shown_text() const -> std::string
        {
            return keybar_shown;
        }

        auto keys_help_open() const -> bool
        {
            return help_layer_open();
        }

        auto native_nav_allowed() const -> bool
        {
            return help_layer_open();
        }

        auto focus_order() -> std::vector<focus_slot>
        {
            return {
                focus_slot::tabs,
                focus_slot::filter,
                focus_slot::list,
                focus_slot::action_button,
                focus_slot::detail,
                focus_slot::close_button,
            };
        }

        auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
        {
            switch( slot ) {
                case focus_slot::tabs:
                case focus_slot::filter:
                case focus_slot::list:
                case focus_slot::close_button:
                    return true;
                case focus_slot::action_button:
                    return context.has_rows && context.selected_usable;
                case focus_slot::detail:
                    return context.has_rows;
            }
            return false;
        }

        auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context )
        -> focus_slot
        {
            const auto order = focus_order();
            const auto count = order.size();
            std::size_t start = 0;
            for( std::size_t i = 0; i < count; ++i ) {
                if( order[i] == current ) {
                    start = i;
                    break;
                }
            }
            for( std::size_t step = 1; step <= count; ++step ) {
                const auto next_idx = backwards
                                      ? ( start + count - ( step % count ) ) % count
                                      : ( start + step ) % count;
                if( focus_enabled( order[next_idx], context ) ) {
                    return order[next_idx];
                }
            }
            return focus_slot::list;
        }

        auto focused_slot() const -> focus_slot
        {
            return focus;
        }

        auto focus_ring_visible() const -> bool
        {
            return drawn_focus_ring;
        }

        auto handle_escape( bool text_input ) -> bool
        {
            if( !is_open_flag ) {
                return false;
            }
            if( context_menu_active() ) {
                context_menu_sdl_key_seen = true;
                context_menu_close_requested = true;
                return true;
            }
            if( help_layer_open() ) {
                help_open = false;
                help_open_requested = false;
                help_close_requested = true;
                return true;
            }
            if( filter_focused || focus == focus_slot::filter || text_input ) {
                filter_focused = false;
                request_filter_focus = false;
                focus = focus_slot::list;
                focus_sync = true;
                if( ImGui::GetCurrentContext() != nullptr ) {
                    ImGui::ClearActiveID();
                }
                return true;
            }
            return false;
        }

        auto handle_key( int sdl_key, bool shift, bool /*num_lock*/ ) -> bool
        {
            if( !is_open_flag ) {
                return false;
            }
            if( context_menu_active() ) {
                context_menu_sdl_key_seen = true;
                const auto items = context_menu_row_actions( context_menu_query );
                switch( sdl_key ) {
                    case SDLK_ESCAPE:
                        context_menu_close_requested = true;
                        break;
                    case SDLK_UP:
                    case SDLK_KP_8:
                        context_menu_move_cursor( items, -1 );
                        break;
                    case SDLK_DOWN:
                    case SDLK_KP_2:
                        context_menu_move_cursor( items, 1 );
                        break;
                    case SDLK_RETURN:
                    case SDLK_RETURN2:
                    case SDLK_KP_ENTER:
                        context_menu_activate_cursor( context_menu_query, items );
                        break;
                    default:
                        break;
                }
                return true;
            }
            if( help_layer_open() ) {
                if( sdl_key == SDLK_ESCAPE || sdl_key == SDLK_F1 ) {
                    help_open = false;
                    help_open_requested = false;
                    help_close_requested = true;
                    return true;
                }
                if( sdl_key == SDLK_TAB || sdl_key == SDLK_RETURN ||
                    sdl_key == SDLK_RETURN2 || sdl_key == SDLK_KP_ENTER ||
                    sdl_key == SDLK_SPACE ) {
                    return false;
                }
                return true;
            }

            const auto context = context_from_state();
            const auto mapped = key_for_key( sdl_key, shift, context );
            if( !mapped.has_value() ) {
                // While this panel is open no ordinary key may reach the world;
                // letters are handled through the text-input path (invlet or
                // the focused filter field).
                return true;
            }
            const auto id = *mapped;
            const auto effect = key_dispatch_effect( id, context );
            if( effect == key_effect::none ) {
                return true;
            }
            switch( id ) {
                case key_id::nav_up:
                    viewport.move_up( visible.size() );
                    scroll_to_selection = true;
                    ensure_focus_valid();
                    return true;
                case key_id::nav_down:
                    viewport.move_down( visible.size() );
                    scroll_to_selection = true;
                    ensure_focus_valid();
                    return true;
                case key_id::page_prev:
                    viewport.prev_page( visible.size() );
                    scroll_to_selection = true;
                    ensure_focus_valid();
                    return true;
                case key_id::page_next:
                    viewport.next_page( visible.size() );
                    scroll_to_selection = true;
                    ensure_focus_valid();
                    return true;
                case key_id::first_row:
                    if( !visible.empty() ) {
                        select_display_row( 0 );
                        ensure_focus_valid();
                    }
                    return true;
                case key_id::last_row:
                    if( !visible.empty() ) {
                        select_display_row( static_cast<int>( visible.size() ) - 1 );
                        ensure_focus_valid();
                    }
                    return true;
                case key_id::tab_prev:
                    return switch_tab_delta( -1 );
                case key_id::tab_next:
                    return switch_tab_delta( 1 );
                case key_id::focus_next: {
                    const auto next = cycle_focus( focus, shift, context );
                    focus = next;
                    filter_focused = next == focus_slot::filter;
                    request_filter_focus = next == focus_slot::filter;
                    focus_sync = true;
                    if( next != focus_slot::filter && ImGui::GetCurrentContext() != nullptr ) {
                        ImGui::ClearActiveID();
                    }
                    return true;
                }
                case key_id::activate_focus:
                    switch( focus ) {
                        case focus_slot::tabs:
                            return switch_tab_delta( 1 );
                        case focus_slot::close_button:
                            queue_cancel_panel();
                            return true;
                        case focus_slot::detail:
                            if( const entry_info *sel = selected_entry_ptr(); sel != nullptr ) {
                                return trigger_details_for( sel->key );
                            }
                            return true;
                        case focus_slot::list:
                        case focus_slot::action_button:
                            if( const entry_info *sel = selected_entry_ptr(); sel != nullptr ) {
                                const entry_info copy = *sel;
                                if( !copy.usable ) {
                                    set_denial_status( copy );
                                    return true;
                                }
                                return queue_primary_entry( copy );
                            }
                            return true;
                        case focus_slot::filter:
                            return true;
                    }
                    return true;
                case key_id::help_keys:
                    help_open = true;
                    help_open_requested = true;
                    help_close_requested = false;
                    return true;
                case key_id::dismiss:
                    if( handle_escape( context.filter_focused ) ) {
                        return true;
                    }
                    queue_cancel_panel();
                    return true;
                case key_id::hide_overlay:
                case key_id::invlet_use:
                case key_id::all_bindings:
                    return true;
            }
            return true;
        }

        auto handle_text( const char *text ) -> bool
        {
            if( !is_open_flag || text == nullptr || text[0] == '\0' ) {
                return false;
            }
            if( context_menu_active() || help_layer_open() ) {
                return true;
            }
            if( filter_focused_now() ) {
                return false;
            }
            if( text[1] == '\0' ) {
                const auto ch = text[0];
                if( std::isprint( static_cast<unsigned char>( ch ) ) != 0 ) {
                    apply_invlet( ch );
                }
            }
            return true;
        }

        auto handle_wheel( float delta ) -> bool
        {
            if( !is_open_flag || context_menu_active() || help_layer_open() ||
                visible.empty() ) {
                return false;
            }
            if( delta > 0.0f ) {
                viewport.move_up( visible.size() );
                scroll_to_selection = true;
                return true;
            }
            if( delta < 0.0f ) {
                viewport.move_down( visible.size() );
                scroll_to_selection = true;
                return true;
            }
            return false;
        }

        auto queue_mouse_button( bool down, float x, float y ) -> void
        {
            if( !is_open_flag ) {
                return;
            }
            queued_mouse_clicks.push_back( { .down = down, .x = x, .y = y } );
        }

        auto discard_pending_clicks() -> void
        {
            queued_mouse_clicks.clear();
            pressed_button = {};
        }

        auto draw() -> void
        {
            if( !is_open_flag || ImGui::GetCurrentContext() == nullptr ) {
                return;
            }
            if( g != nullptr && cata_imgui::is_open() &&
                ui2::shell::active() != ui2::shell::panel::none ) {
                // Another shell tab was picked from the top bar: yield this
                // panel instead of drawing over the newly selected one.
                close();
                return;
            }
            if( ui2::all_bindings::take_reopen_request() ) {
                reopen_key_table_after_all_bindings();
            }

            const auto sdl_menu_key_this_frame = context_menu_sdl_key_seen;
            context_menu_sdl_key_seen = false;
            drawn_focus_ring = false;
            tab_rects.clear();
            row_rects.clear();
            detail_action_rects.clear();
            list_clip_rect = {};
            detail_clip_rect = {};

            const ImVec2 display = ImGui::GetIO().DisplaySize;
            const auto font_scale = std::max( 1.0f, ImGui::GetStyle().FontScaleMain );
            const float workspace_top = ui2::shell::workspace_top();
            const auto placement = layout::centered_panel_placement( {
                .display = display,
                .size = ImVec2( std::min( display.x * 0.88f, 980.0f * font_scale ),
                                std::min( display.y * 0.84f, 640.0f * font_scale ) ),
                .top = workspace_top,
            } );

            ImGui::SetNextWindowPos( placement.pos, ImGuiCond_Always );
            ImGui::SetNextWindowSize( placement.size, ImGuiCond_Always );

            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse |
                                           ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoNavInputs;

            auto keep_open = true;
            auto frame_cancel = false;
            auto frame_detail_handled = false;
            auto frame_tab_handled = false;
            std::optional<entry_info> frame_primary_entry;
            const auto title = Traits::window_title();
            if( !ImGui::Begin( title.c_str(), &keep_open, flags ) ) {
                ImGui::End();
                if( !keep_open ) {
                    queue_cancel_panel();
                }
                return;
            }

            const int usable_count = static_cast<int>( std::ranges::count_if(
                                          visible, [this]( int idx ) {
                return idx >= 0 && static_cast<std::size_t>( idx ) < entries_list.size() &&
                       entries_list[static_cast<std::size_t>( idx )].usable;
            } ) );
            ImGui::TextDisabled( _( "当前显示 %d 项（可用 %d 项 / 总计 %d 项）" ),
                                 static_cast<int>( visible.size() ), usable_count,
                                 static_cast<int>( entries_list.size() ) );
            ImGui::SameLine();
            const auto *close_text = _( "关闭 (Esc)" );
            const auto close_w = ImGui::CalcTextSize( close_text ).x +
                                 ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
            const auto right_x = ImGui::GetWindowContentRegionMax().x - close_w;
            if( right_x > ImGui::GetCursorPosX() ) {
                ImGui::SetCursorPosX( right_x );
            }
            if( ImGui::Button( close_text ) ) {
                frame_cancel = true;
            }
            ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
            draw_focus_ring( focus == focus_slot::close_button );

            // Category tab bar: rendered with explicit tab buttons instead of
            // ImGui::BeginTabItem, which sets ImGuiButtonFlags_AllowOverlap and
            // drops any single click whose press arrives before a prior hover
            // frame has latched HoveredIdPreviousFrame.
            {
                const ImVec2 tabs_min = ImGui::GetCursorScreenPos();
                const std::array<category_tab, 4> tabs = {
                    category_tab::all,
                    static_cast<category_tab>( 1 ),
                    static_cast<category_tab>( 2 ),
                    static_cast<category_tab>( 3 ),
                };
                const ImVec4 col_tab = ImGui::GetStyleColorVec4( ImGuiCol_Tab );
                const ImVec4 col_tab_hovered = ImGui::GetStyleColorVec4( ImGuiCol_TabHovered );
                const ImVec4 col_tab_selected = ImGui::GetStyleColorVec4( ImGuiCol_TabSelected );
                auto tabs_max_x = tabs_min.x;
                auto tabs_max_y = tabs_min.y;
                for( std::size_t idx = 0; idx < tabs.size(); ++idx ) {
                    if( idx > 0 ) {
                        ImGui::SameLine( 0.0f, 4.0f );
                    }
                    const category_tab tab_item = tabs[idx];
                    const bool selected_tab = tab == tab_item;
                    const char *label = Traits::tab_label( tab_item );
                    const auto tab_id = string_format( "%s###ui2_%s_tab_%d", label,
                                                       Traits::id_name(),
                                                       static_cast<int>( tab_item ) );
                    ImGui::PushStyleColor( ImGuiCol_Button,
                                           selected_tab ? col_tab_selected : col_tab );
                    ImGui::PushStyleColor( ImGuiCol_ButtonHovered, col_tab_hovered );
                    ImGui::PushStyleColor( ImGuiCol_ButtonActive, col_tab_selected );
                    const auto clicked = ImGui::Button( tab_id.c_str() );
                    ImGui::PopStyleColor( 3 );
                    ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                    const ImVec2 btn_min = ImGui::GetItemRectMin();
                    const ImVec2 btn_max = ImGui::GetItemRectMax();
                    tabs_max_x = std::max( tabs_max_x, btn_max.x );
                    tabs_max_y = std::max( tabs_max_y, btn_max.y );
                    if( selected_tab ) {
                        ImGui::GetWindowDrawList()->AddRectFilled(
                            ImVec2( btn_min.x, btn_max.y - 2.0f ), btn_max,
                            ImGui::GetColorU32( style::accent ) );
                    }
                    tab_rects.push_back( {
                        .tab_index = static_cast<int>( tab_item ),
                        .label = label,
                        .selected = selected_tab,
                        .rect = rect_from_imvec( btn_min, btn_max ),
                    } );
                    if( clicked ) {
                        focus = focus_slot::tabs;
                        filter_focused = false;
                        set_tab( tab_item );
                        frame_tab_handled = true;
                    }
                }
                const ImVec2 tabs_max(
                    std::max( tabs_max_x,
                              ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x ),
                    tabs_max_y );
                if( focus == focus_slot::tabs ) {
                    draw_focus_rect( tabs_min, tabs_max );
                }
            }

            // Search filter bar.
            {
                const bool focus_filter_now = ( focus_sync && focus == focus_slot::filter ) ||
                                              request_filter_focus;
                if( focus_sync ) {
                    focus_sync = false;
                    ImGui::ClearActiveID();
                }
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted( _( "搜索过滤：" ) );
                ImGui::SameLine();
                if( focus_filter_now ) {
                    ImGui::SetKeyboardFocusHere();
                    request_filter_focus = false;
                }
                const auto *clear_label = _( "清空" );
                const auto clear_w = ImGui::CalcTextSize( clear_label ).x +
                                     ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
                const auto input_w = std::max( 120.0f, ImGui::GetContentRegionAvail().x - clear_w -
                                               ImGui::GetStyle().ItemSpacing.x );
                ImGui::SetNextItemWidth( input_w );
                const std::string filter_id = std::string( "##ui2_" ) + Traits::id_name() + "_filter";
                const auto edited = ImGui::InputTextWithHint(
                                        filter_id.c_str(),
                                        Traits::filter_hint(),
                                        filter_buf.data(), filter_buf.size() );
                ui2::interaction::hover_cursor( ui2::interaction::cursor::ibeam );
                if( ImGui::IsItemClicked( ImGuiMouseButton_Left ) ) {
                    filter_focused = true;
                    focus = focus_slot::filter;
                } else if( focus != focus_slot::filter ) {
                    if( ImGui::IsItemActive() ) {
                        ImGui::ClearActiveID();
                    }
                    filter_focused = false;
                } else if( ImGui::IsItemActive() ) {
                    filter_focused = true;
                }
                draw_focus_ring( focus == focus_slot::filter );
                if( edited ) {
                    rebuild_visible( true );
                    ensure_focus_valid();
                }
                ImGui::SameLine();
                const bool has_filter = filter_buf[0] != '\0';
                ImGui::BeginDisabled( !has_filter );
                if( ImGui::Button( clear_label ) ) {
                    set_filter( {} );
                }
                if( has_filter ) {
                    ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                }
                ImGui::EndDisabled();
            }

            ImGui::Separator();

            const auto keybar_on = get_option<bool>( "UI2_KEYBAR" );
            const auto footer_lines = ( status.empty() ? 0.0f : 1.4f ) +
                                      ( keybar_on ? 2.2f : 0.4f );
            const auto body_height = std::max( 120.0f,
                                               ImGui::GetContentRegionAvail().y -
                                               ImGui::GetTextLineHeightWithSpacing() * footer_lines );
            const auto total_w = ImGui::GetContentRegionAvail().x;
            const auto list_w = std::max( 240.0f, total_w * 0.62f );
            const auto detail_w = std::max( 180.0f,
                                            total_w - list_w - ImGui::GetStyle().ItemSpacing.x );

            // Left pane: item list built on ui2::list.
            {
                const ImVec2 list_min = ImGui::GetCursorScreenPos();
                const std::string list_id = std::string( "##ui2_" ) + Traits::id_name() + "_list";
                if( ImGui::BeginChild( list_id.c_str(), ImVec2( list_w, body_height ), true ) ) {
                    const auto child_pos = ImGui::GetWindowPos();
                    const auto child_size = ImGui::GetWindowSize();
                    list_clip_rect = rect_from_imvec(
                                         child_pos,
                                         ImVec2( child_pos.x + child_size.x,
                                                 child_pos.y + child_size.y ) );
                    const auto line_h = std::max( 1.0f, ImGui::GetTextLineHeightWithSpacing() );
                    viewport.maxitems = std::max( 1,
                                                  static_cast<int>( std::floor( body_height / line_h ) ) );
                    ui2::list::clamp_view( viewport, visible.size() );
                    if( entries_list.empty() ) {
                        ImGui::TextDisabled( "%s", Traits::empty_all() );
                    } else if( visible.empty() ) {
                        ImGui::TextDisabled( "%s", Traits::empty_filtered() );
                    } else {
                        const auto *action_btn_label = Traits::primary_label();
                        const auto action_btn_id = std::string( action_btn_label ) + "##ui2_" +
                                                   Traits::id_name() + "_row_primary";
                        const auto action_btn_w = ImGui::CalcTextSize( action_btn_label ).x +
                                                  ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
                        const auto avail_row_w =
                            std::max( 120.0f, ImGui::GetContentRegionAvail().x - action_btn_w -
                                      ImGui::GetStyle().ItemSpacing.x * 2.0f );
                        for( int display_row = 0;
                             display_row < static_cast<int>( visible.size() ); ++display_row ) {
                            const auto source_idx = visible[static_cast<std::size_t>( display_row )];
                            if( source_idx < 0 ||
                                static_cast<std::size_t>( source_idx ) >= entries_list.size() ) {
                                continue;
                            }
                            const entry_info &entry = entries_list[static_cast<std::size_t>( source_idx )];
                            const bool selected = display_row == viewport.selected;
                            const std::string letter_str = entry.invlet != '\0'
                                                           ? std::string( 1, entry.invlet )
                                                           : std::string();
                            const std::string meta = string_format( "[%s] %s",
                                                      entry.source_label.c_str(),
                                                      entry.category_name.c_str() );
                            const std::string suffix = row_suffix_for( entry );
                            const ui2::list::row_cells cells{
                                .letter = ui2::list::letter_cell( letter_str ),
                                .parent_marker = ui2::list::parent_marker( false ),
                                .selection_mark = {},
                                .name = entry.name,
                                .meta = meta,
                                .suffix = suffix,
                            };
                            const auto item_col = entry.usable ? entry.color : c_dark_gray;
                            const auto colors = ui2::list::colors_for(
                                                    selected, item_col, false, false, false, false );
                            const auto ev = ui2::list::draw_row( display_row, avail_row_w,
                                                                 selected, cells, colors );
                            const ImVec2 row_min = ImGui::GetItemRectMin();
                            const ImVec2 row_max = ImGui::GetItemRectMax();
                            if( selected && scroll_to_selection ) {
                                ImGui::SetScrollHereY( 0.35f );
                                scroll_to_selection = false;
                            }
                            if( ImGui::IsItemHovered() ) {
                                ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                            }
                            if( ev.clicked ) {
                                select_display_row( display_row );
                                focus = focus_slot::list;
                                filter_focused = false;
                                ensure_focus_valid();
                            }
                            if( ImGui::IsItemHovered() &&
                                ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) ) {
                                select_display_row( display_row );
                                if( !frame_primary_entry.has_value() ) {
                                    frame_primary_entry = entry;
                                }
                            }
                            if( ImGui::IsItemClicked( ImGuiMouseButton_Right ) ) {
                                select_display_row( display_row );
                                focus = focus_slot::list;
                                filter_focused = false;
                                context_menu_query = query_for_entry( &entry );
                                context_menu_pos = ImGui::GetIO().MousePos;
                                context_menu_requested = true;
                                context_menu_close_requested = false;
                            }
                            ImGui::SameLine();
                            ImGui::PushID( display_row );
                            ImGui::BeginDisabled( !entry.usable );
                            const auto action_clicked = ImGui::SmallButton( action_btn_id.c_str() );
                            if( entry.usable ) {
                                ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                            }
                            if( !entry.usable && !entry.denial.empty() &&
                                ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                                ImGui::SetTooltip( "%s", entry.denial.c_str() );
                            }
                            ImGui::EndDisabled();
                            const ImVec2 btn_min = ImGui::GetItemRectMin();
                            const ImVec2 btn_max = ImGui::GetItemRectMax();
                            if( selected && focus == focus_slot::action_button ) {
                                draw_focus_rect( btn_min, btn_max );
                            }
                            if( action_clicked && entry.usable ) {
                                select_display_row( display_row );
                                dispatch_row_action_in_frame( query_for_entry( &entry ),
                                                              row_action_id::primary,
                                                              frame_primary_entry );
                            }
                            ImGui::PopID();
                            row_rects.push_back( {
                                .display_row = display_row,
                                .source_index = source_idx,
                                .key = entry.key,
                                .rect = rect_from_imvec( row_min, row_max ),
                                .action_button_rect = rect_from_imvec( btn_min, btn_max ),
                            } );
                        }
                    }
                    list_scroll_y = ImGui::GetScrollY();
                }
                ImGui::EndChild();
                const ImVec2 list_max( list_min.x + list_w, list_min.y + body_height );
                if( focus == focus_slot::list ) {
                    draw_focus_rect( list_min, list_max );
                }
            }

            ImGui::SameLine();

            // Right pane: selected entry details and inline actions from the
            // same catalog the context menu uses.
            const auto action_query = row_action_query_now();
            const auto action_items = row_action_items( action_query );
            inline_row_action_query = action_query;
            inline_row_actions = action_items;
            {
                const ImVec2 detail_min = ImGui::GetCursorScreenPos();
                const std::string detail_id = std::string( "##ui2_" ) + Traits::id_name() + "_detail";
                if( ImGui::BeginChild( detail_id.c_str(), ImVec2( detail_w, body_height ), true ) ) {
                    const auto child_pos = ImGui::GetWindowPos();
                    const auto child_size = ImGui::GetWindowSize();
                    detail_clip_rect = rect_from_imvec(
                                           child_pos,
                                           ImVec2( child_pos.x + child_size.x,
                                                   child_pos.y + child_size.y ) );
                    if( scroll_detail_top ) {
                        ImGui::SetScrollY( 0.0f );
                        scroll_detail_top = false;
                    }
                    if( const entry_info *sel = selected_entry_ptr(); sel != nullptr ) {
                        ImGui::TextWrapped( "%s", sel->name.c_str() );
                        if( sel->invlet != '\0' ) {
                            ImGui::TextDisabled( _( "热键：%c · 来源：%s" ),
                                                 sel->invlet, sel->source_label.c_str() );
                        } else {
                            ImGui::TextDisabled( _( "来源：%s" ), sel->source_label.c_str() );
                        }
                        if( !sel->usable ) {
                            ImGui::TextColored( style::danger, _( "不可用：%s" ),
                                                sel->denial.c_str() );
                        }
                        for( std::size_t i = 0; i < action_items.size(); ++i ) {
                            if( i > 0 ) {
                                ImGui::SameLine();
                            }
                            const auto &act = action_items[i];
                            ImGui::BeginDisabled( !act.enabled );
                            const auto btn_id = act.label + "##ui2_" + Traits::id_name() +
                                                "_detail_" + act.action_id;
                            const auto pressed = ImGui::Button( btn_id.c_str() );
                            if( act.enabled ) {
                                ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                            }
                            if( !act.enabled && !act.reason.empty() &&
                                ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                                ImGui::SetTooltip( "%s", act.reason.c_str() );
                            }
                            ImGui::EndDisabled();
                            detail_action_rects.push_back( {
                                .id = act.id,
                                .action_id = act.action_id,
                                .key = action_query.key,
                                .enabled = act.enabled,
                                .rect = rect_from_imvec( ImGui::GetItemRectMin(),
                                                         ImGui::GetItemRectMax() ),
                            } );
                            if( pressed && act.enabled ) {
                                dispatch_row_action_in_frame( action_query, act.id,
                                                              frame_primary_entry );
                                if( act.id == row_action_id::details ) {
                                    frame_detail_handled = true;
                                }
                            }
                        }
                        ImGui::Separator();
                        if( !sel->detail_text.empty() ) {
                            ImGui::TextWrapped( "%s", sel->detail_text.c_str() );
                        } else {
                            ImGui::TextDisabled( "%s", _( "无更多物品说明。" ) );
                        }
                    } else {
                        ImGui::TextDisabled( "%s", Traits::select_hint() );
                    }
                }
                ImGui::EndChild();
                const ImVec2 detail_max( detail_min.x + detail_w, detail_min.y + body_height );
                if( focus == focus_slot::detail ) {
                    draw_focus_rect( detail_min, detail_max );
                }
            }

            if( !status.empty() ) {
                ImGui::TextColored( status_error ? style::warning : style::accent,
                                    "%s", status.c_str() );
            }

            const auto key_context = context_from_state();
            keybar_shown.clear();
            if( keybar_on ) {
                keybar_shown = keybar_text( key_context );
                ImGui::Separator();
                ImGui::TextWrapped( "%s", keybar_shown.c_str() );
            }

            draw_context_menu( sdl_menu_key_this_frame, frame_primary_entry );
            draw_key_table( display );
            resolve_queued_mouse_clicks( action_query, frame_primary_entry,
                                         frame_detail_handled, frame_tab_handled );

            ImGui::End();

            if( frame_primary_entry.has_value() ) {
                queue_primary_entry( *frame_primary_entry );
            } else if( frame_cancel || !keep_open ) {
                queue_cancel_panel();
            }
        }

        auto row_rects_for_test() const -> const std::vector<row_rect> &
        {
            return row_rects;
        }

        auto detail_action_rects_for_test() const -> const std::vector<detail_action_rect> &
        {
            return detail_action_rects;
        }

        auto tab_rects_for_test() const -> const std::vector<tab_rect> &
        {
            return tab_rects;
        }

        auto context_menu_state_for_test() const -> const context_menu_state &
        {
            return menu_state;
        }

        auto context_menu_open() const -> bool
        {
            return context_menu_active();
        }

        auto inline_row_actions_for_test() const -> std::vector<row_action_item>
        {
            return inline_row_actions;
        }

        auto inline_row_action_query_for_test() const -> row_action_query
        {
            return inline_row_action_query;
        }

        auto status_message_for_test() const -> std::string
        {
            return status;
        }

        auto details_viewed_key_for_test() const -> std::string
        {
            return details_viewed_key;
        }

    private:
        struct queued_action {
            bool active = false;
            bool cancel_only = false;
            item *ptr = nullptr;
            std::string key;
            std::string name;
        };

        struct raw_mouse_click {
            bool down = false;
            float x = 0.0f;
            float y = 0.0f;
        };

        enum class hit_button_kind : std::uint8_t {
            none = 0,
            category_tab,
            inline_primary,
            detail_action,
            context_menu_item,
            context_menu_cancel,
        };

        struct hit_button_target {
            hit_button_kind kind = hit_button_kind::none;
            int display_row = -1;
            row_action_id action_id = row_action_id::primary;
            std::string key;

            auto valid() const -> bool { return kind != hit_button_kind::none && !key.empty(); }
            auto matches( const hit_button_target &other ) const -> bool {
                return valid() && kind == other.kind && key == other.key &&
                       display_row == other.display_row && action_id == other.action_id;
            }
        };

        bool is_open_flag = false;
        std::vector<entry_info> entries_list;
        std::vector<int> visible;
        ui2::list::viewport viewport;
        category_tab tab = category_tab::all;
        category_tab applied_tab = category_tab::all;
        std::array<char, 128> filter_buf{};
        std::string applied_filter;
        bool filter_focused = false;
        bool request_filter_focus = false;
        focus_slot focus = focus_slot::list;
        bool focus_sync = false;
        bool drawn_focus_ring = false;
        bool scroll_to_selection = false;
        float list_scroll_y = 0.0f;

        bool help_open = false;
        bool help_open_requested = false;
        bool help_close_requested = false;
        ImGuiID help_popup_id = 0;

        bool context_menu_requested = false;
        bool context_menu_close_requested = false;
        bool context_menu_open_state = false;
        bool context_menu_sdl_key_seen = false;
        ImVec2 context_menu_pos{ 0.0f, 0.0f };
        int context_menu_cursor = -1;
        row_action_query context_menu_query;
        context_menu_state menu_state;
        std::vector<tab_rect> tab_rects;
        std::vector<row_rect> row_rects;
        std::vector<detail_action_rect> detail_action_rects;
        context_menu_rect list_clip_rect;
        context_menu_rect detail_clip_rect;
        std::vector<raw_mouse_click> queued_mouse_clicks;
        hit_button_target pressed_button;

        std::string keybar_shown;
        std::vector<row_action_item> inline_row_actions;
        row_action_query inline_row_action_query;
        std::string status;
        bool status_error = false;
        std::string details_viewed_key;
        bool scroll_detail_top = false;

        queued_action pending;

        auto context_menu_active() const -> bool
        {
            return context_menu_open_state || context_menu_requested ||
                   context_menu_close_requested;
        }

        auto help_layer_open() const -> bool
        {
            return help_open || help_open_requested;
        }

        auto clear_context_menu() -> void
        {
            context_menu_requested = false;
            context_menu_close_requested = false;
            context_menu_open_state = false;
            context_menu_sdl_key_seen = false;
            context_menu_pos = ImVec2( 0.0f, 0.0f );
            context_menu_cursor = -1;
            context_menu_query = {};
            menu_state = {};
            tab_rects.clear();
            row_rects.clear();
            detail_action_rects.clear();
            list_clip_rect = {};
            detail_clip_rect = {};
            queued_mouse_clicks.clear();
            pressed_button = {};
        }

        auto clear_layer_state() -> void
        {
            help_open = false;
            help_open_requested = false;
            help_close_requested = false;
            help_popup_id = 0;
            filter_focused = false;
            request_filter_focus = false;
            focus = focus_slot::list;
            focus_sync = false;
            drawn_focus_ring = false;
            scroll_to_selection = false;
            scroll_detail_top = false;
            keybar_shown.clear();
            inline_row_actions.clear();
            inline_row_action_query = {};
            clear_context_menu();
        }

        auto selected_entry_ptr() const -> const entry_info *
        {
            const auto source_index = ui2::list::true_index( visible, viewport.selected );
            if( source_index < 0 ||
                static_cast<std::size_t>( source_index ) >= entries_list.size() ) {
                return nullptr;
            }
            return &entries_list[static_cast<std::size_t>( source_index )];
        }

        auto filter_matches( const entry_info &entry, const std::string &query ) const -> bool
        {
            if( query.empty() ) {
                return true;
            }
            return contains_icase( entry.name, query ) ||
                   contains_icase( entry.category_name, query ) ||
                   contains_icase( entry.source_label, query ) ||
                   contains_icase( entry.denial, query ) ||
                   contains_icase( entry.skill_name, query );
        }

        auto rebuild_visible( bool force_reset ) -> void
        {
            const std::string query = filter_text();
            const bool tab_changed = tab != applied_tab;
            const bool query_changed = query != applied_filter;
            const bool reset_requested = force_reset || tab_changed || query_changed;

            std::string old_key;
            if( const entry_info *cur = selected_entry_ptr(); cur != nullptr ) {
                old_key = cur->key;
            }

            auto next_visible = ui2::list::view_indices( entries_list.size(), {
                .keep = [&query, this]( std::size_t idx ) {
                    return Traits::matches_tab( entries_list[idx], tab ) &&
                           filter_matches( entries_list[idx], query );
                },
                .key_of = [this]( std::size_t idx ) {
                    return Traits::sort_key( entries_list[idx] );
                },
                .order = ui2::list::sort_order::name,
            } );
            visible = std::move( next_visible );
            applied_tab = tab;
            applied_filter = query;

            if( visible.empty() ) {
                ui2::list::reset_view( viewport );
                return;
            }
            if( reset_requested || old_key.empty() ) {
                ui2::list::reset_view( viewport );
                ui2::list::clamp_view( viewport, visible.size() );
                return;
            }
            for( std::size_t display_row = 0; display_row < visible.size(); ++display_row ) {
                const auto idx = static_cast<std::size_t>( visible[display_row] );
                if( idx < entries_list.size() && entries_list[idx].key == old_key ) {
                    viewport.selected = static_cast<int>( display_row );
                    ui2::list::clamp_view( viewport, visible.size() );
                    return;
                }
            }
            ui2::list::reset_view( viewport );
            ui2::list::clamp_view( viewport, visible.size() );
        }

        auto ensure_focus_valid() -> void
        {
            const auto context = context_from_state();
            if( !focus_enabled( focus, context ) ) {
                focus = focus_slot::list;
                focus_sync = true;
            }
        }

        auto query_for_entry( const entry_info *entry ) const -> row_action_query
        {
            if( entry == nullptr ) {
                return {};
            }
            return {
                .has_selection = true,
                .usable = entry->usable,
                .denial = entry->denial,
                .key = entry->key,
            };
        }

        auto set_denial_status( const entry_info &entry ) -> void
        {
            status = entry.denial.empty() ? std::string( _( "该物品当前不可用" ) ) : entry.denial;
            status_error = true;
        }

        auto queue_primary_entry( const entry_info &entry ) -> bool
        {
            if( !entry.usable ) {
                set_denial_status( entry );
                return false;
            }
            pending = {
                .active = true,
                .cancel_only = false,
                .ptr = entry.ptr,
                .key = entry.key,
                .name = entry.name,
            };
            status = string_format( Traits::prepared_text(), entry.name );
            status_error = false;
            close();
            ui2::shell::return_to_game();
            return true;
        }

        auto queue_cancel_panel() -> void
        {
            pending = {
                .active = true,
                .cancel_only = true,
            };
            close();
            ui2::shell::return_to_game();
        }

        auto trigger_details_for( const std::string &key ) -> bool
        {
            if( key.empty() ) {
                return false;
            }
            details_viewed_key = key;
            scroll_detail_top = true;
            focus = focus_slot::detail;
            focus_sync = true;
            status = _( "已在右侧定位物品详情" );
            status_error = false;
            return true;
        }

        auto find_entry_by_key( const std::string &key ) const -> const entry_info *
        {
            namespace ranges = std::ranges;
            const auto it = ranges::find_if( entries_list, [&key]( const entry_info & entry ) {
                return entry.key == key;
            } );
            return it != entries_list.end() ? &*it : nullptr;
        }

        auto select_display_row( int display_row ) -> void
        {
            if( !ui2::list::valid( visible, display_row ) ) {
                return;
            }
            viewport.focus( display_row );
            ui2::list::clamp_view( viewport, visible.size() );
            scroll_to_selection = true;
        }

        auto switch_tab_delta( int delta ) -> bool
        {
            constexpr auto count = Traits::tab_count;
            auto index = ( static_cast<int>( tab ) + delta ) % count;
            if( index < 0 ) {
                index += count;
            }
            const auto next = static_cast<category_tab>( index );
            if( next == tab ) {
                return false;
            }
            tab = next;
            scroll_to_selection = true;
            rebuild_visible( true );
            ensure_focus_valid();
            return true;
        }

        auto context_menu_entry_enabled( const std::vector<row_action_item> &items,
                                         int index ) const -> bool
        {
            if( index < 0 || index > static_cast<int>( items.size() ) ) {
                return false;
            }
            if( index == static_cast<int>( items.size() ) ) {
                return true;
            }
            return items[static_cast<std::size_t>( index )].enabled;
        }

        auto context_menu_first_enabled( const std::vector<row_action_item> &items ) const -> int
        {
            for( int index = 0; index < static_cast<int>( items.size() ); ++index ) {
                if( items[static_cast<std::size_t>( index )].enabled ) {
                    return index;
                }
            }
            return static_cast<int>( items.size() );
        }

        auto context_menu_move_cursor( const std::vector<row_action_item> &items, int delta ) -> void
        {
            const auto total = static_cast<int>( items.size() ) + 1;
            if( total <= 0 || delta == 0 ) {
                return;
            }
            auto start = context_menu_cursor;
            if( start < 0 || start >= total ) {
                start = delta > 0 ? -1 : total;
            }
            for( int step = 1; step <= total; ++step ) {
                int index = ( start + delta * step ) % total;
                if( index < 0 ) {
                    index += total;
                }
                if( context_menu_entry_enabled( items, index ) ) {
                    context_menu_cursor = index;
                    return;
                }
            }
        }

        auto dispatch_row_action_in_frame( const row_action_query &query, row_action_id id,
                                           std::optional<entry_info> &deferred_primary ) -> bool
        {
            if( !query.has_selection || query.key.empty() ) {
                return false;
            }
            const entry_info *entry = find_entry_by_key( query.key );
            if( entry == nullptr ) {
                return false;
            }
            switch( id ) {
                case row_action_id::primary:
                    if( !entry->usable ) {
                        set_denial_status( *entry );
                        return false;
                    }
                    if( !deferred_primary.has_value() ) {
                        deferred_primary = *entry;
                    }
                    return true;
                case row_action_id::details:
                    return trigger_details_for( entry->key );
            }
            return false;
        }

        auto rect_contains( const context_menu_rect &rect, float x, float y ) const -> bool
        {
            return rect.x1 > rect.x0 && rect.y1 > rect.y0 &&
                   x >= rect.x0 && x <= rect.x1 && y >= rect.y0 && y <= rect.y1;
        }

        auto hit_test_context_menu( float x, float y ) const -> hit_button_target
        {
            if( !menu_state.valid || !rect_contains( menu_state.window, x, y ) ) {
                return {};
            }
            for( std::size_t idx = 0; idx < menu_state.items.size(); ++idx ) {
                const auto &item = menu_state.items[idx];
                if( rect_contains( item.rect, x, y ) ) {
                    return {
                        .kind = hit_button_kind::context_menu_item,
                        .display_row = static_cast<int>( idx ),
                        .action_id = item.id,
                        .key = context_menu_query.key.empty() ? item.action_id : context_menu_query.key,
                    };
                }
            }
            if( menu_state.cancel_visible && rect_contains( menu_state.cancel_rect, x, y ) ) {
                return {
                    .kind = hit_button_kind::context_menu_cancel,
                    .display_row = static_cast<int>( menu_state.items.size() ),
                    .action_id = row_action_id::primary,
                    .key = "cancel",
                };
            }
            return {};
        }

        auto hit_test_action_button( float x, float y ) const -> hit_button_target
        {
            for( const auto &tab_btn : tab_rects ) {
                if( rect_contains( tab_btn.rect, x, y ) ) {
                    return {
                        .kind = hit_button_kind::category_tab,
                        .display_row = tab_btn.tab_index,
                        .action_id = row_action_id::primary,
                        .key = string_format( "tab:%d", tab_btn.tab_index ),
                    };
                }
            }
            if( rect_contains( list_clip_rect, x, y ) ) {
                for( const auto &row : row_rects ) {
                    if( rect_contains( row.action_button_rect, x, y ) ) {
                        return {
                            .kind = hit_button_kind::inline_primary,
                            .display_row = row.display_row,
                            .action_id = row_action_id::primary,
                            .key = row.key,
                        };
                    }
                }
            }
            if( rect_contains( detail_clip_rect, x, y ) ) {
                for( const auto &btn : detail_action_rects ) {
                    if( rect_contains( btn.rect, x, y ) ) {
                        return {
                            .kind = hit_button_kind::detail_action,
                            .display_row = -1,
                            .action_id = btn.id,
                            .key = btn.key,
                        };
                    }
                }
            }
            return {};
        }

        auto resolve_queued_mouse_clicks( const row_action_query &action_query,
                                          std::optional<entry_info> &frame_primary_entry,
                                          bool &frame_detail_handled,
                                          bool &frame_tab_handled ) -> void
        {
            if( queued_mouse_clicks.empty() ) {
                return;
            }
            const auto clicks = std::move( queued_mouse_clicks );
            queued_mouse_clicks.clear();
            const bool popup_open = context_menu_active() || help_layer_open() ||
                                    ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId |
                                                        ImGuiPopupFlags_AnyPopupLevel );
            if( popup_open ) {
                pressed_button = {};
                return;
            }
            for( const auto &click : clicks ) {
                const auto hit = hit_test_action_button( click.x, click.y );
                if( click.down ) {
                    pressed_button = hit;
                    continue;
                }
                const auto matched = pressed_button.matches( hit );
                pressed_button = {};
                if( !matched ) {
                    continue;
                }
                if( hit.kind == hit_button_kind::category_tab ) {
                    if( !frame_tab_handled && hit.display_row >= 0 &&
                        hit.display_row < Traits::tab_count ) {
                        focus = focus_slot::tabs;
                        filter_focused = false;
                        set_tab( static_cast<category_tab>( hit.display_row ) );
                        frame_tab_handled = true;
                    }
                } else if( hit.kind == hit_button_kind::inline_primary ) {
                    if( !frame_primary_entry.has_value() ) {
                        const entry_info *entry = find_entry_by_key( hit.key );
                        if( entry != nullptr && entry->usable ) {
                            select_display_row( hit.display_row );
                            dispatch_row_action_in_frame( query_for_entry( entry ),
                                                          row_action_id::primary,
                                                          frame_primary_entry );
                        }
                    }
                } else if( hit.kind == hit_button_kind::detail_action ) {
                    if( hit.action_id == row_action_id::primary ) {
                        if( !frame_primary_entry.has_value() ) {
                            dispatch_row_action_in_frame( action_query, row_action_id::primary,
                                                          frame_primary_entry );
                        }
                    } else if( hit.action_id == row_action_id::details && !frame_detail_handled ) {
                        dispatch_row_action_in_frame( action_query, row_action_id::details,
                                                      frame_primary_entry );
                        frame_detail_handled = true;
                    }
                }
            }
        }

        auto context_menu_activate_cursor( const row_action_query &query,
                                           const std::vector<row_action_item> &items ) -> void
        {
            const auto cancel_index = static_cast<int>( items.size() );
            if( context_menu_cursor >= 0 && context_menu_cursor < cancel_index ) {
                const auto &item = items[static_cast<std::size_t>( context_menu_cursor )];
                if( item.enabled ) {
                    activate_row_action( query, item.id );
                    context_menu_close_requested = true;
                }
                return;
            }
            if( context_menu_cursor == cancel_index ) {
                context_menu_close_requested = true;
            }
        }

        auto draw_focus_rect( const ImVec2 &min_pt, const ImVec2 &max_pt ) -> void
        {
            ImGui::GetWindowDrawList()->AddRect(
                ImVec2( min_pt.x - 2.0f, min_pt.y - 2.0f ),
                ImVec2( max_pt.x + 2.0f, max_pt.y + 2.0f ),
                ImGui::GetColorU32( ImVec4( 1.0f, 0.78f, 0.25f, 1.0f ) ), 2.0f, 0, 2.0f );
            drawn_focus_ring = true;
        }

        auto draw_focus_ring( bool focused ) -> void
        {
            if( !focused ) {
                return;
            }
            draw_focus_rect( ImGui::GetItemRectMin(), ImGui::GetItemRectMax() );
        }

        auto rect_from_imvec( const ImVec2 &min_pt, const ImVec2 &max_pt ) const -> context_menu_rect
        {
            return { .x0 = min_pt.x, .y0 = min_pt.y, .x1 = max_pt.x, .y1 = max_pt.y };
        }

        auto draw_key_table( const ImVec2 &display ) -> void
        {
            const auto help_title = Traits::key_table_title();
            if( help_open && help_open_requested ) {
                help_popup_id = ImGui::GetCurrentWindow()->GetID( help_title.c_str() );
                ImGui::OpenPopup( help_title.c_str() );
                help_open_requested = false;
            }
            const ui2::layout::panel_placement key_table_placement =
                ui2::layout::centered_panel_placement( {
                .display = display,
                .size = ui2::layout::key_table_size( display, ImGui::GetStyle().FontScaleMain ),
                .top = ui2::shell::workspace_top(),
            } );
            ImGui::SetNextWindowPos( key_table_placement.pos, ImGuiCond_Always );
            ImGui::SetNextWindowSize( key_table_placement.size, ImGuiCond_Always );
            if( ImGui::BeginPopupModal( help_title.c_str(), nullptr,
                                        ImGuiWindowFlags_NoSavedSettings ) ) {
                ImGui::TextDisabled( "%s", Traits::key_table_note() );
                const std::array<std::pair<key_group, const char *>, 3> groups = { {
                    { key_group::nav, _( "导航" ) },
                    { key_group::action, _( "选择与执行" ) },
                    { key_group::panel, _( "过滤与面板" ) },
                } };
                const auto footer_height = layout::key_table_footer_height( 1, 1 );
                const std::string table_child_id = std::string( "##ui2_" ) + Traits::id_name() +
                                                   "_keytable";
                if( ImGui::BeginChild( table_child_id.c_str(), ImVec2( 0.0f, -footer_height ),
                                       false ) ) {
                    for( const auto &[group, group_title] : groups ) {
                        ImGui::Spacing();
                        ImGui::SeparatorText( group_title );
                        for( const auto &entry : key_table_entries() ) {
                            if( entry.id != key_id::all_bindings && entry.group == group ) {
                                ImGui::Text( "%s —— %s", entry.label.c_str(), entry.action.c_str() );
                            }
                        }
                    }
                }
                ImGui::EndChild();
                ImGui::Separator();
                const auto footer = key_table_all_bindings();
                const auto footer_button = footer.action + "##ui2_" + Traits::id_name() +
                                           "_all_bindings";
                if( ImGui::Button( footer_button.c_str() ) ) {
                    open_key_table_all_bindings();
                }
                ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", footer.hint.c_str() );
                ImGui::Separator();
                ImGui::TextDisabled( "%s", Traits::key_table_footer_note() );
                if( help_close_requested ) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            const auto popup_open = ImGui::IsPopupOpen( help_title.c_str() );
            if( help_close_requested ) {
                help_close_requested = false;
                help_open = false;
            } else if( !popup_open && !help_open_requested ) {
                help_open = false;
            }
        }

        auto draw_context_menu( bool sdl_menu_key_this_frame,
                                std::optional<entry_info> &deferred_primary ) -> void
        {
            menu_state = {};
            menu_state.pointer = {
                .x0 = context_menu_pos.x, .y0 = context_menu_pos.y,
                .x1 = context_menu_pos.x, .y1 = context_menu_pos.y,
            };
            const std::string row_menu_id_str = std::string( "##ui2_" ) + Traits::id_name() +
                                                "_row_context";
            const auto *row_menu_id = row_menu_id_str.c_str();
            const auto opened_now = context_menu_requested;
            const auto menu_items = context_menu_row_actions( context_menu_query );
            if( opened_now ) {
                context_menu_requested = false;
                ImGui::OpenPopup( row_menu_id );
                context_menu_cursor = context_menu_first_enabled( menu_items );
            }
            if( opened_now || context_menu_open_state || context_menu_close_requested ) {
                if( !sdl_menu_key_this_frame && context_menu_open_state ) {
                    if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) ) {
                        context_menu_close_requested = true;
                    } else if( ImGui::IsKeyPressed( ImGuiKey_UpArrow, false ) ) {
                        context_menu_move_cursor( menu_items, -1 );
                    } else if( ImGui::IsKeyPressed( ImGuiKey_DownArrow, false ) ) {
                        context_menu_move_cursor( menu_items, 1 );
                    } else if( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
                               ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
                        context_menu_activate_cursor( context_menu_query, menu_items );
                    }
                }
                const auto *cancel_label = _( "取消" );
                const ImGuiStyle &menu_style = ImGui::GetStyle();
                auto text_width = ImGui::CalcTextSize( cancel_label ).x;
                for( const auto &item : menu_items ) {
                    const std::string label = item.enabled || item.reason.empty()
                                              ? item.label
                                              : string_format( "%s（%s）", item.label.c_str(),
                                                               item.reason.c_str() );
                    text_width = std::max( text_width, ImGui::CalcTextSize( label.c_str() ).x );
                }
                const float item_h = std::max( ImGui::GetFrameHeight(),
                                               ImGui::GetTextLineHeight() +
                                               menu_style.FramePadding.y * 2.0f );
                const float min_menu_w = std::max(
                                             180.0f,
                                             text_width + menu_style.FramePadding.x * 2.0f + 24.0f );
                const ImVec2 estimate(
                    min_menu_w + 12.0f,
                    ( static_cast<float>( menu_items.size() ) + 1.0f ) *
                    ( item_h + menu_style.ItemSpacing.y ) + 24.0f );
                const ImVec2 display = ImGui::GetIO().DisplaySize;
                const float min_y = ui2::shell::workspace_top();
                ImVec2 menu_pos( context_menu_pos.x, context_menu_pos.y );
                if( menu_pos.x + estimate.x > display.x ) {
                    menu_pos.x = context_menu_pos.x - estimate.x;
                }
                if( menu_pos.y + estimate.y > display.y ) {
                    menu_pos.y = context_menu_pos.y - estimate.y;
                }
                menu_pos.x = std::clamp( menu_pos.x, 0.0f,
                                        std::max( 0.0f, display.x - estimate.x ) );
                menu_pos.y = std::clamp( menu_pos.y, min_y,
                                        std::max( min_y, display.y - estimate.y ) );
                ImGui::SetNextWindowPos( menu_pos, ImGuiCond_Always );
                ImGui::SetNextWindowSizeConstraints( ImVec2( min_menu_w, 0.0f ),
                                                     ImVec2( display.x, display.y ) );
                ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 6.0f, 6.0f ) );
                ImGui::PushStyleVar( ImGuiStyleVar_SelectableTextAlign, ImVec2( 0.0f, 0.5f ) );
                const ImGuiWindowFlags popup_flags = ImGuiWindowFlags_NoNavInputs |
                                                     ImGuiWindowFlags_NoMove;
                if( ImGui::BeginPopup( row_menu_id, popup_flags ) ) {
                    menu_state.valid = true;
                    const ImVec2 win_pos = ImGui::GetWindowPos();
                    const ImVec2 win_size = ImGui::GetWindowSize();
                    menu_state.window = {
                        .x0 = win_pos.x, .y0 = win_pos.y,
                        .x1 = win_pos.x + win_size.x, .y1 = win_pos.y + win_size.y,
                    };
                    if( context_menu_cursor < 0 ||
                        context_menu_cursor > static_cast<int>( menu_items.size() ) ) {
                        context_menu_cursor = context_menu_first_enabled( menu_items );
                    }
                    const float item_w = std::max( min_menu_w - 12.0f,
                                                   ImGui::GetContentRegionAvail().x );
                    auto close_requested = context_menu_close_requested;
                    auto frame_menu_handled = false;
                    for( std::size_t index = 0; index < menu_items.size(); ++index ) {
                        const auto &item = menu_items[index];
                        const std::string label = item.enabled || item.reason.empty()
                                                  ? item.label
                                                  : string_format( "%s（%s）", item.label.c_str(),
                                                                   item.reason.c_str() );
                        const std::string item_id = label + "###ui2_" + Traits::id_name() +
                                                    "_ctx_" + item.action_id;
                        ImGui::BeginDisabled( !item.enabled );
                        const auto chosen = ImGui::Selectable(
                                                item_id.c_str(), false,
                                                ImGuiSelectableFlags_NoAutoClosePopups,
                                                ImVec2( item_w, item_h ) );
                        if( item.enabled ) {
                            ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                        }
                        if( !item.enabled && !item.reason.empty() &&
                            ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) ) {
                            ImGui::SetTooltip( "%s", item.reason.c_str() );
                        }
                        ImGui::EndDisabled();
                        const ImVec2 item_min = ImGui::GetItemRectMin();
                        const ImVec2 item_max = ImGui::GetItemRectMax();
                        menu_state.items.push_back( {
                            .id = item.id,
                            .action_id = item.action_id,
                            .label = label,
                            .enabled = item.enabled,
                            .reason = item.reason,
                            .rect = rect_from_imvec( item_min, item_max ),
                        } );
                        if( context_menu_cursor == static_cast<int>( index ) ) {
                            ImGui::GetWindowDrawList()->AddRect(
                                item_min, item_max, ImGui::GetColorU32( style::accent ), 0.0f, 0, 1.5f );
                        }
                        if( chosen && !close_requested && item.enabled ) {
                            dispatch_row_action_in_frame( context_menu_query, item.id,
                                                          deferred_primary );
                            context_menu_close_requested = true;
                            close_requested = true;
                            frame_menu_handled = true;
                        }
                    }
                    ImGui::Separator();
                    const std::string cancel_id = std::string( cancel_label ) + "###ui2_" +
                                                  Traits::id_name() + "_ctx_cancel";
                    const auto cancel_chosen = ImGui::Selectable(
                                                   cancel_id.c_str(), false,
                                                   ImGuiSelectableFlags_NoAutoClosePopups,
                                                   ImVec2( item_w, item_h ) );
                    ui2::interaction::hover_cursor( ui2::interaction::cursor::hand );
                    const ImVec2 cancel_min = ImGui::GetItemRectMin();
                    const ImVec2 cancel_max = ImGui::GetItemRectMax();
                    menu_state.cancel_visible = true;
                    menu_state.cancel_rect = rect_from_imvec( cancel_min, cancel_max );
                    if( context_menu_cursor == static_cast<int>( menu_items.size() ) ) {
                        ImGui::GetWindowDrawList()->AddRect(
                            cancel_min, cancel_max, ImGui::GetColorU32( style::accent ),
                            0.0f, 0, 1.5f );
                    }
                    if( cancel_chosen ) {
                        context_menu_close_requested = true;
                        close_requested = true;
                        frame_menu_handled = true;
                    }
                    if( opened_now ) {
                        queued_mouse_clicks.clear();
                        pressed_button = {};
                    } else if( !help_layer_open() && !queued_mouse_clicks.empty() ) {
                        const auto clicks = std::move( queued_mouse_clicks );
                        queued_mouse_clicks.clear();
                        for( const auto &click : clicks ) {
                            const auto hit = hit_test_context_menu( click.x, click.y );
                            if( click.down ) {
                                pressed_button = hit;
                                continue;
                            }
                            const auto matched = pressed_button.matches( hit );
                            pressed_button = {};
                            if( !matched || frame_menu_handled || close_requested ) {
                                continue;
                            }
                            if( hit.kind == hit_button_kind::context_menu_item &&
                                hit.display_row >= 0 &&
                                static_cast<std::size_t>( hit.display_row ) < menu_items.size() ) {
                                const auto &item = menu_items[static_cast<std::size_t>( hit.display_row )];
                                if( item.enabled ) {
                                    dispatch_row_action_in_frame( context_menu_query, item.id,
                                                                  deferred_primary );
                                    context_menu_close_requested = true;
                                    close_requested = true;
                                    frame_menu_handled = true;
                                }
                            } else if( hit.kind == hit_button_kind::context_menu_cancel ) {
                                context_menu_close_requested = true;
                                close_requested = true;
                                frame_menu_handled = true;
                            }
                        }
                    }
                    if( close_requested ) {
                        context_menu_close_requested = true;
                    }
                    if( context_menu_close_requested ) {
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndPopup();
                } else {
                    // The popup just closed (e.g. from an outside click); drop
                    // any queued left clicks from this frame so the dismissal
                    // click cannot leak through onto a tab or inline button.
                    queued_mouse_clicks.clear();
                    pressed_button = {};
                }
                ImGui::PopStyleVar( 2 );
                context_menu_open_state = ImGui::IsPopupOpen( row_menu_id );
                if( !context_menu_open_state ) {
                    context_menu_cursor = -1;
                }
                context_menu_close_requested = false;
            } else {
                context_menu_open_state = false;
                context_menu_cursor = -1;
                context_menu_close_requested = false;
            }
            menu_state.open = context_menu_open_state;
            menu_state.cursor = context_menu_cursor;
        }
};

auto consume_engine() -> panel_engine<consume_traits> &
{
    return panel_engine<consume_traits>::instance();
}

auto read_engine() -> panel_engine<read_traits> &
{
    return panel_engine<read_traits>::instance();
}

} // namespace

namespace consume
{

auto available() -> bool
{
    return consume_engine().available();
}

auto collect_entries( avatar &you ) -> std::vector<entry_info>
{
    return consume_engine().collect( you );
}

auto try_open_for_avatar( avatar &you ) -> bool
{
    if( !consume_engine().available() ) {
        return false;
    }
    read::set_open( false );
    ui2::shell::close_all();
    ui2::shell::set_shell_bar_visible( true );
    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    return consume_engine().open( you );
}

auto open( avatar &you ) -> bool
{
    return consume_engine().open( you );
}

auto refresh( avatar &you ) -> void
{
    consume_engine().refresh( you );
}

auto is_open() -> bool
{
    return consume_engine().is_open();
}

auto set_open( bool open_flag ) -> void
{
    consume_engine().set_open( open_flag );
}

auto close() -> void
{
    consume_engine().close();
}

auto on_overlay_hidden() -> void
{
    consume_engine().on_overlay_hidden();
}

auto draw() -> void
{
    consume_engine().draw();
}

auto reset_session() -> void
{
    consume_engine().reset_session();
}

auto has_deferred_action() -> bool
{
    return consume_engine().has_deferred_action();
}

auto take_deferred_action() -> bool
{
    return consume_engine().take_deferred_action();
}

auto set_tab( category_tab tab ) -> void
{
    consume_engine().set_tab( tab );
}

auto current_tab() -> category_tab
{
    return consume_engine().current_tab();
}

auto set_filter( const std::string &text ) -> void
{
    consume_engine().set_filter( text );
}

auto filter_text() -> std::string
{
    return consume_engine().filter_text();
}

auto filter_focused() -> bool
{
    return consume_engine().filter_focused_now();
}

auto entries() -> const std::vector<entry_info> &
{
    return consume_engine().entries();
}

auto visible_indices() -> const std::vector<int> &
{
    return consume_engine().visible_indices();
}

auto visible_entries() -> std::vector<entry_info>
{
    return consume_engine().visible_entries();
}

auto selected_display_index() -> int
{
    return consume_engine().selected_display_index();
}

auto selected_entry() -> std::optional<entry_info>
{
    return consume_engine().selected_entry();
}

auto list_scroll_y() -> float
{
    return consume_engine().list_scroll_y_now();
}

auto row_action_query_now() -> row_action_query
{
    return consume_engine().row_action_query_now();
}

auto row_action_items( const row_action_query &query ) -> std::vector<row_action_item>
{
    return consume_engine().row_action_items( query );
}

auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>
{
    return consume_engine().context_menu_row_actions( query );
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    return consume_engine().activate_row_action( query, id );
}

auto apply_invlet( char invlet ) -> bool
{
    return consume_engine().apply_invlet( invlet );
}

auto key_catalog() -> std::vector<key_entry>
{
    return consume_engine().key_catalog();
}

auto key_table_entries() -> std::vector<key_entry>
{
    return consume_engine().key_table_entries();
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    return consume_engine().key_handles( id, context );
}

auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect
{
    return consume_engine().key_dispatch_effect( id, context );
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    return consume_engine().keybar_entries( context );
}

auto keybar_text( const keybar_context &context ) -> std::string
{
    return consume_engine().keybar_text( context );
}

auto keybar_context_now() -> keybar_context
{
    return consume_engine().keybar_context_now();
}

auto key_for_key( int sdl_key, bool shift, const keybar_context &context ) -> std::optional<key_id>
{
    return consume_engine().key_for_key( sdl_key, shift, context );
}

auto keybar_shown_text() -> std::string
{
    return consume_engine().keybar_shown_text();
}

auto keys_help_open() -> bool
{
    return consume_engine().keys_help_open();
}

auto native_nav_allowed() -> bool
{
    return consume_engine().native_nav_allowed();
}

auto key_table_all_bindings() -> key_entry
{
    return consume_engine().key_table_all_bindings();
}

auto open_key_table_all_bindings() -> void
{
    consume_engine().open_key_table_all_bindings();
}

auto all_bindings_pending() -> bool
{
    return consume_engine().all_bindings_pending();
}

auto reopen_key_table_after_all_bindings() -> void
{
    consume_engine().reopen_key_table_after_all_bindings();
}

auto focus_order() -> std::vector<focus_slot>
{
    return consume_engine().focus_order();
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    return consume_engine().focus_enabled( slot, context );
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context ) -> focus_slot
{
    return consume_engine().cycle_focus( current, backwards, context );
}

auto focused_slot() -> focus_slot
{
    return consume_engine().focused_slot();
}

auto focus_ring_visible() -> bool
{
    return consume_engine().focus_ring_visible();
}

auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool
{
    return consume_engine().handle_key( sdl_key, shift, num_lock );
}

auto handle_escape( bool text_input ) -> bool
{
    return consume_engine().handle_escape( text_input );
}

auto handle_text( const char *text ) -> bool
{
    return consume_engine().handle_text( text );
}

auto handle_wheel( float delta ) -> bool
{
    return consume_engine().handle_wheel( delta );
}

auto queue_mouse_button( bool down, float x, float y ) -> void
{
    consume_engine().queue_mouse_button( down, x, y );
}

auto discard_pending_clicks() -> void
{
    consume_engine().discard_pending_clicks();
}

auto row_rects_for_test() -> const std::vector<row_rect> &
{
    return consume_engine().row_rects_for_test();
}

auto detail_action_rects_for_test() -> const std::vector<detail_action_rect> &
{
    return consume_engine().detail_action_rects_for_test();
}

auto tab_rects_for_test() -> const std::vector<tab_rect> &
{
    return consume_engine().tab_rects_for_test();
}

auto context_menu_state_for_test() -> const context_menu_state &
{
    return consume_engine().context_menu_state_for_test();
}

auto context_menu_open() -> bool
{
    return consume_engine().context_menu_open();
}

auto inline_row_actions_for_test() -> std::vector<row_action_item>
{
    return consume_engine().inline_row_actions_for_test();
}

auto inline_row_action_query_for_test() -> row_action_query
{
    return consume_engine().inline_row_action_query_for_test();
}

auto status_message_for_test() -> std::string
{
    return consume_engine().status_message_for_test();
}

auto details_viewed_key_for_test() -> std::string
{
    return consume_engine().details_viewed_key_for_test();
}

} // namespace consume

namespace read
{

auto available() -> bool
{
    return read_engine().available();
}

auto collect_entries( avatar &you ) -> std::vector<entry_info>
{
    return read_engine().collect( you );
}

auto try_open_for_avatar( avatar &you ) -> bool
{
    if( !read_engine().available() ) {
        return false;
    }
    consume::set_open( false );
    ui2::shell::close_all();
    ui2::shell::set_shell_bar_visible( true );
    if( !cata_imgui::is_open() ) {
        cata_imgui::toggle();
    }
    return read_engine().open( you );
}

auto open( avatar &you ) -> bool
{
    return read_engine().open( you );
}

auto refresh( avatar &you ) -> void
{
    read_engine().refresh( you );
}

auto is_open() -> bool
{
    return read_engine().is_open();
}

auto set_open( bool open_flag ) -> void
{
    read_engine().set_open( open_flag );
}

auto close() -> void
{
    read_engine().close();
}

auto on_overlay_hidden() -> void
{
    read_engine().on_overlay_hidden();
}

auto draw() -> void
{
    read_engine().draw();
}

auto reset_session() -> void
{
    read_engine().reset_session();
}

auto has_deferred_action() -> bool
{
    return read_engine().has_deferred_action();
}

auto take_deferred_action() -> bool
{
    return read_engine().take_deferred_action();
}

auto set_tab( category_tab tab ) -> void
{
    read_engine().set_tab( tab );
}

auto current_tab() -> category_tab
{
    return read_engine().current_tab();
}

auto set_filter( const std::string &text ) -> void
{
    read_engine().set_filter( text );
}

auto filter_text() -> std::string
{
    return read_engine().filter_text();
}

auto filter_focused() -> bool
{
    return read_engine().filter_focused_now();
}

auto entries() -> const std::vector<entry_info> &
{
    return read_engine().entries();
}

auto visible_indices() -> const std::vector<int> &
{
    return read_engine().visible_indices();
}

auto visible_entries() -> std::vector<entry_info>
{
    return read_engine().visible_entries();
}

auto selected_display_index() -> int
{
    return read_engine().selected_display_index();
}

auto selected_entry() -> std::optional<entry_info>
{
    return read_engine().selected_entry();
}

auto list_scroll_y() -> float
{
    return read_engine().list_scroll_y_now();
}

auto row_action_query_now() -> row_action_query
{
    return read_engine().row_action_query_now();
}

auto row_action_items( const row_action_query &query ) -> std::vector<row_action_item>
{
    return read_engine().row_action_items( query );
}

auto context_menu_row_actions( const row_action_query &query ) -> std::vector<row_action_item>
{
    return read_engine().context_menu_row_actions( query );
}

auto activate_row_action( const row_action_query &query, row_action_id id ) -> bool
{
    return read_engine().activate_row_action( query, id );
}

auto apply_invlet( char invlet ) -> bool
{
    return read_engine().apply_invlet( invlet );
}

auto key_catalog() -> std::vector<key_entry>
{
    return read_engine().key_catalog();
}

auto key_table_entries() -> std::vector<key_entry>
{
    return read_engine().key_table_entries();
}

auto key_handles( key_id id, const keybar_context &context ) -> bool
{
    return read_engine().key_handles( id, context );
}

auto key_dispatch_effect( key_id id, const keybar_context &context ) -> key_effect
{
    return read_engine().key_dispatch_effect( id, context );
}

auto keybar_entries( const keybar_context &context ) -> std::vector<key_entry>
{
    return read_engine().keybar_entries( context );
}

auto keybar_shown_text() -> std::string
{
    return read_engine().keybar_shown_text();
}

auto keybar_text( const keybar_context &context ) -> std::string
{
    return read_engine().keybar_text( context );
}

auto keybar_context_now() -> keybar_context
{
    return read_engine().keybar_context_now();
}

auto key_for_key( int sdl_key, bool shift, const keybar_context &context ) -> std::optional<key_id>
{
    return read_engine().key_for_key( sdl_key, shift, context );
}

auto keys_help_open() -> bool
{
    return read_engine().keys_help_open();
}

auto native_nav_allowed() -> bool
{
    return read_engine().native_nav_allowed();
}

auto key_table_all_bindings() -> key_entry
{
    return read_engine().key_table_all_bindings();
}

auto open_key_table_all_bindings() -> void
{
    read_engine().open_key_table_all_bindings();
}

auto all_bindings_pending() -> bool
{
    return read_engine().all_bindings_pending();
}

auto reopen_key_table_after_all_bindings() -> void
{
    read_engine().reopen_key_table_after_all_bindings();
}

auto focus_order() -> std::vector<focus_slot>
{
    return read_engine().focus_order();
}

auto focus_enabled( focus_slot slot, const keybar_context &context ) -> bool
{
    return read_engine().focus_enabled( slot, context );
}

auto cycle_focus( focus_slot current, bool backwards, const keybar_context &context ) -> focus_slot
{
    return read_engine().cycle_focus( current, backwards, context );
}

auto focused_slot() -> focus_slot
{
    return read_engine().focused_slot();
}

auto focus_ring_visible() -> bool
{
    return read_engine().focus_ring_visible();
}

auto handle_key( int sdl_key, bool shift, bool num_lock ) -> bool
{
    return read_engine().handle_key( sdl_key, shift, num_lock );
}

auto handle_escape( bool text_input ) -> bool
{
    return read_engine().handle_escape( text_input );
}

auto handle_text( const char *text ) -> bool
{
    return read_engine().handle_text( text );
}

auto handle_wheel( float delta ) -> bool
{
    return read_engine().handle_wheel( delta );
}

auto queue_mouse_button( bool down, float x, float y ) -> void
{
    read_engine().queue_mouse_button( down, x, y );
}

auto discard_pending_clicks() -> void
{
    read_engine().discard_pending_clicks();
}

auto row_rects_for_test() -> const std::vector<row_rect> &
{
    return read_engine().row_rects_for_test();
}

auto detail_action_rects_for_test() -> const std::vector<detail_action_rect> &
{
    return read_engine().detail_action_rects_for_test();
}

auto tab_rects_for_test() -> const std::vector<tab_rect> &
{
    return read_engine().tab_rects_for_test();
}

auto context_menu_state_for_test() -> const context_menu_state &
{
    return read_engine().context_menu_state_for_test();
}

auto context_menu_open() -> bool
{
    return read_engine().context_menu_open();
}

auto inline_row_actions_for_test() -> std::vector<row_action_item>
{
    return read_engine().inline_row_actions_for_test();
}

auto inline_row_action_query_for_test() -> row_action_query
{
    return read_engine().inline_row_action_query_for_test();
}

auto status_message_for_test() -> std::string
{
    return read_engine().status_message_for_test();
}

auto details_viewed_key_for_test() -> std::string
{
    return read_engine().details_viewed_key_for_test();
}

} // namespace read

} // namespace ui2

#endif // TILES
