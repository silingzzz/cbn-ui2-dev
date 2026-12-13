# User Interface

Cataclysm: Bright Nights uses ncurses, or in the case of the tiles build, an ncurses port, for user
interface. Window management is achieved by `ui_adaptor`, which requires a resizing callback and a
redrawing callback for each UI to handle resizing and redrawing. Details on how to use `ui_adaptor`
can be found within `ui_manager.h`.

Some good examples of the usage of `ui_adaptor` can be found within the following files:

- `query_popup` and `static_popup` in `popup.h/cpp`
- `Messages::dialog` in `messages.cpp`

## UI 2.0 prototype overlay switch

The ImGui-based UI 2.0 overlay is switched by the `IMGUI_PROTOTYPE` option (Options → Graphics) and
by the `CBN_IMGUI` environment variable.

- A machine where the player never changed the option keeps the old behaviour: `CBN_IMGUI` starts
  the overlay even when the stored value is off. The development and acceptance scripts rely on
  this, so it must keep working.
- Once the player changes `IMGUI_PROTOTYPE`, from the in-game settings overlay or from the native
  options page, the stored value decides and `CBN_IMGUI` no longer overrides it.
  `get_options().save()` writes every default to `options.json` on each start, so the file alone
  cannot tell a default from a choice; the "changed by the player" fact is kept as one bit in
  `config/ui2_prefs.json` instead.
- Switching the overlay off takes effect on the next start, and so does switching it back on. The
  live ImGui context is created once by `sdl_setup()`; `cata_imgui::shutdown()` destroys it together
  with the SDL text-input owner and every open panel's session state, and nothing re-creates it in a
  running session. The settings overlay therefore says "next start" and offers the native
  Options → Graphics → `IMGUI_PROTOTYPE` path as the way back.
