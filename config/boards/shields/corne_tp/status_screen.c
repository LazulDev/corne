/*
 * SPDX-License-Identifier: MIT
 *
 * OLED status screen for the left half, drawn with the thin 5x7 letters of the Sofle. The panel is
 * 128x32 and it is mounted on its side, so everything is laid out as 32x128:
 *
 *   [output]     USB or Bluetooth, in negative
 *   <    87%     battery of the left half
 *   [bolt] ---   USB power, and a bar with the same level
 *   >    92%     battery of the right half, which does not report whether it is charging
 *        ---
 *
 *   moon and stars
 *
 *   o * o o o    Bluetooth profiles
 *   LAYER
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <lvgl.h>

#include <zmk/battery.h>
#include <zmk/ble.h>
#include <zmk/display.h>
#include <zmk/display/status_screen.h>
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/split/central.h>
#include <zmk/usb.h>

#define PANEL_W 128
#define PANEL_H 32
#define ROW_BYTES (PANEL_W / 8)
#define PALETTE_BYTES 8

/* What you see with the keyboard in front of you. */
#define VIEW_W PANEL_H
#define VIEW_H PANEL_W

#define GLYPH_W 5
#define GLYPH_STEP (GLYPH_W + 1)

/* Vertical center of each row. */
#define OUTPUT_Y 7
#define LEFT_Y 23
#define RIGHT_Y 45
#define MOON_Y 81
#define DOTS_Y 110
#define LAYER_Y 122
/* From a battery percentage to its bar. */
#define BAR_OFFSET 9

/* White block behind the output icon, at the top left corner. */
#define OUTPUT_W 25
#define OUTPUT_H 15

#define DOT_SIZE 5
#define DOT_STEP 6

/* As wide as "100%", which ends at the right edge. */
#define BAR_W 23
#define BAR_H 3

#define LAYER_MAX_LEN 5

enum output_icon { OUTPUT_NONE, OUTPUT_USB, OUTPUT_BT, OUTPUT_BT_OFFLINE, OUTPUT_BT_OPEN };

struct status_state {
    enum output_icon output;
    uint8_t profile;
    uint8_t left;
    uint8_t right;
    bool usb_powered;
    zmk_keymap_layer_index_t layer_index;
    const char *layer_name;
};

static uint8_t __aligned(4) canvas[PALETTE_BYTES + ROW_BYTES * PANEL_H];
static lv_image_dsc_t canvas_dsc;
static lv_obj_t *canvas_image;

static void set_pixel(int x, int y, bool on) {
    if (x < 0 || x >= VIEW_W || y < 0 || y >= VIEW_H) {
        return;
    }

    // The start of the panel is at the bottom of the view, and its first row at the left.
    int column = PANEL_W - 1 - y;
    uint8_t *byte = &canvas[PALETTE_BYTES + x * ROW_BYTES + column / 8];

    WRITE_BIT(*byte, 7 - column % 8, on);
}

static void pixel(int x, int y) { set_pixel(x, y, true); }

static void fill(int x, int y, int width, int height) {
    for (int j = 0; j < height; j++) {
        for (int i = 0; i < width; i++) {
            pixel(x + i, y + j);
        }
    }
}

struct icon {
    uint8_t height;
    const char *const *rows;
};

