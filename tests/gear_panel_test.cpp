#if defined( TILES )

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <ranges>
#include <string>
#include <vector>

#include "avatar.h"
#include "bodypart.h"
#include "cata_imgui_ui2_gear.h"
#include "cata_imgui_ui2_shell.h"
#include "cata_imgui_ui2_style.h"
#include "catch/catch.hpp"
#include "item.h"
#include "player_helpers.h"
#include "translations.h"

namespace
{

namespace gear = ui2::gear;

struct gear_panel_test_scope {
    gear_panel_test_scope() {
        gear::set_open( false );
        gear::reset_session();
        ui2::shell::reset_session();
        clear_avatar();
    }

    ~gear_panel_test_scope() {
        gear::set_open( false );
        gear::reset_session();
        ui2::shell::reset_session();
        clear_avatar();
    }

    gear_panel_test_scope( const gear_panel_test_scope & ) = delete;
    auto operator=( const gear_panel_test_scope & ) -> gear_panel_test_scope & = delete;
};

struct gear_imgui_test_context {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    unsigned char *font_pixels = nullptr;

    explicit gear_imgui_test_context( float width = 1920.0f, float height = 1080.0f,
                                      bool apply_ui2_style = false ) {
        if( context == nullptr ) {
            return;
        }
        auto &io = ImGui::GetIO();
        io.DisplaySize = ImVec2( width, height );
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        if( apply_ui2_style ) {
            ui2::style::apply();
        }
        auto atlas_width = 0;
        auto atlas_height = 0;
        io.Fonts->GetTexDataAsRGBA32( &font_pixels, &atlas_width, &atlas_height );
        io.Fonts->SetTexID( static_cast<ImTextureID>( 1 ) );
    }

    ~gear_imgui_test_context() {
        if( context != nullptr ) {
            ImGui::DestroyContext( context );
        }
        if( previous != nullptr ) {
            ImGui::SetCurrentContext( previous );
        }
    }

    gear_imgui_test_context( const gear_imgui_test_context & ) = delete;
    auto operator=( const gear_imgui_test_context & ) -> gear_imgui_test_context & = delete;

    auto valid() const -> bool { return context != nullptr && font_pixels != nullptr; }
};

auto draw_gear_frame() -> void
{
    ImGui::NewFrame();
    gear::draw();
    ImGui::EndFrame();
}

auto draw_gear_frame_observing_tooltip( bool &tooltip_drawn ) -> void
{
    ImGui::NewFrame();
    gear::draw();
    tooltip_drawn = false;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( ( window->Flags & ImGuiWindowFlags_Tooltip ) != 0 && window->Active ) {
            tooltip_drawn = true;
            break;
        }
    }
    ImGui::EndFrame();
}

auto draw_shell_and_gear_frame_observing_tooltip( bool &tooltip_drawn ) -> void
{
    ImGui::NewFrame();
    ui2::shell::draw();
    gear::draw();
    tooltip_drawn = false;
    for( ImGuiWindow *window : ImGui::GetCurrentContext()->Windows ) {
        if( ( window->Flags & ImGuiWindowFlags_Tooltip ) != 0 && window->Active ) {
            tooltip_drawn = true;
            break;
        }
    }
    ImGui::EndFrame();
}

auto click_shell_and_gear_mouse( ImGuiIO &io, ImGuiMouseButton button, float x, float y ) -> void
{
    auto ignored = false;
    io.AddMousePosEvent( x, y );
    io.AddMouseButtonEvent( button, true );
    draw_shell_and_gear_frame_observing_tooltip( ignored );
    io.AddMouseButtonEvent( button, false );
    draw_shell_and_gear_frame_observing_tooltip( ignored );
}

auto rect_within( const gear::context_menu_rect &inner,
                  const gear::context_menu_rect &outer,
                  float tolerance = 0.5f ) -> bool
{
    return inner.x1 > inner.x0 && inner.y1 > inner.y0 &&
           inner.x0 >= outer.x0 - tolerance && inner.x1 <= outer.x1 + tolerance &&
           inner.y0 >= outer.y0 - tolerance && inner.y1 <= outer.y1 + tolerance;
}

