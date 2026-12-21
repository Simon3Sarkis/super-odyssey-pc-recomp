// The mouse pointer in the game's look (runtime/ui/game_cursor.mm): the menus' red with a white rim, and beside it the
// cap the game marks its own menu rows with. Drawn from code, no game art.
#pragma once
#include "imgui.h"
#include <SDL3/SDL.h>

// Main thread, whenever the pointer is (or may become) visible over window w: gives the system this pointer at a size
// that follows the window's height, and its pressed form while a button is held. It is a hardware cursor: it moves with
// the mouse however late a frame is and costs no frame time. Off ("Game-style mouse pointer"): the system's own arrow.
void game_cursor_sync(SDL_Window *w);
// The same pointer drawn into an overlay (the settings menu, also in exclusive fullscreen): tip at p, `h` pixels tall
void game_cursor_draw(ImDrawList *dl, ImVec2 p, float h, bool pressed);
// Its height for a window this many pixels tall: the same share of the picture everywhere
float game_cursor_height(float window_h);
// The cap's outline, 0..1 of a 53 x 28 box, y down (traced from the game's menu cursor: option_rows.mm draws it too)
extern const float k_cap_outline[22][2];
