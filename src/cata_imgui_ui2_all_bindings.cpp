#include "cata_imgui_ui2_all_bindings.h"

#if defined( TILES )

#include "cata_imgui.h"
#include "input.h"
#include "pickup.h"
#include "translations.h"

namespace ui2
{
namespace all_bindings
{

namespace
{

/// The legacy screen is blocking and runs outside the frame, so the request
/// lives across two turns: a footer click queues it, take() runs it.
bool g_pending = false;
/// Set by take() once the screen has returned: whichever panel owns the table
/// raises it again on the next frame.
bool g_reopen = false;

} // namespace

auto action_text() -> const char *
{
    return _( "全部键位…" );
}

auto hint_text() -> const char *
{
    return _( "打开全局键位表（Esc 逐层返回）" );
}

auto request_open() -> void
{
    g_pending = true;
}

auto is_pending() -> bool
{
    return g_pending;
}

auto take() -> bool
{
    if( !g_pending ) {
        return false;
    }
    g_pending = false;
    {
        // The same legacy global keybindings screen the pickup table always
        // opened: the PICKUP context's display_menu(), run outside the frame
        // like every legacy handoff here.
        cata_imgui::legacy_popup_scope imgui_gate;
        input_context ctxt( "PICKUP" );
        pickup::register_actions( ctxt );
        ctxt.display_menu();
    }
    // Escape in the legacy screen unwinds to the panel's F1 table, not the
    // panel: one request, one layer back.
    g_reopen = true;
    return true;
}

auto take_reopen_request() -> bool
{
    const bool requested = g_reopen;
    g_reopen = false;
    return requested;
}

auto abandon_request() -> void
{
    g_pending = false;
}

} // namespace all_bindings
} // namespace ui2

#endif // TILES