auto click_gear_mouse( ImGuiIO &io, ImGuiMouseButton button, float x, float y ) -> void
{
    io.AddMousePosEvent( x, y );
    io.AddMouseButtonEvent( button, true );
    draw_gear_frame();
    io.AddMouseButtonEvent( button, false );
    draw_gear_frame();
}

auto gear_row_rect_at( int row_index ) -> gear::context_menu_rect
{
    namespace ranges = std::ranges;
    const auto &rects = gear::row_rects_for_test();
    const auto found = ranges::find( rects, row_index, &gear::gear_row_rect::row_index );
    REQUIRE( found != rects.end() );
    return found->rect;
}

auto find_row_action( const std::vector<gear::row_action_item> &items,
                      gear::row_action_id id ) -> const gear::row_action_item * // *NOPAD*
{
    namespace ranges = std::ranges;
    const auto found = ranges::find( items, id, &gear::row_action_item::id );
    return found == items.end() ? nullptr : &*found;
}

auto find_menu_action( const gear::gear_context_menu_state &menu,
                       gear::row_action_id id ) -> const gear::context_menu_item_state * // *NOPAD*
{
    namespace ranges = std::ranges;
    const auto found = ranges::find( menu.items, id, &gear::context_menu_item_state::id );
    return found == menu.items.end() ? nullptr : &*found;
}

} // namespace

TEST_CASE( "gear change_side action swaps worn sided armor via shared menu and real game logic",
           "[ui][gear]" )
{
    gear_panel_test_scope scope;
    gear_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    auto &you = get_avatar();
    auto holster_ptr = item::spawn( "holster" );
    REQUIRE( holster_ptr->is_sided() );
    REQUIRE_FALSE( you.wear_item( std::move( holster_ptr ), false ) );
    REQUIRE( you.worn.size() == 1 );
    auto &worn_holster = *you.worn.as_vector().front();
    REQUIRE( worn_holster.is_sided() );
    const auto side_before = worn_holster.get_side();
    REQUIRE( ( side_before == side::LEFT || side_before == side::RIGHT ) );

    gear::set_open( true );
    draw_gear_frame();
    draw_gear_frame();
    REQUIRE( gear::selected_index() == 0 );

    const auto inline_query = gear::inline_row_action_query_for_test();
    REQUIRE( inline_query.subject == &worn_holster );
    REQUIRE( inline_query.parent == nullptr );
    REQUIRE( inline_query.source == aim_row_source::worn );

    const auto inline_items = gear::inline_row_actions_for_test();
    const auto shared_items = gear::context_menu_row_actions( inline_query );
    const auto *inline_action = find_row_action( inline_items, gear::row_action_id::change_side );
    const auto *shared_action = find_row_action( shared_items, gear::row_action_id::change_side );
    REQUIRE( inline_action != nullptr );
    REQUIRE( shared_action != nullptr );
    CHECK( inline_action->action_id == "change_side" );
    CHECK( inline_action->label == _( "换侧" ) );
    CHECK( inline_action->enabled );
    CHECK( inline_action->reason.empty() );
    CHECK( shared_action->action_id == inline_action->action_id );
    CHECK( shared_action->label == inline_action->label );
    CHECK( shared_action->enabled == inline_action->enabled );
    CHECK( shared_action->reason == inline_action->reason );

    auto &io = ImGui::GetIO();
    const auto row_rect = gear_row_rect_at( 0 );
    click_gear_mouse( io, ImGuiMouseButton_Right,
                      ( row_rect.x0 + row_rect.x1 ) * 0.5f,
                      ( row_rect.y0 + row_rect.y1 ) * 0.5f );
    REQUIRE( gear::context_menu_open() );
    const auto menu = gear::context_menu_state_for_test();
    REQUIRE( menu.open );
    const auto *menu_action = find_menu_action( menu, gear::row_action_id::change_side );
    REQUIRE( menu_action != nullptr );
    CHECK( menu_action->action_id == "change_side" );
    CHECK( menu_action->label == _( "换侧" ) );
    CHECK( menu_action->enabled );
    CHECK( menu_action->reason.empty() );

    const auto moves_before = you.moves;
    click_gear_mouse( io, ImGuiMouseButton_Left,
                      ( menu_action->rect.x0 + menu_action->rect.x1 ) * 0.5f,
                      ( menu_action->rect.y0 + menu_action->rect.y1 ) * 0.5f );
    CHECK_FALSE( gear::context_menu_state_for_test().open );
    REQUIRE( gear::has_deferred_action() );
    CHECK( worn_holster.get_side() == side_before );
    CHECK( you.moves == moves_before );

    REQUIRE( gear::take_deferred_action() );
    CHECK_FALSE( gear::has_deferred_action() );
    CHECK( worn_holster.get_side() == opposite_side( side_before ) );
    CHECK( you.moves == moves_before - 250 );

    // Snapshot refreshes on the next draw while keeping the worn item selected
    // and ready to swap back.
    draw_gear_frame();
    CHECK( gear::selected_index() == 0 );
    REQUIRE( gear::activate_row_action( gear::inline_row_action_query_for_test(),
                                        gear::row_action_id::change_side ) );
    REQUIRE( gear::take_deferred_action() );
    CHECK( worn_holster.get_side() == side_before );
    CHECK( you.moves == moves_before - 500 );
}

