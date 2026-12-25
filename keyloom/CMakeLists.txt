# Written by Keyloom
target_sources_ifdef(CONFIG_KEYLOOM_LAYER_COLORS app PRIVATE src/layer_colors.c)
target_sources_ifdef(CONFIG_KEYLOOM_LED_OVERLAY app PRIVATE src/led_overlay.c)
target_sources_ifdef(CONFIG_KEYLOOM_BT_KEYS app PRIVATE src/bt_keys.c)
