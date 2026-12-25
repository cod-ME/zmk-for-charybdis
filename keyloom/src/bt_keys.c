/*
 * Keyloom Bluetooth keys for ZMK: while a layer with &bt BT_SEL keys is on top, each of those keys
 * shows its slot. The selected slot's key has one colour, other connected slots another, and slots
 * with nothing connected are dark. Every other key, and every other layer, keeps its normal colour.
 * Written by Keyloom.
 *
 * The central half (the one that talks to your devices) works out what to show and tells each half
 * which of its LEDs to paint; led_overlay.c does the painting.
 *
 * Firmware can't know which LED sits under which key, so there's a one-time LED setup, started with
 * the &kl_led key: one LED lights up at a time and you press the key above it. It stops once every
 * BT_SEL key has been found, and the result is saved on the central half.
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT zmk_behavior_keyloom_leds

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

#include <drivers/behavior.h>
#include <zmk/behavior.h>

#include "keyloom_leds.h"

LOG_MODULE_REGISTER(keyloom_bt_keys, CONFIG_ZMK_LOG_LEVEL);

#define KLB_NODE DT_DRV_INST(0)
#define KLB_CENTRAL (!IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))

#if KLB_CENTRAL

#include <dt-bindings/zmk/bt.h>
#include <zmk/ble.h>
#include <zmk/event_manager.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>

#if IS_ENABLED(CONFIG_ZMK_SPLIT)
#include <zmk/split/central.h>
#define KLB_OTHERS ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT
#else
#define KLB_OTHERS 0
#endif

/* halves: 0..KLB_OTHERS-1 are the peripherals (as ZMK numbers them), KLB_OTHERS is this one */
#define KLB_HALVES (KLB_OTHERS + 1)
#define KLB_HERE KLB_OTHERS

/* LEDs to try: the overlay node's chain-length is the longest strip of any half */
#define KLB_OVERLAY DT_INST(0, zmk_keyloom_led_overlay)
#define KLB_LEDS_HERE DT_PROP(DT_PHANDLE(KLB_OVERLAY, strip), chain_length)
#define KLB_LEDS_OTHER DT_PROP(KLB_OVERLAY, chain_length)
BUILD_ASSERT(KLB_LEDS_OTHER < KL_NO_LED, "Keyloom's Bluetooth keys support up to 254 LEDs per half");

#define KLB_POLL_MS 250      /* how often connections are checked while the keys are shown */
#define KLB_FIND_WAIT_MS 10000 /* LED setup: go to the next LED if nothing is pressed ... */
#define KLB_FIND_MISSES 3    /* ... and give up after this many in a row */

struct klb_place {
    uint8_t half;
    uint8_t led; /* KL_NO_LED: not known */
};

static struct klb_place klb_map[ZMK_KEYMAP_LEN]; /* key position -> LED */

static struct {
    bool on;
    uint8_t half;
    uint8_t led;
    uint8_t misses;
    int64_t next;
    struct klb_place map[ZMK_KEYMAP_LEN];
} klb_find;

/* keys whose press the LED setup used, so their release is used up too */
static ATOMIC_DEFINE(klb_swallowed, ZMK_KEYMAP_LEN);

static struct kl_msg klb_last[KLB_HALVES];
static int64_t klb_last_at[KLB_HALVES];

static void klb_work_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(klb_work, klb_work_cb);

static void klb_send(int half, struct kl_msg m) {
    klb_last[half] = m;
    klb_last_at[half] = k_uptime_get();
    if (half == KLB_HERE) {
        kl_overlay_set(m);
        return;
    }
#if KLB_OTHERS > 0
    struct zmk_behavior_binding binding = {
        .behavior_dev = DEVICE_DT_NAME(KLB_NODE),
        .param1 = m.p1,
        .param2 = m.p2,
    };
    struct zmk_behavior_binding_event event = {
        .position = INT32_MAX,
        .timestamp = k_uptime_get(),
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
    };
    zmk_split_central_invoke_behavior(half, &binding, event, true);
#endif
}