TEST_CASE( "gear change_side action is disabled with reason for non-sided and unworn items",
           "[ui][gear]" )
{
    gear_panel_test_scope scope;
    gear_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    auto &you = get_avatar();
    auto jeans_ptr = item::spawn( "jeans" );
    REQUIRE_FALSE( jeans_ptr->is_sided() );
    REQUIRE_FALSE( you.wear_item( std::move( jeans_ptr ), false ) );
    REQUIRE( you.worn.size() == 1 );
    auto &worn_jeans = *you.worn.as_vector().front();

    auto &backpack_holster = you.i_add( item::spawn( "holster" ) );
    REQUIRE( backpack_holster.is_sided() );

    gear::set_open( true );
    draw_gear_frame();
    draw_gear_frame();
    REQUIRE( gear::selected_index() == 0 );

    const auto worn_query = gear::inline_row_action_query_for_test();
    REQUIRE( worn_query.subject == &worn_jeans );
    REQUIRE( worn_query.source == aim_row_source::worn );

    const auto inline_items = gear::inline_row_actions_for_test();
    const auto *inline_action = find_row_action( inline_items, gear::row_action_id::change_side );
    REQUIRE( inline_action != nullptr );
    CHECK_FALSE( inline_action->enabled );
    CHECK( inline_action->reason == _( "该物品不分左右侧" ) );

    auto &io = ImGui::GetIO();
    const auto row_rect = gear_row_rect_at( 0 );
    click_gear_mouse( io, ImGuiMouseButton_Right,
                      ( row_rect.x0 + row_rect.x1 ) * 0.5f,
                      ( row_rect.y0 + row_rect.y1 ) * 0.5f );
    REQUIRE( gear::context_menu_open() );
    const auto menu = gear::context_menu_state_for_test();
    REQUIRE( menu.open );
    const auto *menu_action = find_menu_action( menu, gear::row_action_id::change_side );
    REQUIRE( menu_action != nullptr );
    CHECK_FALSE( menu_action->enabled );
    CHECK( menu_action->reason == _( "该物品不分左右侧" ) );

    const auto moves_before = you.moves;
    const auto side_before = worn_jeans.get_side();
    click_gear_mouse( io, ImGuiMouseButton_Left,
                      ( menu_action->rect.x0 + menu_action->rect.x1 ) * 0.5f,
                      ( menu_action->rect.y0 + menu_action->rect.y1 ) * 0.5f );
    CHECK_FALSE( gear::has_deferred_action() );
    CHECK_FALSE( gear::activate_row_action( worn_query, gear::row_action_id::change_side ) );
    CHECK_FALSE( gear::has_deferred_action() );
    CHECK_FALSE( gear::take_deferred_action() );
    CHECK( worn_jeans.get_side() == side_before );
    CHECK( you.moves == moves_before );

    // An unworn sided item in the backpack is also disabled with an explicit
    // reason and does not queue or mutate state.
    const auto backpack_query = gear::row_action_query{
        .subject = &backpack_holster,
        .parent = nullptr,
        .source = aim_row_source::backpack,
    };
    const auto backpack_items = gear::context_menu_row_actions( backpack_query );
    const auto *backpack_action =
        find_row_action( backpack_items, gear::row_action_id::change_side );
    REQUIRE( backpack_action != nullptr );
    CHECK_FALSE( backpack_action->enabled );
    CHECK( backpack_action->reason == _( "未穿戴" ) );
    CHECK_FALSE( gear::activate_row_action( backpack_query, gear::row_action_id::change_side ) );
    CHECK_FALSE( gear::has_deferred_action() );
    CHECK( backpack_holster.get_side() == side::BOTH );
    CHECK( you.moves == moves_before );
}

