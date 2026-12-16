# WLED Matrix Clock usermod

A [WLED](https://github.com/wled/WLED) usermod for 64x64 HUB75 panels. It adds a 2D effect called **Matrix Clock**: green digital rain with a big HH:MM clock in the middle, plus optional light-sensor auto-brightness.

Developed and tested on WLED 17.0.0-dev with a 64x64 HUB75 panel and an ESP32 WROOM-32 (32-pin) kit, using the `esp32dev_hub75` build environment.

## Features

- **Matrix rain** with independent drops: random speed per drop, random trail length, and a mix of widths (one 3 px wide, a handful 2 px wide, the rest 1 px).
- **Digital clock** (HH:MM, blinking colon) drawn on top. The rain dims behind the digits so they stay readable. 12/24 hour follows WLED's AM/PM setting.
- **Smooth animation:** drops never skip rows. Raise WLED's target FPS (Settings -> LED Preferences) to make the rain faster.
- **Auto-brightness from an LDR** (optional), smoothed so it doesn't flicker, with a live raw reading in the Info panel for calibration.
- Effect sliders: **Speed**, **Trail length**, **Rain dim behind clock**, **Clock Y** and **Clock X** (move the clock around the panel; the defaults centre it). The rain and the clock both take their colours from the selected palette (palette "Default" uses colour 1).

## Install

1. Clone WLED (0.15 or newer, with HUB75 support).
2. Copy this folder to `WLED/usermods/matrix_clock/` (it needs `usermod_matrix_clock.cpp` and `library.json`).
3. Copy `platformio_override.ini` to the WLED repo root, or add its environment to your own. If your WLED checkout names the HUB75 environment differently, change the `extends` line (`grep -n hub75 platformio.ini`).
4. Build and flash:
   ```
   pio run -e hub75_clock -t upload
   ```
   (`pio run`, not `pio test`.)

## Set it up

1. **Settings -> LED Preferences:** HUB75, set the panel size and GPIO pins for your board.
2. **Settings -> 2D Configuration:** enable the matrix, 64x64.
3. **Settings -> Time & Macros:** enable NTP and set your time zone. The clock shows 00:00 until the time syncs.
4. On the **Colors** tab pick the **Matrix Clock** effect. Set colour 1 to green; with the Default palette both the rain and the clock use it.
5. Save it as a preset and set it as the boot preset so it comes back after a power cut.

If the image is rotated or mirrored, use the segment's **Transpose**, **Mirror** and **Reverse** options.

## Auto-brightness (optional)

Settings -> Usermods -> **MatrixClock**:

| Setting | Meaning |
| --- | --- |
| autoBrightness | Turn the LDR control on or off. While on, it overrides WLED's brightness slider. |
| ldrPin | GPIO of the light sensor. Use an ADC1 pin (GPIO 32-39) so it works with WiFi on. Default 35. |
| invert | Tick if the reading goes down in bright light. |
| minBri / maxBri | Brightness range, 0-255. |
| darkRaw / lightRaw | Raw ADC readings (0-4095) that mean "dark" and "bright". |

To calibrate, watch the **LDR raw** line in the Info panel with the sensor covered, then lit, and set `darkRaw` and `lightRaw` to those values. If the panel is switched off, auto-brightness leaves it off.

## Button

No code needed. Under **Settings -> LED Preferences** set the button GPIO and type **Pushbutton**, then choose short, long and double press actions under **Time & Macros**.

The example board used here has its button on GPIO 32 and its LDR on GPIO 35. Other kits differ, so check yours.

## Tuning the look

These are constants near the top of `usermod_matrix_clock.cpp`:

- `MC_STREAMS`: how many drops exist at once (default 48).
- `MC_WIDE3` / `MC_WIDE2`: how many drops are 3 px and 2 px wide. Everything else is 1 px.
- `m->spd = random(3, 17)` in `mcResetStream`: per-drop speed range, where 16 is one row per frame.

## Credits

Written with help from Claude (Anthropic).

## Licence

Add a `LICENSE` file before publishing. Because a usermod is built into WLED firmware, choose a licence compatible with WLED's own (see the WLED repository's `LICENSE`).