/* send if it's news, or if the half would otherwise forget it; "nothing" is only sent once */
static void klb_show(int half, struct kl_msg m) {
    bool same = m.p1 == klb_last[half].p1 && m.p2 == klb_last[half].p2;
    if (same && (kl_mode(m) == KL_MODE_NONE || k_uptime_get() - klb_last_at[half] < KL_REPEAT_MS)) {
        return;
    }
    klb_send(half, m);
}

/* the Bluetooth slot a key selects on this layer, or -1 */
static int klb_slot(zmk_keymap_layer_id_t layer, int pos) {
    const struct zmk_behavior_binding *b = zmk_keymap_get_layer_binding_at_idx(layer, pos);
    if (b == NULL || b->behavior_dev == NULL || b->param1 != BT_SEL_CMD ||
        b->param2 >= ZMK_BLE_PROFILE_COUNT ||
        strcmp(b->behavior_dev, DEVICE_DT_NAME(DT_PHANDLE(KLB_NODE, bt))) != 0) {
        return -1;
    }
    return b->param2;
}

static enum kl_led_state klb_slot_state(int slot) {
    if (!zmk_ble_profile_is_connected(slot)) {
        return KL_OFF;
    }
    return slot == zmk_ble_active_profile_index() ? KL_ACTIVE : KL_CONNECTED;
}

static bool klb_status(void) {
    zmk_keymap_layer_id_t layer = zmk_keymap_layer_index_to_id(zmk_keymap_highest_layer_active());
    struct kl_msg msg[KLB_HALVES];
    uint8_t used[KLB_HALVES] = {0};
    bool shown = false;

    for (int h = 0; h < KLB_HALVES; h++) {
        msg[h] = kl_keys_empty();
    }
    for (int pos = 0; pos < ZMK_KEYMAP_LEN; pos++) {
        struct klb_place at = klb_map[pos];
        if (at.led == KL_NO_LED || at.half >= KLB_HALVES || used[at.half] >= KL_KEYS) {
            continue;
        }
        int slot = klb_slot(layer, pos);
        if (slot >= 0) {
            kl_keys_set(&msg[at.half], used[at.half]++, at.led, klb_slot_state(slot));
        }
    }
    for (int h = 0; h < KLB_HALVES; h++) {
        klb_show(h, used[h] ? msg[h] : (struct kl_msg){0});
        shown = shown || used[h];
    }
    return shown;
}

/* ---- LED setup ---- */

static void klb_find_show(void) {
    for (int h = 0; h < KLB_HALVES; h++) {
        klb_show(h, (struct kl_msg){.p1 = (uint32_t)KL_MODE_FIND << 28,
                                    .p2 = h == klb_find.half ? klb_find.led : KL_NO_LED});
    }
}

static void klb_find_end(bool save) {
    klb_find.on = false;
    if (save) {
        memcpy(klb_map, klb_find.map, sizeof(klb_map));
#if IS_ENABLED(CONFIG_SETTINGS)
        int err = settings_save_one("keyloom/leds/map", klb_map, sizeof(klb_map));
        if (err) {
            LOG_ERR("Couldn't save the LED setup (%d)", err);
        }
#endif
    }
    k_work_reschedule(&klb_work, K_NO_WAIT);
}

/* true once every BT_SEL key on every layer has its LED */
static bool klb_find_complete(void) {
    int found = 0;
    for (int layer = 0; layer < ZMK_KEYMAP_LAYERS_LEN; layer++) {
        for (int pos = 0; pos < ZMK_KEYMAP_LEN; pos++) {
            if (klb_slot(layer, pos) < 0) {
                continue;
            }
            if (klb_find.map[pos].led == KL_NO_LED) {
                return false;
            }
            found++;
        }
    }
    return found > 0;
}

static void klb_find_next(void) {
    klb_find.led++;
    klb_find.next = k_uptime_get() + KLB_FIND_WAIT_MS;
    if (klb_find.led >= (klb_find.half == KLB_HERE ? KLB_LEDS_HERE : KLB_LEDS_OTHER)) {
        klb_find.led = 0;
        if (++klb_find.half >= KLB_HALVES) {
            klb_find_end(true); /* tried them all: keep what was found */
            return;
        }
    }
    k_work_reschedule(&klb_work, K_NO_WAIT);
}