TEST_CASE( "gear disabled change_side inline button and menu entry show chinese hover tooltip",
           "[ui][gear]" )
{
    gear_panel_test_scope scope;
    gear_imgui_test_context imgui;
    REQUIRE( imgui.valid() );

    auto &you = get_avatar();
    auto jeans_ptr = item::spawn( "jeans" );
    REQUIRE_FALSE( jeans_ptr->is_sided() );
    REQUIRE_FALSE( you.wear_item( std::move( jeans_ptr ), false ) );
    auto &backpack_holster = you.i_add( item::spawn( "holster" ) );
    REQUIRE( backpack_holster.is_sided() );

    gear::set_open( true );
    draw_gear_frame();
    draw_gear_frame();
    REQUIRE( gear::selected_index() == 0 );

    auto &io = ImGui::GetIO();
    auto tooltip_drawn = false;

    // Inline「换侧」on the worn, non-sided jeans is disabled and its hover
    // tooltip must be the exact Chinese reason from the shared action list.
    const auto inline_rect = gear::inline_change_side_button_rect_for_test();
    REQUIRE( inline_rect.x1 > inline_rect.x0 );
    REQUIRE( inline_rect.y1 > inline_rect.y0 );
    io.AddMousePosEvent( ( inline_rect.x0 + inline_rect.x1 ) * 0.5f,
                         ( inline_rect.y0 + inline_rect.y1 ) * 0.5f );
    draw_gear_frame_observing_tooltip( tooltip_drawn );
    draw_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test() == _( "该物品不分左右侧" ) );

    // Moving the pointer away clears the tooltip on the next frame.
    io.AddMousePosEvent( 5.0f, 5.0f );
    draw_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK_FALSE( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test().empty() );

    // The disabled change_side row in the right-click menu shows the same reason.
    const auto row_rect = gear_row_rect_at( 0 );
    click_gear_mouse( io, ImGuiMouseButton_Right,
                      ( row_rect.x0 + row_rect.x1 ) * 0.5f,
                      ( row_rect.y0 + row_rect.y1 ) * 0.5f );
    REQUIRE( gear::context_menu_open() );
    const auto menu = gear::context_menu_state_for_test();
    REQUIRE( menu.open );
    const auto *menu_action = find_menu_action( menu, gear::row_action_id::change_side );
    REQUIRE( menu_action != nullptr );
    CHECK_FALSE( menu_action->enabled );
    CHECK( menu_action->reason == _( "该物品不分左右侧" ) );
    io.AddMousePosEvent( ( menu_action->rect.x0 + menu_action->rect.x1 ) * 0.5f,
                         ( menu_action->rect.y0 + menu_action->rect.y1 ) * 0.5f );
    draw_gear_frame_observing_tooltip( tooltip_drawn );
    draw_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test() == _( "该物品不分左右侧" ) );

    // Close the menu via its cancel entry, then select the unworn sided holster
    // in the backpack: its inline button must report the unworn reason.
    REQUIRE( menu.cancel_visible );
    click_gear_mouse( io, ImGuiMouseButton_Left,
                      ( menu.cancel_rect.x0 + menu.cancel_rect.x1 ) * 0.5f,
                      ( menu.cancel_rect.y0 + menu.cancel_rect.y1 ) * 0.5f );
    CHECK_FALSE( gear::context_menu_open() );

    const auto backpack_row = gear_row_rect_at( 1 );
    click_gear_mouse( io, ImGuiMouseButton_Left,
                      ( backpack_row.x0 + backpack_row.x1 ) * 0.5f,
                      ( backpack_row.y0 + backpack_row.y1 ) * 0.5f );
    REQUIRE( gear::selected_index() == 1 );
    draw_gear_frame();

    const auto unworn_rect = gear::inline_change_side_button_rect_for_test();
    REQUIRE( unworn_rect.x1 > unworn_rect.x0 );
    REQUIRE( unworn_rect.y1 > unworn_rect.y0 );
    io.AddMousePosEvent( ( unworn_rect.x0 + unworn_rect.x1 ) * 0.5f,
                         ( unworn_rect.y0 + unworn_rect.y1 ) * 0.5f );
    draw_gear_frame_observing_tooltip( tooltip_drawn );
    draw_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test() == _( "未穿戴" ) );
}

