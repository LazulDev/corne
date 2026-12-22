/*
 * SPDX-License-Identifier: MIT
 *
 * OLED status screen for the left half, drawn with the thin 5x7 letters of the Sofle. The panel is
 * 128x32 and it is mounted on its side, so everything is laid out as 32x128:
 *
 *   [output]     USB or Bluetooth
 *   <    87%     battery of the left half
 *   [bolt] ---   USB power, and a bar with the same level
 *   >    92%     battery of the right half, which does not report whether it is charging
 *        ---
 *
 *   pet          sleeps, types, dances, does sums or looks tired
 *
 *   o * o o o    Bluetooth profiles
 *   LAYER
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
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
#include <zmk/events/position_state_changed.h>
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
#define DOTS_Y 110
#define LAYER_Y 122
/* From a battery percentage to its bar. */
#define BAR_OFFSET 9

#define DOT_SIZE 5
#define DOT_STEP 6

/* As wide as "100%", which ends at the right edge. */
#define BAR_W 23
#define BAR_H 3

#define LAYER_MAX_LEN 5

/* The pet has these rows for itself. Multiples of 8, the smallest step the panel can update. */
#define PET_TOP 56
#define PET_BOTTOM 104

#define PET_STEP_MS 100
#define PET_TYPING_MS 1500
#define PET_YAWN_MS 27000
#define PET_SLEEP_MS 30000
/* How long the calculator stays after leaving the numbers layer. */
#define PET_CALC_MS 1000
/* Battery percentage, of either half, that makes it look tired. */
#define PET_TIRED_LEVEL 20
/* NUMBERS in corne_tp.keymap. */
#define PET_CALC_LAYER 2

/* Each key adds energy and each step takes some. About 30 words per minute keep it dancing. */
#define PET_ENERGY_KEY 8
#define PET_ENERGY_STEP 2
#define PET_ENERGY_MAX 100
#define PET_ENERGY_DANCE 60
#define PET_ENERGY_STOP 20

enum output_icon { OUTPUT_NONE, OUTPUT_USB, OUTPUT_BT, OUTPUT_BT_OFFLINE, OUTPUT_BT_OPEN };

struct status_state {
    enum output_icon output;
    uint8_t profile;
    uint8_t left;
    uint8_t right;
    bool usb_powered;
    zmk_keymap_layer_index_t layer_index;
    zmk_keymap_layer_id_t layer_id;
    const char *layer_name;
};

static uint8_t __aligned(4) canvas[PALETTE_BYTES + ROW_BYTES * PANEL_H];
static lv_image_dsc_t canvas_dsc;
static lv_obj_t *canvas_image;

enum pet_mood { PET_AWAKE, PET_YAWNING, PET_ASLEEP, PET_TYPING, PET_DANCING, PET_CALCULATING };

/* Everything that changes the drawing of the pet, to redraw it only when needed. */
struct pet_pose {
    enum pet_mood mood;
    bool tired;
    uint8_t frame;
    uint32_t sum;
};

/* Written from other threads. */
static atomic_t pet_keys;
static atomic_t pet_last_key;
static atomic_t pet_last_touch;

/* Only for the display thread. */
static struct status_state shown;
static struct pet_pose pet;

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

