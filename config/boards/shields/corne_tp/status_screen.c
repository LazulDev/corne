/*
 * SPDX-License-Identifier: MIT
 *
 * OLED status screen for the left half: output, active layer and the battery percentage of both
 * halves ("<" is the left one, ">" is the right one).
 */

#include <stdio.h>

#include <zephyr/kernel.h>
#include <lvgl.h>

#include <zmk/battery.h>
#include <zmk/display.h>
#include <zmk/display/status_screen.h>
#include <zmk/display/widgets/layer_status.h>
#include <zmk/display/widgets/output_status.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/split/central.h>
#include <zmk/usb.h>

struct batteries_state {
    uint8_t left;
    uint8_t right;
    bool usb_powered;
};

static struct zmk_widget_output_status output_widget;
static struct zmk_widget_layer_status layer_widget;
static lv_obj_t *left_label;
static lv_obj_t *right_label;

static void set_battery_text(lv_obj_t *label, const char *prefix, uint8_t level) {
    char text[16];

    // ZMK reports 0 until the first reading arrives and while the right half is disconnected.
    if (level == 0) {
        snprintf(text, sizeof(text), "%s --", prefix);
    } else {
        snprintf(text, sizeof(text), "%s %u%%", prefix, level);
    }

    lv_label_set_text(label, text);
}

static void batteries_update_cb(struct batteries_state state) {
    const char *left_prefix =
        state.usb_powered ? LV_SYMBOL_CHARGE " " LV_SYMBOL_LEFT : LV_SYMBOL_LEFT;

    set_battery_text(left_label, left_prefix, state.left);
    set_battery_text(right_label, LV_SYMBOL_RIGHT, state.right);
}

static struct batteries_state batteries_get_state(const zmk_event_t *eh) {
    struct batteries_state state = {
        .left = zmk_battery_state_of_charge(),
        .usb_powered = zmk_usb_is_powered(),
    };

    zmk_split_central_get_peripheral_battery_level(0, &state.right);

    return state;
}

ZMK_DISPLAY_WIDGET_LISTENER(corne_tp_batteries, struct batteries_state, batteries_update_cb,
                            batteries_get_state)
ZMK_SUBSCRIPTION(corne_tp_batteries, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(corne_tp_batteries, zmk_peripheral_battery_state_changed);
ZMK_SUBSCRIPTION(corne_tp_batteries, zmk_usb_conn_state_changed);

static lv_obj_t *create_battery_label(lv_obj_t *screen, lv_align_t align) {
    lv_obj_t *label = lv_label_create(screen);

    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(label, align, 0, 0);

    return label;
}

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);

    zmk_widget_output_status_init(&output_widget, screen);
    lv_obj_align(zmk_widget_output_status_obj(&output_widget), LV_ALIGN_TOP_LEFT, 0, 0);

    zmk_widget_layer_status_init(&layer_widget, screen);
    lv_obj_t *layer = zmk_widget_layer_status_obj(&layer_widget);
    lv_obj_set_style_text_font(layer, lv_theme_get_font_small(screen), LV_PART_MAIN);
    lv_obj_align(layer, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    left_label = create_battery_label(screen, LV_ALIGN_TOP_RIGHT);
    right_label = create_battery_label(screen, LV_ALIGN_BOTTOM_RIGHT);
    corne_tp_batteries_init();

    return screen;
}
