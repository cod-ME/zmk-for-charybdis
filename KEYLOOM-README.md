# Keyloom update for XI-MK1_2

Written by Keyloom on 2026-12-25 09:49. Copy these files into your zmk-config
repository (keeping the folders), commit and push. GitHub Actions builds new firmware; download
it from the Actions tab and flash it.

* `config/charybdis.keymap`: your keymap with the changes from Keyloom.
* `keyloom/`: Keyloom's layer-colour module (C code, Kconfig, devicetree binding).
* `zephyr/module.yml`: tells the build to include it. If your repository already had this file,
  Keyloom added its lines to yours.

## Layer colours

The colours are in the keymap (`keyloom_layer_colors`). The module turns itself on when that node
is there; RGB underglow must be enabled (`CONFIG_ZMK_RGB_UNDERGLOW=y`, which your firmware already
has if `&rgb_ug` keys work). It needs ZMK v0.3 or newer and the build workflow from the same
version (`.github/workflows/build.yml` calling `zmkfirmware/zmk/.github/workflows/build-user-config.yml`).
Flash both halves: the colour code runs on the half you plug in, the other half follows it.

While a coloured layer is on, the lights switch to that colour (and effect, if you chose one).
When you go back to a layer without a colour, your own colour and effect come back.

## After flashing

ZMK Studio keeps the keymap you saved through it. To get the keymap from this build, open ZMK
Studio and choose **Restore Stock Settings** once (or in Keyloom: nothing to do if the keys
already match).

## Check

* Updated your keymap: 0 key(s) rewritten, the rest kept as you wrote it.
* Your zephyr/module.yml already builds its own code, so Keyloom didn't change it. Add `add_subdirectory(keyloom)` to the CMakeLists.txt it names and `rsource "keyloom/Kconfig"` to its Kconfig.