TEST_CASE( "gear 1366x768 disabled change_side inline button and menu show hover tooltip",
           "[ui][gear]" )
{
    gear_panel_test_scope scope;
    gear_imgui_test_context imgui( 1366.0f, 768.0f, true );
    REQUIRE( imgui.valid() );

    auto &you = get_avatar();
    auto jeans_ptr = item::spawn( "jeans" );
    REQUIRE_FALSE( jeans_ptr->is_sided() );
    REQUIRE_FALSE( you.wear_item( std::move( jeans_ptr ), false ) );
    auto &backpack_holster = you.i_add( item::spawn( "holster" ) );
    REQUIRE( backpack_holster.is_sided() );

    ui2::shell::set_shell_bar_visible( true );
    gear::set_open( true );
    auto tooltip_drawn = false;
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    REQUIRE( gear::selected_index() == 0 );

    auto &io = ImGui::GetIO();
    const auto screen_rect = gear::context_menu_rect{
        .x0 = 0.0f, .y0 = 0.0f, .x1 = 1366.0f, .y1 = 768.0f,
    };

    // 1. Worn non-sided item at 1366x768: inline「换侧」button sits cleanly inside
    // the detail pane and shows the Chinese refusal tooltip on hover.
    const auto metrics_worn = gear::detail_layout_metrics_for_test();
    CHECK( rect_within( metrics_worn.window_rect, screen_rect ) );
    CHECK( metrics_worn.window_rect.y0 >= ui2::shell::workspace_top() - 0.5f );
    const auto inline_rect = gear::inline_change_side_button_rect_for_test();
    REQUIRE( rect_within( inline_rect, metrics_worn.detail_rect ) );

    io.AddMousePosEvent( ( inline_rect.x0 + inline_rect.x1 ) * 0.5f,
                         ( inline_rect.y0 + inline_rect.y1 ) * 0.5f );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test() == _( "该物品不分左右侧" ) );

    io.AddMousePosEvent( 5.0f, 5.0f );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK_FALSE( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test().empty() );

    // 2. Right-click menu disabled「换侧」at 1366x768 shows the same tooltip.
    const auto row_rect = gear_row_rect_at( 0 );
    click_shell_and_gear_mouse( io, ImGuiMouseButton_Right,
                                ( row_rect.x0 + row_rect.x1 ) * 0.5f,
                                ( row_rect.y0 + row_rect.y1 ) * 0.5f );
    REQUIRE( gear::context_menu_open() );
    const auto menu = gear::context_menu_state_for_test();
    REQUIRE( menu.open );
    const auto *menu_action = find_menu_action( menu, gear::row_action_id::change_side );
    REQUIRE( menu_action != nullptr );
    CHECK_FALSE( menu_action->enabled );
    io.AddMousePosEvent( ( menu_action->rect.x0 + menu_action->rect.x1 ) * 0.5f,
                         ( menu_action->rect.y0 + menu_action->rect.y1 ) * 0.5f );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test() == _( "该物品不分左右侧" ) );

    REQUIRE( menu.cancel_visible );
    click_shell_and_gear_mouse( io, ImGuiMouseButton_Left,
                                ( menu.cancel_rect.x0 + menu.cancel_rect.x1 ) * 0.5f,
                                ( menu.cancel_rect.y0 + menu.cancel_rect.y1 ) * 0.5f );
    CHECK_FALSE( gear::context_menu_open() );

    // 3. Select unworn backpack holster and resize 1920x1080 -> 1366x768 dynamically;
    // the inline「换侧」button must re-clamp inside the detail pane and keep hovering.
    const auto backpack_row = gear_row_rect_at( 1 );
    click_shell_and_gear_mouse( io, ImGuiMouseButton_Left,
                                ( backpack_row.x0 + backpack_row.x1 ) * 0.5f,
                                ( backpack_row.y0 + backpack_row.y1 ) * 0.5f );
    REQUIRE( gear::selected_index() == 1 );

    io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    io.DisplaySize = ImVec2( 1366.0f, 768.0f );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );

    const auto metrics_after_resize = gear::detail_layout_metrics_for_test();
    CHECK( rect_within( metrics_after_resize.window_rect, screen_rect ) );
    const auto unworn_rect = gear::inline_change_side_button_rect_for_test();
    REQUIRE( rect_within( unworn_rect, metrics_after_resize.detail_rect ) );

    io.AddMousePosEvent( ( unworn_rect.x0 + unworn_rect.x1 ) * 0.5f,
                         ( unworn_rect.y0 + unworn_rect.y1 ) * 0.5f );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    CHECK( tooltip_drawn );
    CHECK( gear::last_disabled_tooltip_for_test() == _( "未穿戴" ) );
}