static void klb_find_start(void) {
    if (klb_find.on) {
        return;
    }
    memset(klb_find.map, 0xFF, sizeof(klb_find.map));
    klb_find.half = 0;
    klb_find.led = 0;
    klb_find.misses = 0;
    klb_find.next = k_uptime_get() + KLB_FIND_WAIT_MS;
    klb_find.on = true;
    k_work_reschedule(&klb_work, K_NO_WAIT);
}

static void klb_find_pressed(uint8_t source, uint32_t pos) {
    uint8_t half = source == ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL ? KLB_HERE : source;
    klb_find.misses = 0;
    if (half == klb_find.half) {
        klb_find.map[pos] = (struct klb_place){.half = half, .led = klb_find.led};
        if (klb_find_complete()) {
            klb_find_end(true);
            return;
        }
    } /* a key on a half that isn't lit: there's no key above this LED, go on to the next */
    klb_find_next();
}

/* everything below runs on the system work queue, like ZMK's own key handling, so nothing here
 * can interrupt anything else here */
static void klb_work_cb(struct k_work *work) {
    if (klb_find.on && k_uptime_get() >= klb_find.next) {
        if (++klb_find.misses >= KLB_FIND_MISSES) {
            klb_find_end(false); /* nobody's pressing anything: leave the old setup alone */
            return;
        }
        klb_find_next();
        return;
    }
    if (klb_find.on) {
        klb_find_show();
        k_work_reschedule(&klb_work, K_MSEC(KLB_POLL_MS));
    } else if (klb_status()) {
        k_work_reschedule(&klb_work, K_MSEC(KLB_POLL_MS));
    }
}

static int klb_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *key = as_zmk_position_state_changed(eh);
    if (key == NULL) { /* a layer or Bluetooth slot change */
        k_work_reschedule(&klb_work, K_NO_WAIT);
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (key->position >= ZMK_KEYMAP_LEN) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (key->state && klb_find.on) {
        atomic_set_bit(klb_swallowed, key->position);
        klb_find_pressed(key->source, key->position);
        return ZMK_EV_EVENT_HANDLED;
    }
    if (!key->state && atomic_test_and_clear_bit(klb_swallowed, key->position)) {
        return ZMK_EV_EVENT_HANDLED;
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(keyloom_bt_keys, klb_listener);
ZMK_SUBSCRIPTION(keyloom_bt_keys, zmk_position_state_changed);
ZMK_SUBSCRIPTION(keyloom_bt_keys, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(keyloom_bt_keys, zmk_ble_active_profile_changed);

#if IS_ENABLED(CONFIG_SETTINGS)
static int klb_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;
    if (!settings_name_steq(name, "map", &next) || next) {
        return -ENOENT;
    }
    if (len != sizeof(klb_map)) {
        return -EINVAL;
    }
    int rc = read_cb(cb_arg, klb_map, sizeof(klb_map));
    return MIN(rc, 0);
}

SETTINGS_STATIC_HANDLER_DEFINE(keyloom_leds, "keyloom/leds", NULL, klb_settings_set, NULL, NULL);
#endif

#endif /* KLB_CENTRAL */

/* ---- the &kl_led behavior: starts the LED setup, and carries messages to the other halves ---- */

static int klb_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
#if KLB_CENTRAL
    klb_find_start();
#else
    kl_overlay_set((struct kl_msg){.p1 = binding->param1, .p2 = binding->param2});
#endif
    return ZMK_BEHAVIOR_OPAQUE;
}

static int klb_released(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api klb_api = {
    .binding_pressed = klb_pressed,
    .binding_released = klb_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

static int klb_init(const struct device *dev) {
#if KLB_CENTRAL
    memset(klb_map, 0xFF, sizeof(klb_map)); /* before the settings are loaded */
#endif
    return 0;
}

BEHAVIOR_DT_INST_DEFINE(0, klb_init, NULL, NULL, NULL, POST_KERNEL,
                        CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &klb_api);
