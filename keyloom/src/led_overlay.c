/*
 * Keyloom LED overlay for ZMK: an LED strip driver that sits between ZMK's underglow and the real
 * strip (the `strip` property) and can paint single LEDs over whatever ZMK draws. Runs on every half.
 * Written by Keyloom.
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT zmk_keyloom_led_overlay

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zmk/rgb_underglow.h>

#include "keyloom_leds.h"

LOG_MODULE_REGISTER(keyloom_led_overlay, CONFIG_ZMK_LOG_LEVEL);

#define KLO_NODE DT_DRV_INST(0)
#define KLO_STRIP DT_PHANDLE(KLO_NODE, strip)
#define KLO_STRIP_LEN DT_PROP(KLO_STRIP, chain_length)

static const struct device *const klo_strip = DEVICE_DT_GET(KLO_STRIP);

static struct k_spinlock klo_lock;
static struct kl_msg klo_msg;
static int64_t klo_until;

void kl_overlay_set(struct kl_msg m) {
    k_spinlock_key_t key = k_spin_lock(&klo_lock);
    klo_msg = m;
    klo_until = k_uptime_get() + KL_EXPIRE_MS;
    k_spin_unlock(&klo_lock, key);
}

/* hue 0-359, saturation and brightness 0-100, within ZMK's brightness limit */
static struct led_rgb klo_rgb(uint32_t h, uint32_t s, uint32_t b) {
    uint32_t v = b * CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX * 255 / 10000;
    uint32_t f = h % 60;
    uint8_t p = v * (100 - s) / 100;
    uint8_t q = v * (6000 - f * s) / 6000;
    uint8_t t = v * (6000 - (60 - f) * s) / 6000;
    switch (h / 60 % 6) {
    case 0:
        return (struct led_rgb){.r = v, .g = t, .b = p};
    case 1:
        return (struct led_rgb){.r = q, .g = v, .b = p};
    case 2:
        return (struct led_rgb){.r = p, .g = v, .b = t};
    case 3:
        return (struct led_rgb){.r = p, .g = q, .b = v};
    case 4:
        return (struct led_rgb){.r = t, .g = p, .b = v};
    default:
        return (struct led_rgb){.r = v, .g = p, .b = q};
    }
}

#define KLO_COLOR(prop)                                                                            \
    klo_rgb(DT_PROP_BY_IDX(KLO_NODE, prop, 0), DT_PROP_BY_IDX(KLO_NODE, prop, 1),                  \
            DT_PROP_BY_IDX(KLO_NODE, prop, 2))

static void klo_paint(struct led_rgb *pixels, size_t n) {
    k_spinlock_key_t key = k_spin_lock(&klo_lock);
    struct kl_msg m = klo_msg;
    bool live = k_uptime_get() < klo_until;
    k_spin_unlock(&klo_lock, key);

    bool on = false;
    if (!live || zmk_rgb_underglow_get_state(&on) < 0 || !on) {
        return; /* nothing to paint, or the lights are switched off */
    }
    switch (kl_mode(m)) {
    case KL_MODE_KEYS:
        for (int i = 0; i < KL_KEYS; i++) {
            uint8_t led = kl_keys_led(m, i);
            if (led >= n) {
                continue;
            }
            switch (kl_keys_state(m, i)) {
            case KL_ACTIVE:
                pixels[led] = KLO_COLOR(active_color);
                break;
            case KL_CONNECTED:
                pixels[led] = KLO_COLOR(connected_color);
                break;
            default:
                pixels[led] = (struct led_rgb){0};
                break;
            }
        }
        break;
    case KL_MODE_FIND:
        for (size_t i = 0; i < n; i++) {
            pixels[i] = i == m.p2 ? klo_rgb(0, 0, 60) : (struct led_rgb){0};
        }
        break;
    default:
        break;
    }
}

static int klo_update_rgb(const struct device *dev, struct led_rgb *pixels, size_t num_pixels) {
    /* the halves can have different numbers of LEDs; this node's chain-length is the larger one */
    size_t n = MIN(num_pixels, KLO_STRIP_LEN);
    klo_paint(pixels, n);
    return led_strip_update_rgb(klo_strip, pixels, n);
}

static int klo_update_channels(const struct device *dev, uint8_t *channels, size_t num_channels) {
    return led_strip_update_channels(klo_strip, channels, num_channels);
}

static const struct led_strip_driver_api klo_api = {
    .update_rgb = klo_update_rgb,
    .update_channels = klo_update_channels,
};

static int klo_init(const struct device *dev) {
    if (!device_is_ready(klo_strip)) {
        LOG_ERR("LED strip %s is not ready", klo_strip->name);
        return -ENODEV;
    }
    return 0;
}

DEVICE_DT_INST_DEFINE(0, klo_init, NULL, NULL, NULL, POST_KERNEL,
                      CONFIG_KEYLOOM_LED_OVERLAY_INIT_PRIORITY, &klo_api);
