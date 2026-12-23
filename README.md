# Corne TP - ZMK Firmware Config

Custom ZMK firmware for a Corne 42-key split keyboard with trackpad.

## Hardware

- **Keyboard**: Corne 4.1 (42 keys, 3x6 + 3 thumb keys per side)
- **Controller**: nice!nano (nRF52840)
- **Connectivity**: Bluetooth
- **Left half**: OLED display (SSD1306, 128x32, I2C)
- **Right half**: Trackpad Azoteq ProxSense TPS43 (IQS5xx, I2C)

The OLED is read upright, as 32x128. It shows, from top to bottom:

- **Output icon**: USB or Bluetooth. A small x next to the Bluetooth icon means the paired device is not connected, waves around it mean that the profile has nothing paired yet, and a lone x means there is no output.
- **Battery** of both halves (`<` left, `>` right). `--` means there is no reading, for example when the right half is disconnected. The bolt appears while the left half has USB power. The percentage follows the discharge curve of a LiPo cell (`drivers/sensor/lipo_curve.h`), not the straight line that ZMK uses.
- **Pet**: a mochi that reacts to the keyboard. It smiles while you type and dances if you keep going, takes out a calculator on the numbers layer (the number is made up, it never shows what you type), puts on a nightcap and falls asleep after 30 seconds without keys or trackpad, and looks tired when either half has 20% battery or less. The times and limits are the `PET_*` values in `status_screen.c`.
- **Dots**: the five Bluetooth profiles. The ring is the active one.
- **Layer**: name of the active layer. Only the first 5 letters fit.

## Keymap Layout

Check [Keymap documentation](./config/KEYMAP.md) for detailed info.

![Keymap](./assets/imgs/corne_tp.svg)

## Build

The firmware is built automatically via GitHub Actions on push. Download the `.uf2` artifacts from the [Actions tab](../../actions).

The `.uf2` files will be generated in `./firmware/`.

### Flashing

1. Connect a half via USB
2. Double-click the nice!nano reset button to enter bootloader (appears as USB drive)
3. Drag the corresponding `.uf2` file to the drive

Flash order for pairing: right half first, then left half.

### Settings Reset

Flash `settings_reset.uf2` to clear Bluetooth pairings and stored config. Re-flash the normal firmware afterwards.
