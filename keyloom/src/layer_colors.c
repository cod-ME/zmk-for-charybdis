/*
 * Keyloom layer colours for ZMK: the RGB underglow follows the active layer.
 * Written by Keyloom. The colours are set in your keymap (the keyloom_layer_colors node), so this
 * file doesn't change when they do.
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT zmk_keyloom_layer_colors

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#if IS_ENABLED(CONFIG_BT)
#include <zephyr/bluetooth/conn.h>
#endif

#include <dt-bindings/zmk/rgb.h>
#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/rgb_underglow.h>

LOG_MODULE_REGISTER(keyloom_layer_colors, CONFIG_ZMK_LOG_LEVEL);

/* Sending a behavior to the other halves. zmk_behavior_invoke_binding() only does this itself in newer
 * ZMK; in v0.3 only real key presses are forwarded, so send it explicitly as well (the commands are
 * absolute, so getting one twice does no harm). */
#if IS_ENABLED(CONFIG_ZMK_SPLIT) && IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#if __has_include(<zmk/split/central.h>)
#include <zmk/split/central.h>
#define KLC_SPLIT_INVOKE zmk_split_central_invoke_behavior
#elif __has_include(<zmk/split/bluetooth/central.h>)
#include <zmk/split/bluetooth/central.h>
#define KLC_SPLIT_INVOKE zmk_split_bt_invoke_behavior
#endif
#endif
#ifdef CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS
#define KLC_PERIPHERALS CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS
#else
#define KLC_PERIPHERALS 1
#endif

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define KLC_NODE DT_INST(0, DT_DRV_COMPAT)

#ifndef RGB_EFS_CMD
#define RGB_EFS_CMD 13 /* "select effect" (dt-bindings/zmk/rgb.h); older ZMK has no such command */
#endif

struct klc_entry {
    uint8_t layer;
    uint16_t hue;   /* 0-359 */
    uint8_t sat;    /* 0-100 */
    uint8_t brt;    /* 0-100 */
    uint8_t effect; /* 0: leave the effect alone; otherwise ZMK's effect number + 1 */
};

#define KLC_ENTRY(child)                                                                           \
    {                                                                                              \
        .layer = DT_PROP(child, layer),                                                            \
        .hue = DT_PROP_BY_IDX(child, color, 0),                                                    \
        .sat = DT_PROP_BY_IDX(child, color, 1),                                                    \
        .brt = DT_PROP_BY_IDX(child, color, 2),                                                    \
        .effect = DT_PROP_OR(child, effect, 0),                                                    \
    },

static const struct klc_entry klc_entries[] = {DT_FOREACH_CHILD(KLC_NODE, KLC_ENTRY)};

/* what the user had before a coloured layer took over */
static struct {
    bool saved;
    bool effect_changed;
    struct zmk_led_hsb color;
    int effect;
} klc_user;

static const struct klc_entry *klc_shown;

static void klc_send(uint32_t cmd, uint32_t value) {
    /* run &rgb_ug on this half, then send it to the other half(s) of a split keyboard */
    struct zmk_behavior_binding binding = {
        .behavior_dev = DEVICE_DT_NAME(DT_PHANDLE(KLC_NODE, underglow)),
        .param1 = cmd,
        .param2 = value,
    };
    struct zmk_behavior_binding_event event = {
        .layer = 0,
        .position = INT32_MAX,
        .timestamp = k_uptime_get(),
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
    };
    int err = zmk_behavior_invoke_binding(&binding, event, true);
    if (err < 0) {
        LOG_WRN("underglow command %u failed (%d)", cmd, err);
    }
    zmk_behavior_invoke_binding(&binding, event, false);
#ifdef KLC_SPLIT_INVOKE
    /* only the press: a release does nothing for &rgb_ug, and ZMK queues just a few messages for
     * the other half, dropping the oldest when it's full */
    for (int i = 0; i < KLC_PERIPHERALS; i++) {
        KLC_SPLIT_INVOKE(i, &binding, event, true);
    }
#endif
}

