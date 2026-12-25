/*
 * Keyloom: messages between bt_keys.c (on the central half) and led_overlay.c (on every half).
 * One message is the two 32-bit parameters of a ZMK behavior, which is what the split link carries.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdint.h>

/* top 4 bits of param1 */
#define KL_MODE_NONE 0 /* nothing painted: the normal lighting shows */
#define KL_MODE_KEYS 1 /* up to KL_KEYS LEDs painted over the normal lighting */
#define KL_MODE_FIND 2 /* LED setup: everything dark except the LED in param2 */

#define KL_KEYS 5
#define KL_NO_LED 0xFF

enum kl_led_state { KL_OFF = 0, KL_CONNECTED = 1, KL_ACTIVE = 2 };

/* A half forgets what it was told after this long, so a lost "stop" can't leave LEDs painted; the
 * central half repeats itself every KL_REPEAT_MS while something is shown. */
#define KL_EXPIRE_MS 3500
#define KL_REPEAT_MS 1000

struct kl_msg {
    uint32_t p1; /* mode << 28 | states (2 bits each) << 8 | LED of entry 4 */
    uint32_t p2; /* LEDs of entries 0-3, one byte each; in KL_MODE_FIND: the LED to light */
};

static inline uint8_t kl_mode(struct kl_msg m) { return m.p1 >> 28; }

static inline struct kl_msg kl_keys_empty(void) {
    return (struct kl_msg){.p1 = ((uint32_t)KL_MODE_KEYS << 28) | KL_NO_LED, .p2 = 0xFFFFFFFF};
}

static inline void kl_keys_set(struct kl_msg *m, int i, uint8_t led, enum kl_led_state state) {
    m->p1 = (m->p1 & ~(3u << (8 + 2 * i))) | ((uint32_t)state << (8 + 2 * i));
    if (i == 4) {
        m->p1 = (m->p1 & ~0xFFu) | led;
    } else {
        m->p2 = (m->p2 & ~(0xFFu << (8 * i))) | ((uint32_t)led << (8 * i));
    }
}

static inline uint8_t kl_keys_led(struct kl_msg m, int i) {
    return i == 4 ? (m.p1 & 0xFF) : ((m.p2 >> (8 * i)) & 0xFF);
}

static inline enum kl_led_state kl_keys_state(struct kl_msg m, int i) {
    return (enum kl_led_state)((m.p1 >> (8 + 2 * i)) & 3);
}

/* Paint this half's LEDs (led_overlay.c). */
void kl_overlay_set(struct kl_msg m);