static void clear(int x, int y, int width, int height) {
    for (int j = 0; j < height; j++) {
        for (int i = 0; i < width; i++) {
            set_pixel(x + i, y + j, false);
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

ICON(icon_usb,  //
     "...#...", //
     "..###..", //
     "...#...", //
     "...#.##", //
     "##.#.##", //
     "##.#.#.", //
     ".#.##..", //
     ".#.#...", //
     "..##...", //
     "...#...", //
     "...#...", //
     "..###..", //
     "..###..");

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
ICON(icon_bt_offline, //
     "...#.........", //
     "...##........", //
     "...#.#.......", //
     "#..#..#......", //
     ".#.#.#.......", //
     "..###.....#.#", //
     "...#.......#.", //
     "..###.....#.#", //
     ".#.#.#.......", //
     "#..#..#......", //
     "...#.#.......", //
     "...##........", //
     "...#.........");

/* Nothing paired in this profile yet: waves, it can be found. */
ICON(icon_bt_open,    //
     "...#.........", //
     "...##........", //
     "...#.#.....#.", //
     "#..#..#.....#", //
     ".#.#.#...#..#", //
     "..###.....#.#", //
     "...#......#.#", //
     "..###.....#.#", //
     ".#.#.#...#..#", //
     "#..#..#.....#", //
     "...#.#.....#.", //
     "...##........", //
     "...#.........");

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

/* The pet, a mochi, in pieces. */
ICON(icon_mochi,                 //
     "........########........", //
     ".....###........###.....", //
     "...##..............##...", //
     "..#..................#..", //
     ".#....................#.", //
     ".#....................#.", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     ".#....................#.", //
     ".#....................#.", //
     "..##....########....##..", //
     "....####........####....");

ICON(icon_mochi_flat,              //
     "........##########........", //
     ".....###..........###.....", //
     "...##................##...", //
     "..#....................#..", //
     ".#......................#.", //
     "#........................#", //
     "#........................#", //
     "#........................#", //
     "#........................#", //
     "#........................#", //
     "#........................#", //
     "#........................#", //
     "#........................#", //
     ".#......................#.", //
     "..##....##########....##..", //
     "....####..........####....");

ICON(icon_mochi_tall,            //
     "........########........", //
     ".....###........###.....", //
     "...##..............##...", //
     "..#..................#..", //
     ".#....................#.", //
     ".#....................#.", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     "#......................#", //
     ".#....................#.", //
     ".#....................#.", //
     "..##....########....##..", //
     "....####........####....");

ICON(icon_eye_open, //
     "##",          //
     "##",          //
     "##");

ICON(icon_eye_blink, //
     "####");

ICON(icon_glasses,           //
     "#..................#", //
     ".#................#.", //
     "..######....######..", //
     "..#....######....#..", //
     "..#....#....#....#..", //
     "...####......####...");

ICON(icon_eye_happy, //
     "..#..",        //
     ".#.#.",        //
     "#...#");

ICON(icon_eye_closed, //
     "#...#",         //
     ".###.");

ICON(icon_eye_tired, //
     "...##",        //
     "###..",        //
     ".##..",        //
     ".....",        //
     "#...#",        //
     ".###.");

ICON(icon_eye_tired_closed, //
     ".....",               //
     "...##",               //
     "###..",               //
     ".....",               //
     "#...#",               //
     ".###.");

ICON(icon_mouth_smile, //
     "#..#",           //
     ".##.");

ICON(icon_mouth_open, //
     "####",          //
     "#..#",          //
     ".##.");

ICON(icon_mouth_tongue, //
     "#######",         //
     "..#..#.",         //
     "..#..#.",         //
     "...##..");

ICON(icon_question, //
     ".##.",        //
     "#..#",        //
     "..#.",        //
     ".#..",        //
     "....",        //
     ".#..");

ICON(icon_mouth_breath, //
     "##",              //
     "##");

ICON(icon_mouth_yawn, //
     ".##.",          //
     "#..#",          //
     "#..#",          //
     ".##.");

ICON(icon_mouth_tired, //
     ".##.",           //
     "#..#");

ICON(icon_cheek, //
     "#.#");

ICON(icon_moon, //
     "..##.",   //
     ".#...",   //
     "#....",   //
     "#....",   //
     "#...#",   //
     ".###.");

ICON(icon_note, //
     "..#..",   //
     "..##.",   //
     "..#.#",   //
     "..#..",   //
     "###..",   //
     "###..");

ICON(icon_star, //
     ".#.",     //
     "###",     //
     ".#.");

ICON(icon_z_small, //
     "###",        //
     ".#.",        //
     "###");

ICON(icon_z_medium, //
     "####",        //
     "..#.",        //
     ".#..",        //
     "####");

ICON(icon_z_large, //
     "#####",      //
     "...#.",      //
     "..#..",      //
     ".#...",      //
     "#####");

ICON(icon_drop, //
     ".#.",     //
     ".#.",     //
     "#.#",     //
     "#.#",     //
     ".#.");

ICON(icon_battery_empty, //
     "##########.",      //
     "#........#.",      //
     "#.#......##",      //
     "#.#......##",      //
     "#........#.",      //
     "##########.");

ICON(icon_calculator,     //
     "#################", //
     "#...............#", //
     "#...............#", //
     "#...............#", //
     "#...............#", //
     "#...............#", //
     "#...............#", //
     "#...............#", //
     "#.##..##.##..##.#", //
     "#.##..##.##..##.#", //
     "#...............#", //
     "#################");

ICON(icon_nightcap,                  //
     ".......########.............", //
     "....###........####.........", //
     "...#...............##.......", //
     "..#......##..........#......", //
     ".#..##...##.......##..#.....", //
     ".#..##............##...#....", //
     "#...................#...#...", //
     "######################..#...", //
     "#....................#...#..", //
     "#....................#...#..", //
     "######################...#..", //
     ".....................#...#..", //
     ".....................#..#...", //
     "......................###...", //
     ".....................#####..", //
     ".....................#####..", //
     ".....................#####..", //
     "......................###...");

ICON(icon_eye_down, //
     "##",          //
     "##");

ICON(icon_eye_down_tired, //
     "####",              //
     ".##.");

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

    // At the left edge, so that the Bluetooth symbol stays put in all its variants.
    draw_icon(icons[state->output], 0, OUTPUT_Y);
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

    draw_icon(side, 0, center_y);
    if (charging) {
        draw_icon(&icon_bolt, 0, bar_y);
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

static void draw_centered(const struct icon *icon, int center_x, int center_y) {
    draw_icon(icon, center_x - (int)strlen(icon->rows[0]) / 2, center_y);
}

static void draw_mirrored(const struct icon *icon, int center_x, int center_y) {
    int width = strlen(icon->rows[0]);
    int right = center_x + width / 2;

    for (int j = 0; j < icon->height; j++) {
        for (int i = 0; i < width; i++) {
            if (icon->rows[j][i] == '#') {
                pixel(right - i, center_y - icon->height / 2 + j);
            }
        }
    }
}

static void draw_calculator(int center_x, int top, uint32_t sum) {
    // Tiny digits, low bit at the left.
    static const uint8_t digits[][5] = {
        {7, 5, 5, 5, 7}, {2, 3, 2, 2, 7}, {7, 4, 7, 1, 7}, {7, 4, 6, 4, 7}, {5, 5, 7, 4, 4},
        {7, 1, 7, 4, 7}, {7, 1, 7, 5, 7}, {7, 4, 4, 2, 2}, {7, 5, 7, 5, 7}, {7, 5, 7, 4, 7},
    };
    int width = strlen(icon_calculator.rows[0]);
    int left = center_x - width / 2;

    clear(left, top, width, icon_calculator.height);
    draw_icon(&icon_calculator, left, top + icon_calculator.height / 2);

    // A made-up number that changes with every key. The real ones could be a PIN.
    uint32_t number = (sum * 377 + 128) % 1000;

    for (int i = 2; i >= 0; i--, number /= 10) {
        for (int j = 0; j < 5; j++) {
            for (int k = 0; k < 3; k++) {
                if (digits[number % 10][j] & BIT(k)) {
                    pixel(left + 3 + i * 4 + k, top + 2 + j);
                }
            }
        }
    }
}

/* The sums don't add up: it looks at the calculator over its glasses, with the tongue out. */
static void draw_sums(int x, int top) {
    const struct icon *eyes = pet.tired ? &icon_eye_down_tired : &icon_eye_down;
    bool puzzled = pet.frame % 2;

    // One eyebrow goes up with the question mark.
    fill(x - 7, top + 4, 3, 1);
    fill(x + 4, top + (puzzled ? 3 : 4), 3, 1);
    draw_centered(eyes, x - 5, top + 7);
    draw_mirrored(eyes, x + 4, top + 7);
    draw_icon(&icon_glasses, x - 10, top + 10);
    draw_centered(&icon_mouth_tongue, x + (puzzled ? 1 : 0), top + 16);
    if (puzzled && !pet.tired) {
        draw_icon(&icon_question, 27, top - 4);
    }

    draw_calculator(x, 92, pet.sum);
    // Its hands, holding it.
    fill(x - 10, 93, 3, 2);
    fill(x + 7, 93, 3, 2);
}

static void draw_pet(void) {
    static const int8_t sway[] = {-2, 0, 2, 0};
    const struct icon *body = &icon_mochi;
    const struct icon *eyes = &icon_eye_open;
    const struct icon *mouth = &icon_mouth_smile;
    int frame = pet.frame;
    int x = VIEW_W / 2;
    int bottom = 100;
    int look = 0;

    clear(0, PET_TOP, VIEW_W, PET_BOTTOM - PET_TOP);

    switch (pet.mood) {
    case PET_AWAKE:
        if (frame == 6 || frame == 15) {
            eyes = &icon_eye_blink;
        } else if (frame == 9 || frame == 10) {
            look = -2;
        } else if (frame == 11 || frame == 12) {
            look = 2;
        }
        break;
    case PET_YAWNING:
        eyes = &icon_eye_closed;
        mouth = &icon_mouth_yawn;
        break;
    case PET_ASLEEP:
        // It breathes, as soft as a mochi.
        body = frame >= 2 ? &icon_mochi_flat : &icon_mochi;
        eyes = &icon_eye_closed;
        mouth = &icon_mouth_breath;
        draw_icon(&icon_moon, 2, 63);
        draw_icon(&icon_star, 10, 69);
        if (frame >= 1) {
            draw_icon(&icon_z_small, 19, 72);
        }
        if (frame >= 2) {
            draw_icon(&icon_z_medium, 22, 66);
        }
        if (frame >= 3) {
            draw_icon(&icon_z_large, 27, 60);
        }
        break;
    case PET_TYPING:
        // It laughs for one second out of five.
        if (frame == 2 || frame == 3) {
            eyes = &icon_eye_happy;
            mouth = &icon_mouth_open;
        }
        break;
    case PET_DANCING:
        // It jumps to one side, lands flat in the middle and jumps to the other.
        eyes = &icon_eye_happy;
        mouth = &icon_mouth_open;
        x += sway[frame];
        if (frame % 2 == 0) {
            bottom -= 5;
        } else {
            body = &icon_mochi_flat;
        }
        draw_icon(&icon_note, frame < 2 ? 2 : 25, 64);
        draw_icon(&icon_star, frame < 2 ? 26 : 3, 66);
        break;
    case PET_CALCULATING:
        // It stretches to look over the calculator.
        body = &icon_mochi_tall;
        bottom = 96;
        break;
    }

    if (pet.tired && pet.mood != PET_ASLEEP && pet.mood != PET_CALCULATING) {
        body = &icon_mochi_flat;
    }

    int top = bottom - body->height + 1;

    if (pet.tired && pet.mood != PET_ASLEEP) {
        bool closed = eyes == &icon_eye_blink || eyes == &icon_eye_closed;

        eyes = closed ? &icon_eye_tired_closed : &icon_eye_tired;
        if (pet.mood != PET_YAWNING) {
            mouth = &icon_mouth_tired;
        }
        // The battery blinks and the sweat runs down.
        if (frame % 2 == 0) {
            draw_centered(&icon_battery_empty, VIEW_W / 2 - 1, 63);
        }
        draw_icon(&icon_drop, 29, top - 2 + frame % 4);
    }

    draw_centered(body, x, top + body->height / 2);
    if (pet.mood == PET_ASLEEP) {
        // The nightcap wraps the top of the head, and its tip hangs down the right side.
        clear(x - 12, top - 7, 28, 11);
        clear(x + 9, top + 4, 7, 7);
        draw_icon(&icon_nightcap, x - 12, top + 2);
    }
    if (pet.mood == PET_CALCULATING) {
        draw_sums(x, top);
        return;
    }

    draw_centered(eyes, x - 6 + look, top + 7);
    draw_mirrored(eyes, x + 5 + look, top + 7);
    draw_centered(mouth, x + look, top + 10);
    if (!pet.tired) {
        draw_icon(&icon_cheek, x - 10, top + 11);
        draw_icon(&icon_cheek, x + 7, top + 11);
    }
}

static bool pet_is_tired(void) {
    // 0 means that there is no reading.
    return (shown.left > 0 && shown.left <= PET_TIRED_LEVEL) ||
           (shown.right > 0 && shown.right <= PET_TIRED_LEVEL);
}

/* Awake or typing, it only moves now and then. The other frames are all the same, and so
 * are these moods without the tired signs: a single number saves sending them to the panel. */
static uint8_t pet_still_frame(enum pet_mood mood, uint8_t frame) {
    switch (mood) {
    case PET_AWAKE:
        return frame == 6 || frame == 15    ? 6
               : frame == 9 || frame == 10  ? 9
               : frame == 11 || frame == 12 ? 11
                                            : 0;
    case PET_TYPING:
        return frame == 2 || frame == 3 ? 2 : 0;
    case PET_YAWNING:
        return 0;
    default:
        return frame;
    }
}

static void pet_timer_cb(lv_timer_t *timer) {
    // Steps of PET_STEP_MS per frame, and frames before starting again.
    static const struct {
        uint8_t steps;
        uint8_t frames;
    } timing[] = {
        [PET_AWAKE] = {5, 16},  [PET_YAWNING] = {5, 4}, [PET_ASLEEP] = {8, 4},
        [PET_TYPING] = {5, 10}, [PET_DANCING] = {2, 4}, [PET_CALCULATING] = {10, 4},
    };
    static uint32_t step;
    static uint32_t seen_keys;
    static uint32_t last_calc;
    static bool calculated;
    static int energy;
    static bool dancing;

    uint32_t now = k_uptime_get_32();
    uint32_t keys = atomic_get(&pet_keys);
    uint32_t since_key = now - (uint32_t)atomic_get(&pet_last_key);
    uint32_t since_touch = now - (uint32_t)atomic_get(&pet_last_touch);
    uint32_t idle = MIN(since_key, since_touch);
    struct pet_pose next = {.tired = pet_is_tired()};

    energy += MIN(keys - seen_keys, PET_ENERGY_MAX) * PET_ENERGY_KEY;
    energy = CLAMP(energy - PET_ENERGY_STEP, 0, PET_ENERGY_MAX);
    seen_keys = keys;
    dancing = energy >= (dancing ? PET_ENERGY_STOP : PET_ENERGY_DANCE);

    if (shown.layer_id == PET_CALC_LAYER) {
        last_calc = now;
        calculated = true;
    } else if (now - last_calc >= PET_CALC_MS) {
        calculated = false;
    }

    if (calculated) {
        next.mood = PET_CALCULATING;
        next.sum = keys;
    } else if (keys > 0 && since_key < PET_TYPING_MS) {
        next.mood = dancing && !next.tired ? PET_DANCING : PET_TYPING;
    } else if (idle >= PET_SLEEP_MS) {
        next.mood = PET_ASLEEP;
    } else if (idle >= PET_YAWN_MS) {
        next.mood = PET_YAWNING;
    } else {
        next.mood = PET_AWAKE;
    }

    step = next.mood == pet.mood ? step + 1 : 0;
    next.frame = step / timing[next.mood].steps % timing[next.mood].frames;

    if (!next.tired) {
        next.frame = pet_still_frame(next.mood, next.frame);
    }

    if (next.mood == pet.mood && next.tired == pet.tired && next.frame == pet.frame &&
        next.sum == pet.sum) {
        return;
    }

    pet = next;
    draw_pet();

    // Send only the rows of the pet, which are columns of the panel.
    lv_area_t area = {
        .x1 = PANEL_W - PET_BOTTOM,
        .y1 = 0,
        .x2 = PANEL_W - PET_TOP - 1,
        .y2 = PANEL_H - 1,
    };
    lv_obj_invalidate_area(canvas_image, &area);
}

static int pet_key_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *event = as_zmk_position_state_changed(eh);

    if (event != NULL && event->state) {
        atomic_set(&pet_last_key, k_uptime_get_32());
        atomic_inc(&pet_keys);
    }

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(corne_tp_pet, pet_key_listener);
ZMK_SUBSCRIPTION(corne_tp_pet, zmk_position_state_changed);

/* The trackpad keeps it awake too. */
static void pet_touch_listener(struct input_event *event, void *user_data) {
    atomic_set(&pet_last_touch, k_uptime_get_32());
}

INPUT_CALLBACK_DEFINE(NULL, pet_touch_listener, NULL);

static void status_update_cb(struct status_state state) {
    shown = state;
    memset(canvas + PALETTE_BYTES, 0, ROW_BYTES * PANEL_H);

    draw_output(&state);
    draw_battery(&icon_left, LEFT_Y, state.left, state.usb_powered);
    draw_battery(&icon_right, RIGHT_Y, state.right, false);
    draw_pet();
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
    zmk_keymap_layer_id_t layer_id = zmk_keymap_layer_index_to_id(layer);
    struct status_state state = {
        .output = get_output(),
        .profile = zmk_ble_active_profile_index(),
        .left = zmk_battery_state_of_charge(),
        .usb_powered = zmk_usb_is_powered(),
        .layer_index = layer,
        .layer_id = layer_id,
        .layer_name = zmk_keymap_layer_name(layer_id),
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
    lv_timer_create(pet_timer_cb, PET_STEP_MS, NULL);

    return screen;
}
