<div align="center">

<img src="LOGO.svg" alt="RecLink" width="230">

# RecLink

**Firmware that bridges a Betaflight flight controller and an action camera.**

Camera telemetry on your OSD, recording that follows your arm switch, and one
config portal — no phone app, no cloud.

![platform](https://img.shields.io/badge/target-ESP32--C3%20%2F%20S3-333)
![framework](https://img.shields.io/badge/ESP--IDF-5.x-blue)
![link](https://img.shields.io/badge/FC-MSP%20over%20UART-333)
![link](https://img.shields.io/badge/camera-BLE-5b2c9e)

**[Guides, board explorer and firmware installer → fpvitt.github.io/RecLink](https://fpvitt.github.io/RecLink/)**

</div>

---

## What it does

RecLink is an ESP32 board that sits between your flight controller (MSP over a
spare UART) and one action camera (Bluetooth LE). It is a **passenger**: it only
*reads* from the FC and *writes text to the OSD*. It never touches arming, RC,
PIDs, or navigation.

**Have a SpeedyBee F7 V3 or F405 Mini?** You need no extra board: RecLink runs on the ESP32 already
inside the flight controller. [How to do it →](https://fpvitt.github.io/RecLink/flash/fc-mod.html)

- **Camera telemetry → Betaflight OSD.** Recording state, elapsed / remaining
  time, camera battery, SD card free space (minutes *and* GB), resolution, frame
  rate, colour profile, shooting mode, Protune settings (ISO min/max, shutter, white balance,
  colour, sharpness, EV, on/off), the GoPro preset name, link status, camera model — 26 tokens
  across 4 freely editable 16-character lines, arranged by drag and drop in the portal.
- **Remote ID receiver (new in 0.3.0, off by default).** Hears other aircraft's
  Open Drone ID broadcasts — Bluetooth always, Wi-Fi only while armed — and puts
  a proximity warning on the OSD with the aircraft's number, distance, bearing
  arrow and above/below: `!RID1 240M ↗+`. One aircraft per message; alerts take
  the whole line, warnings alternate with it; only the `!` blinks. Receive-only:
  it never transmits Remote ID, keeps only each aircraft's ID, range and bearing
  (no operator data), and runs only with a GPS fix. An informational aid, **not
  collision avoidance**. Pre-release: not yet validated in flight or for
  coexistence with the camera link.
- **Recording that follows the aircraft.** Start/stop on arm, on a radio switch,
  or a combination — arm OR the switch (either one triggers it), or arm AND the
  switch (both must be true at once). Every command is verified against what the
  camera actually reports.
- **Preset switching from a 2–6 zone radio switch.** On a GoPro each zone either
  pushes its own **camera settings** — resolution, frame rate, lens, HyperSmooth,
  Protune (ISO, shutter angle, white balance, colour, sharpness, EV, 10-bit) —
  to the camera's video preset, checked against what the camera reports
  (*advanced* style), or simply **switches the camera to one of its own presets**
  (*simple* style, the default since 0.3.4: pick the preset from the list read
  from the camera, or select it on the camera and press *Capture*); on a DJI each
  zone selects a camera mode. Zones and their settings are built in the
  portal, with option lists that follow what the camera actually allows.
- **Highlight tags** (GoPro) punched into the recording from a momentary switch. A DJI has no highlight tag.
- **Up to 4 paired cameras.** Any mix of GoPro and DJI. On power-up RecLink
  connects to whichever paired camera has the strongest signal — one at a time.
- **A GoPro you switch off stays off** (0.3.4, bench-tested on a HERO12 Black).
  A sleeping GoPro keeps advertising and connecting to it would wake it, so
  RecLink leaves it asleep and the OSD shows `CAM ASLEEP`. It wakes the camera
  only when a recording is asked for (arming, the record switch / button, or the
  portal's *Test record*), or at power-up if *Wake at power-up* is ticked for that
  camera on the Binding tab (one camera at a time).
- **Camera clock sync** from the FC's GPS time, so your footage timestamps are
  right.
- **DJI GPS position push** — feed the aircraft's fix to the camera for its own
  telemetry overlay.
- **Analog *and* digital OSD.** A "digital" mode restricts output to the glyphs
  the DJI goggle OSD can render.
- **Settings per camera.** With several cameras paired, the Cam control, OSD, Remote ID and
  Clock settings are saved for each camera and switch automatically to the ones of whichever
  camera connects; a selector on those tabs (shown once a camera is paired) edits any paired camera's settings. A newly paired
  camera starts as a copy of the previous one.
- **Config portal + OTA.** The board raises its own Wi-Fi access point while
  disarmed; everything is configured from a captive web page and firmware
  updates upload straight to it. The access point drops within 100 ms of arming.

### Supported cameras

| Brand | Models | Protocol |
|---|---|---|
| GoPro | **Supported:** HERO 9 / 10 / 11 / 12 / 13 (and newer with the same BLE API); HERO11 Black is the bench-tested one. **Mission 1 / Mission 1 Pro: expected, unverified** (may need two-byte setting ids this firmware does not speak; BLE advertising unknown). HERO8 and older are not supported (no Open GoPro BLE) | [Open GoPro](https://gopro.github.io/OpenGoPro/) BLE |
| DJI | **Supported:** Osmo Action 4 / 5 Pro / 6 and Osmo 360. Only one DJI camera, an Osmo Action 6, has been bench-tested (pairing, connecting, status, a short test recording); record, mode switch and status are implemented from DJI's open-source demo (the Action-line protocol), but behaviour per model is not confirmed. **Osmo Nano: experimental and untested** — it has its own driver, written from open-source protocol work and never run against a Nano; record, status, battery, resolution and mode switching are implemented, clock sync, GPS position and highlight tags are not, and recording is not expected to work in timelapse. Pair it from its Vision Dock with *Pair DJI* | DUML over BLE (R SDK for Action / 360, classic DUML for the Nano) |

While the Nano driver is being brought up it writes **extended logs** (System tab → Log → Copy / Download; full traffic on the USB serial console). To switch that off, set `NANO_DEBUG` to `0` in [`components/camera_dji/include/nano_debug.h`](components/camera_dji/include/nano_debug.h) and rebuild.

### Requirements

- **Betaflight ≥ 2025.12.0 / MSP API ≥ 1.47** — the custom OSD message support
  ([betaflight #14097](https://github.com/betaflight/betaflight/pull/14097)).
- An ESP32-**C3** (production) or ESP32-**S3** (development) board, or a flight controller with a
  built-in ESP32 that RecLink can replace the firmware of: SpeedyBee F7 V3 (modified) or SpeedyBee
  F405 Mini.
- A free UART on the flight controller.

---

## Build & flash

```sh
. $IDF_PATH/export.sh                 # ESP-IDF v5.x

idf.py set-target esp32c3             # production default — or: esp32s3
idf.py build
idf.py -p <port> flash monitor
```

`sdkconfig.defaults` + `sdkconfig.defaults.esp32{c3,s3}` carry the mandatory
options (static FreeRTOS allocation, persistent NimBLE bonds, 4 s task watchdog
with panic, brown-out detector). A generated `sdkconfig` is **not** checked in.

### Tests and CI

The pure logic (CRCs, MSP codec and parser, DJI frames, the record-trigger state machine, switch decode,
BLE failure classification, the GoPro packetizer, and the Remote ID decoder, geometry, message formatting,
config migration and heading logic) has host unit tests that need no ESP-IDF:

```sh
make -C test/host        # builds with AddressSanitizer + UBSan and runs everything
```

GitHub Actions (`.github/workflows/ci.yml`) runs them and builds all six board profiles (RecLink board,
SuperMini, generic ESP32-S3, S3-Zero, SpeedyBee F7 V3, SpeedyBee F405 Mini) on ESP-IDF v5.4.1. `dependencies.lock` is committed, so builds of
the same commit resolve the same components.

### Boards

The pin map is a build-time board profile. The default is the RecLink PCB (MSP on UART0 GPIO21/GPIO20,
LED on GPIO10 active-high). On that board the portal Wi-Fi is always on while disarmed (and off while
armed), so the portal's "Open the portal" option is hidden; the prototype boards keep it
(`CONFIG_BRIDGE_BOARD_RECLINK`). For a generic **ESP32-C3 SuperMini** (MSP on UART1 GPIO6/GPIO7, LED on GPIO8
active-low) use the release image `RecLink-supermini-<version>.bin`, or build it yourself:

```sh
idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.esp32c3;sdkconfig.defaults.board-supermini" \
       -B build_supermini set-target esp32c3 build
```

For the **Waveshare ESP32-S3-Zero** (4 MB flash, one WS2812 RGB LED on GPIO21, BOOT button on GPIO0; MSP on
UART1, FC TX to GPIO4 and FC RX from GPIO5):

```sh
idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.defaults.board-s3zero" \
       -B build_s3zero set-target esp32s3 build
```

For the **SpeedyBee F7 V3** flight controller, RecLink can run on the ESP32-S3 already on the board.
It needs a one-time solder mod (three wires, on the board's BOOT, RX and TX pads) and replaces SpeedyBee's wireless
firmware: see [the mod instructions](https://fpvitt.github.io/RecLink/flash/speedybee-f7v3.html), then
flash it from the [web installer](https://fpvitt.github.io/RecLink/flash/#fc), which goes through
Betaflight's serial passthrough. MSP is on UART0 (the TX and RX pads, GPIO43/44), the green LED (GPIO37) shows the
status and the orange LED (GPIO4) lights while the flight controller is connected. GPIO5 switches the
board's USB port and is held low so Betaflight keeps it. The web installer can ask the running firmware to restart into the ROM download mode (a two-line text handshake on the FC UART,
answered only while the flight controller is silent and the aircraft cannot be flying). The four battery LEDs (GPIO33–36) play a
short animation at power-up and then show the flight battery's level, measured on the board's own sense
pin (GPIO10): 1 to 4 LEDs above 3.75, 3.84, 3.95 and 4.05 V per cell, and BAT1 blinks at 3.75 V or less. **Not yet flight tested.**

```sh
idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.defaults.board-f7v3" \
       -B build_f7v3 set-target esp32s3 build
```

For the **SpeedyBee F405 Mini** flight controller, RecLink can run on the ESP32-C3 already on the board.
**Tried on one board only:** it installs, boots, animates the battery LEDs and connects to the flight controller. The ESP is already wired to the FC's UART4, set to MSP
115200 from the factory, so nothing stays soldered. The four battery LEDs (GPIO19, 10, 6, 7) work as on
the F7 V3, with the voltage measured on GPIO1. The board has no button RecLink can use, so the portal is
always on while disarmed.

```sh
idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.esp32c3;sdkconfig.defaults.board-f405mini" \
       -B build_f405mini set-target esp32c3 build
```

See [the F405 Mini instructions](https://fpvitt.github.io/RecLink/flash/speedybee-f405mini.html) and the
[web installer](https://fpvitt.github.io/RecLink/flash/#fc). The first flash replaces SpeedyBee's wireless firmware and needs two temporary wires (ESP TX0 to the
FC's R3, ESP RX0 to T3) and GPIO9 (pin 15 of the chip) held to GND through 330 ohm to 1 kohm while you
plug in USB. **Remove the propellers**, run `serialpassthrough uart3 115200 rxtx none` in the Betaflight
CLI, close the Configurator port, and **back up the whole 4 MB flash first**:

```sh
esptool.py --chip esp32c3 -p PORT -b 115200 --before no_reset --after no_reset --no-stub read_flash 0 0x400000 backup.bin
```

Then write a full image at address 0 with the same options (`--no-stub`: the flasher stub fails to
upload through this passthrough). Do not erase the whole chip. Later updates go through the portal.

### The button and the LED

**Button.** Tap it while disarmed to **connect the camera now**: it wakes a GoPro that is switched
off and skips the reconnect wait (the LED flashes white once). Hold it **10 s** for a **factory
reset**: from 7 s the LED strobes red, which means let go now to cancel; at 10 s it goes solid red,
erases the settings and camera pairings, and reboots. Both are refused while armed and are never
evaluated at boot (GPIO9 is the ROM download-mode strap). On the SuperMini, S3 and F7 V3, with *Open the
portal* set to *Only after holding the button*, a 3 s hold opens or closes the portal.

**SpeedyBee F7 V3.** The button is the BOOT wire from the mod: touch it to GND while the board is
running. The patterns below show on the green LED, and the orange LED is on while the flight
controller is connected.

**RecLink board.** There is no button, only a pad. The portal is always on while disarmed, never
auto-closes, and its two settings (*Open the portal*, *Portal auto-close*) are not shown. The pad is
the round test pad on the back of the board, directly above the GND pad. Touch it and the GND pad
together with tweezers or a bit of wire: a quick touch is the tap, and holding the short for 10 s
is the factory reset.

![The reset pad on the back of the RecLink board: the test pad (1) above the GND pad (2), bridged with a wire](docs/reclink-board-reset-pad.png)

**LED.**

| Pattern | Meaning |
|---|---|
| Solid | Booting |
| 2 short blinks / 2 s | No flight controller link |
| 3 short blinks / 3 s | No camera paired |
| Slow breathe | Searching for the camera |
| 1 long blink / 3 s | The paired camera is switched off (asleep) |
| 1 short blink / 3 s | Camera ready |
| Solid | Recording |
| Fast blink | Camera lost |

On an RGB LED (the S3-Zero) each state also has its own colour: white = booting, purple = no
flight controller, blue = no camera paired, amber = searching, yellow = camera asleep, cyan =
camera ready, green = recording, red = camera lost. `led_brightness` in the portal's System tab
dims it; it is shown only on boards with an RGB LED. The LED does not change while the config
portal is open.

Other boards: copy `sdkconfig.defaults.board-supermini` and change the `CONFIG_BRIDGE_*` pins.

The portal's web assets (`components/portal/www/`) are packed at build time by
`components/portal/www_pack.py` (comments and JavaScript indentation removed, then
gzipped with ESP-IDF's Python) and embedded in the app image.

---

## The config portal

While the aircraft is disarmed, RecLink hosts an open Wi-Fi network
`RECLINK-XXXX`. Join it and any page redirects to the portal at `http://10.0.0.1`.

- **Status** — a verdict banner (*Ready*, *REC* with the timer, or *Not ready* with
  the problems listed), tiles for the aircraft and the camera, and a camera card
  (battery, SD space, time left, shooting mode, the GoPro Protune values and the
  result of the last zone push) that appears once a camera is paired. Values the
  camera has not confirmed are hidden, not shown as dashes. A GoPro that is
  switched off shows as *Asleep*, with its name, and *Test record* wakes it first. The logo's aperture
  is white with no camera, green when one is connected and flashes red while
  recording.
- **Cam control** — recording mode, the arm/switch triggers (with one-touch AUX
  channel auto-detect — flip the switch you want and it finds the channel for
  you), the zone builder (add up to 6 zones and set their edges on the slider;
  in simple style one camera preset per zone, picked from the camera's own list;
  in advanced style per-zone camera settings, kept in step with a connected
  camera, captured from it, with only the options the camera offers), highlight
  switch (GoPro). Changes on this tab and the OSD tab are saved as you make them.
  The camera list on the per-camera tabs selects a camera by itself (the only
  paired one, else the connected one) and follows a camera that connects.
- **OSD** — pick analog or digital, then drag telemetry tokens onto the four
  lines or straight onto the live preview, drag them around or off to remove them
  (tap to add also works); each line shows its length out of 16 characters. The
  preview uses live or sample data, including a simulation of the Remote ID
  message on the line that holds `%rp`.
- **Remote ID** — switch the receiver on, choose Bluetooth / Wi-Fi / both, set
  the warning distances and options, list your own aircraft to ignore, see the
  aircraft heard right now, and run a 10 s reception test that lists them
  (ID, range, bearing, above/below).
- **Binding** — pair, list and forget cameras; a guided pairing flow for GoPro (with a
  GoPro Labs QR shortcut) and for DJI (pick the camera from a list, check the code
  shown against the camera's and confirm the request on its screen); *Wake at power-up* on a GoPro's entry.
- **Network** — Wi-Fi credentials, MSP baud rate and TX/RX swap, Wi-Fi/BLE
  transmit power.
- **System** — LED brightness, advanced-mode toggle, OTA firmware upload,
  factory reset.

Change the default Wi-Fi password on first use — the portal will nag until you do.

---

## How it works

Six rules shape every line of the firmware:

1. **Passenger, not pilot.** The bridge only reads the FC and writes OSD text.
   `msp_task` structurally refuses `MSP_SET_ARMING_DISABLED` and every RC / GPS /
   RTC / DisplayPort / reboot write — not by convention, by code.
2. **One owner per resource.** Exactly one task touches the FC UART, exactly one
   touches the camera BLE link. Everything else talks through fixed-length
   queues.
3. **Fail open, fail quiet.** Any bridge failure leaves the aircraft fully
   flyable; the worst in-flight outcome is stale OSD text. On any doubt after a
   fault the board reboots (~300 ms, the camera re-bonds automatically) rather
   than recover in place.
4. **Never block on the camera.** Every BLE write is fire-and-forget with async
   verification.
5. **Wi-Fi never transmits in flight.** The access point is down within 100 ms of
   the armed edge. In flight the radio is off — or, only if the Remote ID
   receiver's Wi-Fi mode is enabled, passively listening; it never transmits.
6. **Deterministic memory.** No heap allocation in the flight path: everything
   the bridge needs while flying is allocated once at boot (the Remote ID
   receiver's memory only if it is enabled, which needs a reboot). The config
   portal exists only on the bench and does use the heap, so it is sized for
   it: large JSON responses are streamed section by section, and task stacks
   are measured and logged.

### Layout

| Path | Role |
|---|---|
| `components/common/` | CRC, monotonic clock, log ring, shared leaf types |
| `components/platform/` | board pins (Kconfig), LED, button, task WDT, RTC counters |
| `components/cfg/` | versioned NVS blob, migration chain, runtime flags, stats |
| `components/msp/` | MSPv2 codec, request scheduler, `fc_state`, the FC-UART owner task |
| `components/camera/` | driver interface, `cam_state`, NimBLE central, the BLE-link owner task |
| `components/camera_gopro/` | Open GoPro BLE driver |
| `components/camera_dji/` | DJI DUML BLE driver |
| `components/control/` | record / preset / clock-sync / highlight + GPS-push state machines |
| `components/osd/` | token → 4×16 line formatter + `osd_task` |
| `components/portal/` | SoftAP + captive HTTP portal + OTA; the single owner of the Wi-Fi driver |
| `components/rid/` | Remote ID receiver: Open Drone ID decode, aircraft table, `rid_task` |
| `main/` | `app_main` init order + `housekeeping` |

Adding a camera brand is a new `components/camera_<brand>/` directory that
implements `camera_driver_t` — it never touches core code.

---

## Status

Early development. The firmware builds for both targets and the full feature set
is implemented, and it has been bench-tested on real ESP32-C3 hardware wired to
a Betaflight FC and a GoPro HERO11 Black — MSP link, OSD rendering, recording
triggers, the config portal and the settings-based zone presets all working.
Version 0.5.3 is a **pre-release and may contain bugs**. It adds the **SpeedyBee F405 Mini** board (RecLink
on the flight controller's built-in ESP32-C3). On one board it installs, boots, animates the battery LEDs and
connects to the flight controller; the camera link, the battery reading and the web installer's path for this
board have not been tried. On the SpeedyBee F7 V3 the battery LEDs now show the voltage measured on the
board's own pin, which has not been tried on hardware either.
Version 0.5.2 (also a pre-release): on the SpeedyBee F7 V3 the four battery LEDs
now play a short animation at power-up and then show the flight controller's battery level, and the web
installer can ask the running firmware to restart into the ROM download mode. Neither has been tried on
hardware yet.
Version 0.5.1 (also a pre-release) fixes the SpeedyBee F7 V3 build, which
in 0.5.0 blinked its status LED on the pin that switches the USB port, so Betaflight could not
connect; both LEDs are now on their real pins. On one modded board the USB port, the LEDs, the
flight controller link and GoPro pairing now work. The GoPro Labs pairing shortcut in the portal now
says to approve the pairing by pressing record three times on the camera.
Version 0.5.0 (also a pre-release) adds the **SpeedyBee F7 V3** board
(RecLink on the flight controller's built-in ESP32-S3), which **has not been tested on hardware**.
The flight controller is now shown as connected only once its armed state has been read, so an
unconnected RX wire no longer looks like a flight controller; and a DJI camera that paired without a
Bluetooth key reconnects after a restart instead of asking to be paired again (both checked on a
SuperMini, the second with an Osmo Action 6).
Version 0.4.2 (also a pre-release): the DJI pairing popup shows the 4-digit
code the camera displays, and the `%rt` OSD token is gone: it said the same as `%sd` (*time left* in
the portal), which saved layouts get instead. **None of the 0.4.2 changes has been tried on
hardware.** The portal's web files are 45,033 B gzipped, under the 46,000 B budget in the spec.
Version 0.4.1 (also a pre-release) added an **experimental** driver for
the DJI Osmo Nano, which has **never been run against a Nano**, with extra logging for bringing it
up; keeps a larger log through reboots that can be copied or downloaded; stops result messages
covering text in the portal; and gives a first pairing its full 45 s to be approved. **None of the
0.4.1 changes has been tried on hardware**, and GoPro and Osmo Action connections have not been
retested since the shared camera code changed.
Version 0.4.0 (also a pre-release) reworked the button and the LED
(a tap connects the camera now and wakes a GoPro that is switched off; a 7 s hold strobes the LED
red as a warning before the 10 s factory reset; the LED tells "no camera paired" and "camera
asleep" apart from "ready"; the identify blink is gone), fixes the RecLink board's portal settings
(always on while disarmed, never auto-closes, the two options are hidden) and documents the board's
reset pad, shows the timing settings in seconds, replaces the bottom bar with a state dot and a
result toast, tidies the Remote ID, OSD and Cam control tabs, calls the aircraft a drone, and names
the release images `RecLink-<board>-<version>.bin`. **Not checked on hardware:** all of the above
(the build is bench-untested), plus what 0.3.4 left open: `%pn`, `%bi` and `CAM ASLEEP` on real
goggles, other GoPro models, waking an asleep GoPro by arming or by the record switch, and the OSD
editor on a phone. Version 0.3.4 (GoPro preset list, simple zones by default, the `%pn` OSD token, reliable zone
pushes on a HERO12, a GoPro you switch off left asleep, *Wake at power-up* on the Binding tab,
autosave, the drag-and-drop OSD editor; bench-tested on a HERO12 Black), 0.3.3 and 0.3.2 were
pre-releases as well. Several protocol
constants are still assumed pending verification against a live GoPro / DJI
capture (see [VERIFY.md](VERIFY.md)). The Remote ID receiver (new in 0.3.0) has
been built for every board profile and booted on the ESP32-C3 board; its Wi-Fi
reception, its effect on the camera link and its warnings in flight have **not**
been validated yet, which is why it ships switched off.

> [!WARNING]
> This is a pre-release and may contain bugs. Use it at your own risk.

## License

RecLink's firmware is free software under the **GNU General Public License v3.0**
(see [LICENSE](LICENSE)): you can use, study, modify and sell it, and anyone who distributes a
modified version must share its source under the same licence. Copyright (C) 2026 Vittorio.

The DJI driver reuses code from DJI's MIT-licensed `Osmo-GPS-Controller-Demo`, and the Remote ID
receiver uses the Apache-2.0 Open Drone ID core C library; that and the other
third-party components (ESP-IDF, NimBLE, cJSON, `led_strip`) keep their own licences, listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The PCB design files and the website guides are not
covered by this licence.