TEST_CASE( "gear 1366x768 detail pane fits move combo, buttons, and wrapped hints without clipping",
           "[ui][gear]" )
{
    gear_panel_test_scope scope;
    gear_imgui_test_context imgui( 1366.0f, 768.0f, true );
    REQUIRE( imgui.valid() );

    auto &you = get_avatar();
    auto backpack_ptr = item::spawn( "backpack" );
    REQUIRE_FALSE( you.wear_item( std::move( backpack_ptr ), false ) );
    auto &backpack_holster = you.i_add( item::spawn( "holster" ) );
    REQUIRE( backpack_holster.is_sided() );

    ui2::shell::set_shell_bar_visible( true );
    gear::set_open( true );
    auto tooltip_drawn = false;
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );

    // Select the backpack holster so the detail pane renders wield/wear/use/
    // change_side buttons, the move-to-container combo, drop button, and the
    // non-container/empty hint simultaneously.
    auto &io = ImGui::GetIO();
    const auto holster_row = gear_row_rect_at( 1 );
    click_shell_and_gear_mouse( io, ImGuiMouseButton_Left,
                                ( holster_row.x0 + holster_row.x1 ) * 0.5f,
                                ( holster_row.y0 + holster_row.y1 ) * 0.5f );
    REQUIRE( gear::selected_index() == 1 );
    draw_shell_and_gear_frame_observing_tooltip( tooltip_drawn );

    const auto screen_rect = gear::context_menu_rect{
        .x0 = 0.0f, .y0 = 0.0f, .x1 = 1366.0f, .y1 = 768.0f,
    };
    const auto metrics = gear::detail_layout_metrics_for_test();
    CHECK( rect_within( metrics.window_rect, screen_rect ) );
    CHECK( metrics.window_rect.y0 >= ui2::shell::workspace_top() - 0.5f );
    CHECK( metrics.detail_scroll_max_x == 0.0f );
    CHECK( metrics.max_content_right <= metrics.detail_rect.x1 + 0.5f );
    CHECK( rect_within( metrics.move_combo_rect, metrics.detail_rect ) );
    CHECK( rect_within( metrics.empty_hint_rect, metrics.detail_rect ) );
    CHECK( rect_within( gear::inline_change_side_button_rect_for_test(), metrics.detail_rect ) );
}

#endif // TILES
