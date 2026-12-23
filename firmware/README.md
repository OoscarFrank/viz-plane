# Radar firmware (Waveshare ESP32-S3-Touch-LCD-7)

ESP-IDF 5.4 + LVGL 8.4. The app (`components/radar_app`) is the same on the screen and in the Mac simulator. Its on-screen text is in French.

## Build and flash

```sh
. ~/esp/esp-idf/export.sh
cd firmware
idf.py build
idf.py -p /dev/cu.usbmodem* flash monitor     # USB-C port marked "USB"
```

Use the port marked **USB** (native USB of the ESP32-S3); the **UART** port is not wired to the console. The first time, the factory demo keeps that port off: unplug, hold **BOOT**, plug in, release. Our firmware keeps the USB/CAN switch on USB, so later flashes need no button.

If the board drops back into download mode after flashing (black screen), flash with a watchdog reset instead:

```sh
cd build && esptool.py --chip esp32s3 -p /dev/cu.usbmodem* -b 460800 --after watchdog_reset write_flash @flash_args
```

On first boot the Wi-Fi screen opens; the network is then remembered.

## Releases and over-the-air updates

Push a version tag and GitHub Actions builds the firmware and publishes it as a release:

```sh
git tag v1.2.0 && git push origin v1.2.0
```

The release holds `radar.bin` (the app, used for updates) and `radar-full.bin` (bootloader, partitions and app, to flash a new board with `esptool.py --chip esp32s3 write_flash 0x0 radar-full.bin`).

Every screen running a release checks the latest one at boot (after 3 min) and every night at 4:00, and on demand from the settings screen. A newer version is downloaded into the other OTA slot, then the screen restarts on it. The new firmware is kept once it has been online for a minute; if it crashes before that, the bootloader goes back to the previous one. Local builds (version from `git describe`, not `vX.Y.Z`) never update themselves.

## Mac simulator

```sh
cd sim && cmake -S . -B build -G Ninja && ninja -C build
./build/radar_sim            # live aircraft (adsb.lol), fake Wi-Fi
./build/radar_sim --demo     # frozen traffic, handy in the evening when the sky is empty
./build/radar_sim --wifi     # start with no saved network
```

The mouse acts as a finger. In the simulator, any 8-character password "connects".

## Layout

| Folder | Contents |
|---|---|
| `main/` | Startup, Waveshare board (RGB display, GT911 touch, CH422G), Wi-Fi, HTTPS, clock, OTA updates (`ota.c`) |
| `components/radar_app/` | LVGL UI, ADS-B and route data, base map, icons, fonts |
| `sim/` | SDL2 simulator: Mac platform (pthreads, libcurl, fake Wi-Fi) |
| `tools/` | `gen_maps.py` (the places and their maps, from OpenStreetMap and Natural Earth), `gen_world.py` (countries and large cities of the route view, from Natural Earth 1:50m), `gen_assets.py` (aircraft icons; its hand-made Mulhouse–Basel map is no longer used since the maps were widened), `gen_fonts.sh` (fonts with French accents, clock digits), `gen_airports.py` (airport table) |

## Useful settings

- Screen orientation: the image is turned half a turn, for the enclosure (USB cable on the right, seen from the front). `rgb_lcd_fill_bounce` in `main/board.c` reads each bounce buffer backwards from the frame, and the touch is mirrored in X and Y (`tp_cfg`). For the panel's native orientation, copy the chunk forwards and clear the touch mirror flags. The fill runs in an interrupt that keeps running while a flash mapping (`esp_partition_mmap`) suspends the PSRAM cache: it checks the cache is on before reading the frame, or the board crashes.
- Polling interval: `POLL_MS` in `components/radar_app/adsb.c` (10 s).

## Keeping the display smooth

LVGL draws straight into its two frame buffers in PSRAM (direct mode). The RGB driver keeps no frame buffer of its own: `board.c` fills the panel's bounce buffers from the frame being sent, turned half a turn, which takes about a third of core 0 and nothing from the drawing on core 1: a redrawn pixel costs about 0.5 µs, and a frame is sent at each vsync (39 Hz at 16 MHz). Internal RAM is too short (about 10 KB free) for a faster draw buffer. What keeps it fluid:

- Aircraft icons are rotated once per 5° step and kept (`icon_rot`): `lv_img_set_angle` costs a transform on every redraw. They are alpha masks (A8) coloured when drawn, not recoloured true-colour images, and the rotation is fixed point (0.5 ms an icon instead of 4.5). The selected aircraft uses a larger pre-rendered icon: `lv_img_set_zoom` is a transform too.
- Each trail line object sits on its own bounding box, in a layer under the aircraft. A line placed at the map origin makes LVGL redraw from the corner of the map to the aircraft.
- Never reorder children (`lv_obj_move_foreground`): it redraws the whole parent, i.e. the map. The selected aircraft is moved into a layer of its own above the others (`lv_obj_set_parent`), which only redraws the aircraft.
- LVGL redraws the whole screen once a frame has more than `LV_INV_BUF_SIZE` changed areas. It is raised to 128 in `CMakeLists.txt` (32 by default, hit at every update with 20 aircraft in view), and dimming the other aircraft when a card opens is spread over a few frames (`dim_step`).
- Aircraft taps act on `LV_EVENT_PRESSED`, and the touch panel is read every 10 ms (`CONFIG_LV_INDEV_DEF_READ_PERIOD`). The GT911 has a new sample only about every 10 ms, and a read with no sample looks like a lifted finger: `touchpad_read` (`main/lvgl_port.c`) reports a release only after 40 ms without a sample, or one touch turned into a double tap (the "Voir la route" button opened and closed the view at once).
- Showing or hiding an object always redraws it: only call it on a change.
- No fades of a whole object (`lv_obj_set_style_opa`): LVGL renders it into a layer. Fade image or text opacity of small objects instead.
- The welcome screen radar is a canvas computed in `splash_sweep`, only over the sector swept since the last frame; LVGL's filled arcs cost a mask per pixel.
- Timers that animate run every 10 ms, in step with the refresh: a 33 ms timer beats against the 39 Hz vsync and stutters.

To measure, set `disp_drv.monitor_cb` in `main/lvgl_port.c` and log the frames per second and render time (the time includes the wait for vsync in `flush_callback`).

## Notes from the board bring-up

- Display, touch, Wi-Fi, HTTPS and live aircraft work on the real board.
- The CH422G pin EXIO5 selects USB (low) or CAN (high) on GPIO19/20: keep it low or the USB port disappears.
- The factory demo leaves a Wi-Fi network ("WSCSBZY") in NVS; scans pause auto-reconnect so it does not block them.
- Wi-Fi reception is weak with the module's PCB antenna: keep metal away from it in the enclosure.
- Routes: adsbdb's are often stale, so hexdb.io comes first (adsbdb gives the airline name and is the fallback). ICAO codes are resolved with an embedded table of ~5000 airports. A route is shown only if the aircraft lies on it and flies toward the destination; EuroAirport departures and arrivals are read off the flight when the databases are wrong. Routes of every aircraft in view are prefetched over kept-alive HTTPS connections.
