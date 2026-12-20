// SPDX-License-Identifier: GPL-3.0-or-later
//
// The draw layer of the menus the engine adds to the game (the Options tree, the pause menu, the save list, the
// controls screens): text through the game's text drawer, the selection widgets of the original options screen,
// rules, bars and backgrounds, and one frame of menu input.
//
// Every coordinate is in one 320 x 240 space (x 0..320, y 0..224) on both of the game's screens, so a layout
// works unchanged on the 448-line title screen and the 224-line screen in play. A row of text at y takes y..y+16.
// In a right-to-left language the layer mirrors itself about the screen's middle (nm_draw.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "engine/menu/text_fit.h"
#include "engine/menu/yes_no_prompt.h"

namespace sh::ui::nm {

// A label's x from the x of the bullet in front of it, as on the original Options pages.
inline constexpr int kBulletTextDx = 24;

// One frame of what the player did, as the menus read it.
struct Input {
    // Held directions repeat.
    bool up = false, down = false, left = false, right = false;
    bool mirrored = false;  // left/right are mirrored with the layout (a right-to-left language)
    bool confirm = false, cancel = false;
    // The previous / next tab of a tab bar: the shoulder buttons, Q and E (mirrored with the layout).
    bool tab_prev = false, tab_next = false;
    int wheel = 0;  // notches, positive towards the top
    // The pointer, in the layer's space; `pointer` is false while the mouse cursor is not in use.
    bool pointer = false;
    int pointer_x = 0, pointer_y = 0;
    bool pointer_moved = false, click = false, right_click = false;
};
Input read_input();
// The pointer alone, as read_input() gives it (false while the cursor is not in use).
bool pointer_position(int* x, int* y);

// `s` goes through the menu localization; text_verbatim draws it as it is (measure that with
// sh::i18n::text_width).
void text(int x, int y, int color, const char* s);
// While set, everything drawn is cut to the rows y0 <= y < y1 (menu units): a scrolling list's viewport, which rows
// slide out of partly visible. clear_clip() draws whole again.
void set_clip(int y0, int y1);
void clear_clip();
void text_verbatim(int x, int y, int color, const char* s);
void text_centred(int cx, int y, int color, const char* s);
void text_right(int right_x, int y, int color, const char* s);
int text_width(const char* s);
// Draws `s` as it is in x..x+max_w. Text wider than that pans to its end and starts over, in step with any other
// pan on screen, when `pan` is set (the selected row, or text that cannot be selected), and is cut with "..."
// otherwise. Every pan restarts from its left end when the highlight moves. Widths are at the text drawer's
// current size. Returns the width drawn, at most max_w.
int text_fitted(int x, int y, int color, const char* s, int max_w, bool pan);
// Data text (a file name, a key's name, a name out of a mod) spelled for the game font, which draws UTF-8 and takes
// '_' for a space (sh::menu::font_spelling over the game font and its fallbacks).
std::string font_text(std::string_view utf8, std::size_t max_bytes = sh::menu::kFitLineBytes);
// While on, text drawn at another size than the font's own is not filtered as world geometry. Only for menus
// drawn over a frozen capture of the world; the caller turns it off again.
void keep_text_unfiltered(bool on);

// The gold underline of the selected row: y_bottom is the row's y + 14, x0 the bullet's x - 1. It glides to a
// new place; snap_highlight makes the next one jump instead (a row picked with the pointer).
void highlight(int x0, int x1, int y_bottom);
void snap_highlight();
// x is the bullet's left edge, y the y of the label beside it.
void bullet(int x, int y, bool selected);
// The arrows either side of a value whose text spans x_left..x_right on the row at y.
void value_arrows(int x_left, int x_right, int y);
// An arrow above or below a list that scrolls; y is its vertical centre.
void scroll_arrow(int cx, int y, bool up, bool enabled);
void rule(int x0, int x1, int y);
// A touch screen's aids: the band of the row a finger presses, and the bar beside a
// list that scrolls (x is its left edge; the thumb is rows first .. first + shown of total).
void press_band(int x0, int x1, int y_top, int y_bottom);
// A small padlock (a room with a password) whose left edge is x, on the text line at y; `scale` (Q12) its size.
void lock_icon(int x, int y, int scale = 4096);
// A green check mark (a room with mods) whose left edge is x, on the text line at y; `scale` (Q12) its size.
void check_icon(int x, int y, int scale = 4096);
// A small beetle (a bug report) whose left edge is x, on the text line at y; `scale` (Q12) its size.
void bug_icon(int x, int y, int scale = 4096);
// A small grey triangle pointing up or down (the column a table is sorted by), centred on cx, on the line at y.
void sort_mark(int cx, int y, bool up, int scale = 4096);
void scroll_bar(int x, int y0, int y1, int first, int shown, int total);
// A counter's thin bar from x0 to x1 under a line of text (y its top), the first `fill` (0..4096) lit.
void thin_bar(int x0, int x1, int y, int fill);
// The options screen's volume bar: `notches` notches from x, the first `fill` (0..4096 of the whole bar) lit; y is
// the y of the label beside it.
void bar(int x, int y, int notches, int fill, int scale = 4096);
// The same bar as a level meter: lit in the style's meter colour for under or over the threshold, with the
// threshold's mark at `mark` (0..4096 of the bar; < 0 none).
void meter(int x, int y, int notches, int fill, int mark, bool over, int scale = 4096);
// The meter's colours (0xBBGGRR).
std::uint32_t meter_color(bool over);
std::uint32_t meter_mark_color();

// The bar buttons of the tab and button bars (the inventory screen's look): a band under a label at y (the label's
// top), x0..x1 wide, the label in the band's middle. Selected (the cursor's): pulsing towards white and outlined;
// Active (the tab shown): a darker blue; Disabled: dim. `scale` (Q12) is the label's text size: the band follows
// its glyphs.
enum class BarState { Normal, Active, Selected, Disabled };
void bar_button(int x0, int x1, int y, BarState state, int scale = 4096);
// The same band fading out towards fade_x0 and fade_x1 (a tab bar's ends that scroll): it is full `fade` units in
// from them and gone at them.
void bar_button_faded(int x0, int x1, int y, BarState state, int scale, int fade_x0, int fade_x1, int fade);
// The selected row of a page with a tab or button bar: a thin outline (bar_button's frame colour) over a darkened
// box, x0..x1 by y0..y1.
void row_frame(int x0, int y0, int x1, int y1);
// A small solid triangle pointing left (or right) with its tip at x, centred on the text line at y: the arrows
// around the selected row's value on such a page.
void value_triangle(int x, int y, bool left, int scale = 4096);
// The box of a line to type into: dark, its outline grey, blue while the line is typed into.
void field_box(int x0, int y0, int x1, int y1, bool active);
// A box under a dialog (its fill and outline, menu_style.json).
void dialog_box(int x0, int y0, int x1, int y1);
// A small arrow pointing right (or left) with its tip at x, on the text line at y (a row that opens a page).
void page_arrow(int x, int y, bool left = false, int scale = 4096);

// A picture of the replacement sheet named by `palette`, x0..x1 by y0..y1 in the layer's space (it may reach past
// the screen), its texel space `texels` square; its sides fade to black over `fade` of its width (top and bottom over
// `fade_y` of its height) and its colours are times `brightness`. Drawn under everything else of the menu. In a
// right-to-left language it moves to the mirrored place, its picture not mirrored.
struct Picture {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::uint16_t palette = 0;
    int texels = 255;
    double fade = 0.0, fade_y = 0.0, brightness = 1.0;
    double u0 = 0.0, v0 = 0.0, u1 = 1.0, v1 = 1.0;  // the part of the sheet drawn, in shares of its texel space
    // Text lies left of shade_to (menu x, mirrored with the layout): the picture is dark there and brightens over
    // shade_ramp units after it.
    int shade_to = -100000;
    int shade_below = 100000;  // the same under this line (the help over the bottom bar), its ramp above it
    int shade_ramp = 40;
    double shade_level = 0.12;
};
void picture(const Picture& p);

// Under a menu: black, or a dark veil over the game.
void black_background();
void dim_background();

// A point of the layer in the units and origin the frame's 2D commands are drawn in; `y_scale` is how many of
// those units a line of the layer is tall (2 on the 448-line screen).
struct FramePoint {
    float x = 0.0f, y = 0.0f, y_scale = 1.0f;
};
FramePoint to_frame(int x, int y);
// Posed mesh `item` of the scene frame is drawn after the menu's backing and before everything else of the menu.
void link_scene_item(int item);

// The question and its two answers, centred, the question at y `cy`. Draws nothing while the prompt is closed.
void yes_no(const sh::menu::YesNoPrompt& prompt, const char* question, int cy);

}  // namespace sh::ui::nm