static uint32_t klc_hsb(uint16_t h, uint8_t s, uint8_t b) {
    return ((uint32_t)h << 16) | ((uint32_t)s << 8) | (uint32_t)b;
}

static const struct klc_entry *klc_pick(void) {
    uint8_t top = zmk_keymap_highest_layer_active();
    const struct klc_entry *best = NULL;
    for (size_t i = 0; i < ARRAY_SIZE(klc_entries); i++) {
        const struct klc_entry *e = &klc_entries[i];
        if (e->layer == top) {
            return e;
        }
        if (zmk_keymap_layer_active(e->layer) && (best == NULL || e->layer > best->layer)) {
            best = e;
        }
    }
    return best;
}

static void klc_apply(bool force) {
    const struct klc_entry *e = klc_pick();
    if (e == klc_shown && !force) {
        return;
    }
    if (e != NULL) {
        if (!klc_user.saved) {
            klc_user.color = zmk_rgb_underglow_calc_hue(0);
            klc_user.effect = zmk_rgb_underglow_calc_effect(0);
            klc_user.saved = true;
            klc_user.effect_changed = false;
        }
        /* always send the effect with the colour: the other half may have missed an earlier one
         * (e.g. while it was still connecting), and on it a colour alone does nothing visible under
         * spectrum or swirl */
        if (e->effect > 0) {
            klc_send(RGB_EFS_CMD, e->effect - 1);
            klc_user.effect_changed = true;
        }
        klc_send(RGB_COLOR_HSB_CMD, klc_hsb(e->hue, e->sat, e->brt));
    } else if (klc_user.saved) {
        if (klc_user.effect_changed) {
            klc_send(RGB_EFS_CMD, (uint32_t)klc_user.effect);
        }
        klc_send(RGB_COLOR_HSB_CMD, klc_hsb(klc_user.color.h, klc_user.color.s, klc_user.color.b));
        klc_user.saved = false;
    }
    klc_shown = e;
}

static void klc_change_cb(struct k_work *work) { klc_apply(false); }
static K_WORK_DEFINE(klc_change, klc_change_cb);

/* Send the current colour and effect again a few times after start-up and after each Bluetooth
 * connection: ZMK drops what it sends to a half until that half's connection is fully set up, and a
 * half that wakes from sleep comes back with its own saved effect. */
static const uint8_t klc_resync_after_s[] = {3, 5, 7};
static int klc_resyncs = ARRAY_SIZE(klc_resync_after_s);
static void klc_resync_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(klc_resync, klc_resync_cb);
static void klc_resync_cb(struct k_work *work) {
    klc_apply(true);
    if (++klc_resyncs < (int)ARRAY_SIZE(klc_resync_after_s)) {
        k_work_schedule(&klc_resync, K_SECONDS(klc_resync_after_s[klc_resyncs]));
    }
}

static void klc_resync_soon(void) {
    klc_resyncs = 0;
    k_work_reschedule(&klc_resync, K_SECONDS(klc_resync_after_s[0]));
}

#if IS_ENABLED(CONFIG_BT)
static void klc_connected(struct bt_conn *conn, uint8_t err) {
    if (!err) {
        klc_resync_soon();
    }
}

BT_CONN_CB_DEFINE(klc_conn_callbacks) = {
    .connected = klc_connected,
};
#endif

static int klc_listener(const zmk_event_t *eh) {
    if (as_zmk_layer_state_changed(eh) != NULL) {
        k_work_submit(&klc_change);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(keyloom_layer_colors, klc_listener);
ZMK_SUBSCRIPTION(keyloom_layer_colors, zmk_layer_state_changed);

static int klc_init(void) {
    klc_resync_soon();
    return 0;
}

SYS_INIT(klc_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif /* DT_HAS_COMPAT_STATUS_OKAY */
