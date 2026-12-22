/*
 * SPDX-License-Identifier: MIT
 *
 * OLED status screen for the left half (128x32), drawn with the thin 5x7 letters of the Sofle:
 *
 *   [output] o * o o o     < [battery bar]  87% [bolt]
 *   LAYER                  > [battery bar]  92%
 *
 * The dots are the Bluetooth profiles. "<" is the left half and ">" the right one. The bolt means
 * that the left half has USB power. The right half does not report whether it is charging.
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

#define SCREEN_W 128
#define SCREEN_H 32
#define ROW_BYTES (SCREEN_W / 8)
#define PALETTE_BYTES 8

#define MARGIN 1

#define GLYPH_W 5
#define GLYPH_STEP (GLYPH_W + 1)

/* Vertical center of each row of information. */
#define TOP_ROW 7
#define BOTTOM_ROW 24

#define DOT_SIZE 5
#define DOT_STEP 7
/* Fixed, so that the dots stay put when the icon changes. The widest icon takes 14 columns. */
#define DOTS_X 20

/* Columns of the battery block. The numbers end at the same column in both rows. */
#define SIDE_X 63
#define BAR_X 70
#define BAR_W 22
#define BAR_H 3
#define PERCENT_END 119
#define BOLT_X 122

/* The left block ends before the batteries: 9 letters. */
#define LAYER_MAX_LEN 9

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

static uint8_t __aligned(4) canvas[PALETTE_BYTES + ROW_BYTES * SCREEN_H];
static lv_image_dsc_t canvas_dsc;
static lv_obj_t *canvas_image;

static void pixel(int x, int y) {
    if (x < 0 || x >= SCREEN_W || y < 0 || y >= SCREEN_H) {
        return;
    }

    canvas[PALETTE_BYTES + y * ROW_BYTES + x / 8] |= 0x80 >> (x % 8);
}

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

/* Bonded, but the device is not connected. */
ICON(icon_bt_offline,  //
     "...#..........", //
     "...##.........", //
     "...#.#........", //
     "#..#..#.......", //
     ".#.#.#...#...#", //
     "..###.....#.#.", //
     "...#.......#..", //
     "..###.....#.#.", //
     ".#.#.#...#...#", //
     "#..#..#.......", //
     "...#.#........", //
     "...##.........", //
     "...#..........");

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

static void draw_icon(const struct icon *icon, int x, int center_y) {
    int top = center_y - icon->height / 2;

    for (int j = 0; j < icon->height; j++) {
        for (int i = 0; icon->rows[j][i]; i++) {
            if (icon->rows[j][i] == '#') {
                pixel(x + i, top + j);
            }
        }
    }
}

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

    draw_icon(icons[state->output], MARGIN, TOP_ROW);

    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        int x = DOTS_X + i * DOT_STEP;
        int y = TOP_ROW - DOT_SIZE / 2;

        if (i == state->profile) {
            fill(x + 1, y, DOT_SIZE - 2, DOT_SIZE);
            fill(x, y + 1, DOT_SIZE, DOT_SIZE - 2);
        } else {
            fill(x + 2, TOP_ROW, 1, 1);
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

    draw_text(MARGIN, BOTTOM_ROW, text);
}

static void draw_battery(const struct icon *side, int center_y, uint8_t level) {
    char text[5];

    draw_icon(side, SIDE_X, center_y);

    // A thin line for the whole charge, thicker up to the current level.
    fill(BAR_X, center_y, BAR_W, 1);

    // ZMK reports 0 until the first reading arrives and while the right half is disconnected.
    if (level == 0) {
        snprintf(text, sizeof(text), "--");
    } else {
        level = MIN(level, 100);
        fill(BAR_X, center_y - BAR_H / 2, MAX(BAR_W * level / 100, 1), BAR_H);
        snprintf(text, sizeof(text), "%u%%", level);
    }

    draw_text(PERCENT_END - ((int)strlen(text) * GLYPH_STEP - 2), center_y, text);
}

static void status_update_cb(struct status_state state) {
    memset(canvas + PALETTE_BYTES, 0, ROW_BYTES * SCREEN_H);

    draw_output(&state);
    draw_layer(&state);
    draw_battery(&icon_left, TOP_ROW, state.left);
    draw_battery(&icon_right, BOTTOM_ROW, state.right);

    if (state.usb_powered) {
        draw_icon(&icon_bolt, BOLT_X, TOP_ROW);
    }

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
                .w = SCREEN_W,
                .h = SCREEN_H,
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
