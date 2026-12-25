# Keyloom update for XI-MK1_2

Written by Keyloom on 2026-12-25 10:31. Copy these files into your zmk-config
repository (keeping the folders), then commit and push **including the new files**:

    git add -A
    git commit -m "Keyloom update"
    git push

(`git commit -a` on its own skips files that are new to the repository, and the build then fails
with "lacks binding".) GitHub Actions builds new firmware; download it from the Actions tab and
flash it.

* `config/charybdis.keymap`: your keymap with the changes from Keyloom.
* `keyloom/`: Keyloom's lighting module (C code, Kconfig, devicetree bindings).
* `zephyr/module.yml`: tells the build to include it. If your repository already had this file,
  Keyloom added its lines to yours.

Each part of the module turns itself on when its node is in the keymap. RGB underglow must be
enabled (`CONFIG_ZMK_RGB_UNDERGLOW=y`, which your firmware already has if `&rgb_ug` keys work).
It needs ZMK v0.3 or newer and the build workflow from the same version
(`.github/workflows/build.yml` calling `zmkfirmware/zmk/.github/workflows/build-user-config.yml`).
**Flash both halves.**

## Bluetooth keys

On a layer with `&bt BT_SEL` keys, those keys show their slot: one colour for the selected slot,
another for other connected slots, dark when nothing is connected. The colours are in the keymap
(`kl_strip`, `active-color` and `connected-color`).

Do the LED setup once after flashing (the lights must be on):

1. Press the LED setup key (layer Fn/NAV, key 40). Everything goes dark except one LED.
2. Press the key that's lit. The next LED lights up; keep going.
3. It stops by itself once it has found every Bluetooth key, and the keyboard remembers it.

If no key is lit, press any key on the other half (or wait 10 seconds) to go on. If you stop
pressing keys, it gives up after 30 seconds and changes nothing. The keys you press during the
setup aren't typed. Press the setup key again to redo it.

## Layer colours

The colours are in the keymap (`keyloom_layer_colors`).

While a coloured layer is on, the lights switch to that colour (and effect, if you chose one).
When you go back to a layer without a colour, your own colour and effect come back.

## After flashing

ZMK Studio keeps the keymap you saved through it. To get the keymap from this build, open ZMK
Studio and choose **Restore Stock Settings** once (or in Keyloom: nothing to do if the keys
already match).

## Check

* Updated your keymap: 1 key(s) rewritten, the rest kept as you wrote it.