#define ICON(name, ...)                                                                            \
    static const char *const name##_rows[] = {__VA_ARGS__};                                        \
    static const struct icon name = {ARRAY_SIZE(name##_rows), name##_rows}

ICON(icon_usb,         //
     ".......##.....", //
     ".....####.....", //
     "....#..##.....", //
     ".#.#.......#..", //
     "###........##.", //
     "##############", //
     "###..#.....##.", //
     ".#....#....#..", //
     ".......####...", //
     ".........##...", //
     ".........##...");

ICON(icon_bt,   //
     "...#...", //
     "...##..", //
     "...#.#.", //
     "#..#..#", //
     ".#.#.#.", //
     "..###..", //
     "...#...", //
     "..###..", //
     ".#.#.#.", //
     "#..#..#", //
     "...#.#.", //
     "...##..", //
     "...#...");

/* Bonded, but the device is not connected. Padded to keep the symbol in the center. */
ICON(icon_bt_offline,       //
     ".........#.........", //
     ".........##........", //
     ".........#.#.......", //
     "......#..#..#......", //
     ".......#.#.#.......", //
     "........###....#.#.", //
     ".........#......#..", //
     "........###....#.#.", //
     ".......#.#.#.......", //
     "......#..#..#......", //
     ".........#.#.......", //
     ".........##........", //
     ".........#.........");

/* Nothing paired in this profile yet: waves, it can be found. */
ICON(icon_bt_open,    //
     "......#......", //
     "......##.....", //
     ".#....#.#..#.", //
     "#..#..#..#..#", //
     "#...#.#.#...#", //
     "#....###....#", //
     "#.....#.....#", //
     "#....###....#", //
     "#...#.#.#...#", //
     "#..#..#..#..#", //
     ".#....#.#..#.", //
     "......##.....", //
     "......#......");

ICON(icon_none, //
     "#.....#", //
     ".#...#.", //
     "..#.#..", //
     "...#...", //
     "..#.#..", //
     ".#...#.", //
     "#.....#");

ICON(icon_left, "..#", ".#.", "#..", ".#.", "..#");
ICON(icon_right, "#..", ".#.", "..#", ".#.", "#..");
ICON(icon_bolt, //
     "....#",   //
     "...#.",   //
     "..#..",   //
     ".#...",   //
     "#####",   //
     "...#.",   //
     "..#..",   //
     ".#...",   //
     "#....");

/* Decoration, as wide as the view. */
ICON(icon_moon,                          //
     "..............#.................", //
     ".............###................", //
     "..............#.................", //
     "................................", //
     ".....#..........................", //
     "................................", //
     "................................", //
     "............................#...", //
     "...........##...................", //
     ".........###....................", //
     ".......##.#.....................", //
     "......#...#.....................", //
     ".....#...#......................", //
     "....#....#............#.........", //
     "....#....#............#.........", //
     "...#.....#..........#####.......", //
     "...#.....#............#.........", //
     "..#......#............#.........", //
     "..#......#......................", //
     "..#......#......................", //
     "..#.......#.....................", //
     "..#.......#.....................", //
     "..#........#....................", //
     "..#.........#...................", //
     "...#.........#..................", //
     "...#..........##........##......", //
     "....#...........#########...#...", //
     "....#...................#.......", //
     ".....#.................#........", //
     "......#...............#.........", //
     ".......##...........##..........", //
     ".........##.......##............", //
     "...........#######..............", //
     "................................", //
     ".........................#......", //
     "........................###.....", //
     "...#.....................#......", //
     "................................", //
     ".................#..............");

static void draw_icon(const struct icon *icon, int x, int center_y, bool on) {
    int top = center_y - icon->height / 2;

    for (int j = 0; j < icon->height; j++) {
        for (int i = 0; icon->rows[j][i]; i++) {
            if (icon->rows[j][i] == '#') {
                set_pixel(x + i, top + j, on);
            }
        }
    }
}

static int text_width(const char *text) { return (int)strlen(text) * GLYPH_STEP - 1; }

/* Same letters as the Sofle. Five columns per glyph, low bit at the top. */
static void draw_text(int x, int center_y, const char *text) {
    static const char keys[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ%+-/";
    static const uint8_t glyphs[][GLYPH_W] = {
        {62, 81, 73, 69, 62},  {0, 66, 127, 64, 0},   {66, 97, 81, 73, 70},  {33, 65, 69, 75, 49},
        {24, 20, 18, 127, 16}, {39, 69, 69, 69, 57},  {60, 74, 73, 73, 48},  {1, 113, 9, 5, 3},
        {54, 73, 73, 73, 54},  {6, 73, 73, 41, 30},   {126, 9, 9, 9, 126},   {127, 73, 73, 73, 54},
        {62, 65, 65, 65, 34},  {127, 65, 65, 34, 28}, {127, 73, 73, 73, 65}, {127, 9, 9, 9, 1},
        {62, 65, 73, 73, 122}, {127, 8, 8, 8, 127},   {0, 65, 127, 65, 0},   {32, 64, 65, 63, 1},
        {127, 8, 20, 34, 65},  {127, 64, 64, 64, 64}, {127, 2, 12, 2, 127},  {127, 4, 8, 16, 127},
        {62, 65, 65, 65, 62},  {127, 9, 9, 9, 6},     {62, 65, 81, 33, 94},  {127, 9, 25, 41, 70},
        {38, 73, 73, 73, 50},  {1, 1, 127, 1, 1},     {63, 64, 64, 64, 63},  {31, 32, 64, 32, 31},
        {63, 64, 56, 64, 63},  {99, 20, 8, 20, 99},   {7, 8, 112, 8, 7},     {97, 81, 73, 69, 67},
        {99, 19, 8, 100, 99},  {8, 8, 62, 8, 8},      {8, 8, 8, 8, 8},       {32, 16, 8, 4, 2},
    };

    for (; *text; text++, x += GLYPH_STEP) {
        char c = *text >= 'a' && *text <= 'z' ? *text - 'a' + 'A' : *text;
        const char *key = strchr(keys, c);

        if (key == NULL) {
            continue;
        }

        for (int i = 0; i < GLYPH_W; i++) {
            for (int j = 0; j < 7; j++) {
                if (glyphs[key - keys][i] & BIT(j)) {
                    pixel(x + i, center_y - 3 + j);
                }
            }
        }
    }
}

static void draw_output(const struct status_state *state) {
    static const struct icon *const icons[] = {
        [OUTPUT_NONE] = &icon_none,       [OUTPUT_USB] = &icon_usb,
        [OUTPUT_BT] = &icon_bt,           [OUTPUT_BT_OFFLINE] = &icon_bt_offline,
        [OUTPUT_BT_OPEN] = &icon_bt_open,
    };

    const struct icon *icon = icons[state->output];

    fill(0, 0, OUTPUT_W, OUTPUT_H);
    draw_icon(icon, (OUTPUT_W - (int)strlen(icon->rows[0])) / 2, OUTPUT_Y, false);
}

static void draw_profiles(const struct status_state *state) {
    int dots_width = (ZMK_BLE_PROFILE_COUNT - 1) * DOT_STEP + DOT_SIZE;

    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        int x = (VIEW_W - dots_width) / 2 + i * DOT_STEP;
        int y = DOTS_Y - DOT_SIZE / 2;

        if (i == state->profile) {
            // A ring, lighter than a solid dot.
            fill(x + 1, y, DOT_SIZE - 2, 1);
            fill(x + 1, y + DOT_SIZE - 1, DOT_SIZE - 2, 1);
            fill(x, y + 1, 1, DOT_SIZE - 2);
            fill(x + DOT_SIZE - 1, y + 1, 1, DOT_SIZE - 2);
        } else {
            fill(x + 2, DOTS_Y, 1, 1);
        }
    }
}

static void draw_layer(const struct status_state *state) {
    char text[LAYER_MAX_LEN + 1];

    if (state->layer_name == NULL || state->layer_name[0] == '\0') {
        snprintf(text, sizeof(text), "%u", state->layer_index);
    } else {
        snprintf(text, sizeof(text), "%s", state->layer_name);
    }

    draw_text((VIEW_W - text_width(text)) / 2, LAYER_Y, text);
}

static void draw_battery(const struct icon *side, int center_y, uint8_t level, bool charging) {
    int bar_x = VIEW_W - BAR_W;
    int bar_y = center_y + BAR_OFFSET;
    char text[5];

    draw_icon(side, 0, center_y, true);
    if (charging) {
        draw_icon(&icon_bolt, 0, bar_y, true);
    }

    // A thin line for the whole charge, thicker up to the current level.
    fill(bar_x, bar_y, BAR_W, 1);

    // ZMK reports 0 until the first reading arrives and while the right half is disconnected.
    if (level == 0) {
        snprintf(text, sizeof(text), "--");
    } else {
        level = MIN(level, 100);
        fill(bar_x, bar_y - BAR_H / 2, MAX(BAR_W * level / 100, 1), BAR_H);
        snprintf(text, sizeof(text), "%u%%", level);
    }

    draw_text(VIEW_W - text_width(text), center_y, text);
}

static void status_update_cb(struct status_state state) {
    memset(canvas + PALETTE_BYTES, 0, ROW_BYTES * PANEL_H);

    draw_output(&state);
    draw_battery(&icon_left, LEFT_Y, state.left, state.usb_powered);
    draw_battery(&icon_right, RIGHT_Y, state.right, false);
    draw_icon(&icon_moon, 0, MOON_Y, true);
    draw_profiles(&state);
    draw_layer(&state);

    lv_obj_invalidate(canvas_image);
}

static enum output_icon get_output(void) {
    enum zmk_transport transport = zmk_endpoint_get_selected().transport;

    // If we aren't connected, show what we're *trying* to connect to.
    if (transport == ZMK_TRANSPORT_NONE) {
        transport = zmk_endpoint_get_preferred_transport();
    }

    switch (transport) {
    case ZMK_TRANSPORT_USB:
        return zmk_endpoint_is_connected() ? OUTPUT_USB : OUTPUT_NONE;
    case ZMK_TRANSPORT_BLE:
        if (zmk_ble_active_profile_is_open()) {
            return OUTPUT_BT_OPEN;
        }
        return zmk_ble_active_profile_is_connected() ? OUTPUT_BT : OUTPUT_BT_OFFLINE;
    default:
        return OUTPUT_NONE;
    }
}

static struct status_state status_get_state(const zmk_event_t *eh) {
    zmk_keymap_layer_index_t layer = zmk_keymap_highest_layer_active();
    struct status_state state = {
        .output = get_output(),
        .profile = zmk_ble_active_profile_index(),
        .left = zmk_battery_state_of_charge(),
        .usb_powered = zmk_usb_is_powered(),
        .layer_index = layer,
        .layer_name = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(layer)),
    };

    zmk_split_central_get_peripheral_battery_level(0, &state.right);

    return state;
}

ZMK_DISPLAY_WIDGET_LISTENER(corne_tp_status, struct status_state, status_update_cb,
                            status_get_state)
ZMK_SUBSCRIPTION(corne_tp_status, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(corne_tp_status, zmk_peripheral_battery_state_changed);
ZMK_SUBSCRIPTION(corne_tp_status, zmk_usb_conn_state_changed);
ZMK_SUBSCRIPTION(corne_tp_status, zmk_endpoint_changed);
ZMK_SUBSCRIPTION(corne_tp_status, zmk_ble_active_profile_changed);
ZMK_SUBSCRIPTION(corne_tp_status, zmk_layer_state_changed);

lv_obj_t *zmk_display_status_screen(void) {
    // The panel shows LVGL's black as lit pixels: background first, then ink.
    static const uint8_t palette[PALETTE_BYTES] = {255, 255, 255, 255, 0, 0, 0, 255};
    lv_obj_t *screen = lv_obj_create(NULL);

    memcpy(canvas, palette, sizeof(palette));
    canvas_dsc = (lv_image_dsc_t){
        .header =
            {
                .magic = LV_IMAGE_HEADER_MAGIC,
                .cf = LV_COLOR_FORMAT_I1,
                .w = PANEL_W,
                .h = PANEL_H,
                .stride = ROW_BYTES,
            },
        .data_size = sizeof(canvas),
        .data = canvas,
    };

    canvas_image = lv_image_create(screen);
    lv_image_set_src(canvas_image, &canvas_dsc);
    corne_tp_status_init();

    return screen;
}
