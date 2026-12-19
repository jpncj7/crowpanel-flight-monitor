# CrowPanel Flight Monitor

Elecrow CrowPanel ESP32 E-Ink 2.13" (model DIE01021S, ESP32-S3, SSD1680/JD79661
122×250 black/white e-paper) running combined firmware:

- **Muse gadget** — pairs with the Muse app (display push, device commands)
- **Flight monitor** — polls OpenSky every 4 minutes for aircraft in a box around
  home (±0.35° lat/lon, ~78×65 km at San Diego latitudes), keeps the **8 fastest**,
  sorted by speed in knots, and shows a landscape card: callsign (IATA format),
  route, airline, flight level, speed, ground distance, heading, clock.
- **Bernie** (the dog) is the boot/status character for ~30 s, then the flight card.
- **Side buttons** cycle the list: MENU / rotary up = next, EXIT / rotary down =
  previous, rotary click = back to fastest. Header shows `OVERHEAD n/N`.
- **Partial refresh** (~460 ms) for updates, full refresh every 10th to clear ghosting.
- **Route plausibility check**: route comes from adsbdb's static callsign database;
  it's only shown if the plane is plausibly on that route (near the path or an
  endpoint, heading toward the destination), otherwise `route n/a`.

## Hardware notes

- USB is a QinHeng CH340-family bridge (VID 0x1A86), not native USB. On macOS,
  install the WCH driver (Homebrew) and enable it in Login Items & Extensions.
  Serial port looks like `/dev/cu.wchusbserialNNN` (number changes on replug;
  check `ls /dev/cu.wch*`).
- E-paper pins: SCK GPIO12, MOSI GPIO11, RES GPIO10, DC GPIO13, CS GPIO14,
  BUSY GPIO9. **GPIO7 (3.3_CTL) must be driven high** or the panel is unpowered
  and refresh times out.
- Buttons (active-low, internal pull-up): MENU IO2, EXIT IO1, rotary up IO6,
  down IO4, click IO5.

## Build (macOS)

Prerequisites: ESP-IDF **v6.0.3** and the Muse gadget SDK.

```bash
# ESP-IDF (once)
mkdir -p ~/esp && cd ~/esp
git clone -b v6.0.3 --recursive https://github.com/espressif/esp-idf.git esp-idf-v6
cd esp-idf-v6 && ./install.sh esp32s3

# Muse gadget SDK (once) — clone per Muse gadget docs to ~/muse-gadget-sdk
```

Every new Terminal needs the environment first:

```bash
. ~/esp/esp-idf-v6/export.sh
```

Install this project's files into the SDK tree and build/flash:

```bash
cp firmware/flight_monitor.c firmware/flight_monitor.h firmware/epd_ssd1680.c \
   ~/muse-gadget-sdk/esp32/main/
cp firmware/happy_anim.c firmware/happy_anim.h ~/muse-gadget-sdk/esp32/avatar/
python3 firmware/patch-home-serial.py   # adds >home=lat,lon serial command (idempotent)
python3 firmware/patch-gadget-config.py # lets Muse set home via draw_url ?home=lat,lon

cd ~/muse-gadget-sdk/esp32
tools/board.sh crowpanel-epaper-213 build
idf.py -B build-crowpanel-epaper-213 -p /dev/cu.wchusbserial110 flash monitor
```

(Replace the serial port with whatever `ls /dev/cu.wch*` shows.)

SDK tree notes, if building from a fresh clone:
- Remove `json` from `main/CMakeLists.txt` requirements (cJSON is the managed
  `espressif/cjson` component in ESP-IDF 6.0.3).
- `main.c` needs an unconditional `#include "flight_monitor.h"` and a call to
  start the flight monitor task after Wi-Fi is up.

## Configuration (serial console, 115200)

- `>sdk_token=mgst_…` — set the Muse gadget SDK token (from gadgets.muse.ai,
  Account → SDK tokens). Stored in NVS; device restarts.
- `>home=lat,lon` — set home coordinates for the search box (placeholder 0,0 — set yours). Stored in NVS, survives reflash/pairing reset.
- Hold the button 5 s to reset setup (unpair + forget Wi-Fi) for a new owner.
- **Via Muse (no serial):** ask your Muse to push any image with
  `?home=lat,lon` appended to the image URL (`display.draw_url`) — the board
  queues the coordinates, the flight task saves them to NVS, and it re-polls
  immediately. Wi-Fi changes go through the Muse app pairing/setup flow
  (hold button 5 s to re-provision).

Pairing: Muse app → Settings → Devices → Developer mode → Add Device, press the
button, join Wi-Fi. The flight monitor only needs Wi-Fi; pairing is for the
Muse gadget side.

## Data sources & limits

- **OpenSky** anonymous: 400 credits/day; 4-minute polling ≈ 360/day. 60-second
  polling needs a free OpenSky account (OAuth client-credentials support is in
  the code; `OPENSKY_CLIENT_ID/SECRET` defines are empty).
- **adsbdb** for route/airline, best-effort.
- Clock from SNTP (`pool.ntp.org`); timezone follows the configured home
  longitude (approximate US zones with DST, UTC fallback outside them).
  First card after boot may show `--:--`.

## Files

- `firmware/flight_monitor.c/.h` — OpenSky polling, sorting, card rendering, buttons
- `firmware/epd_ssd1680.c` — panel driver (pins, GPIO7 power, partial refresh, Bernie boot)
- `firmware/happy_anim.c/.h` — Bernie bitmap (56×59 1-bit; palette 0 = white, 1 = black)
- `firmware/patch-home-serial.py` — adds `>home=` to the SDK serial console
- `firmware/patch-gadget-config.py` — adds `?home=lat,lon` handling to `display.draw_url`
- `flight-monitor-guide.pdf` — setup guide: token steps, pairing, screen legend,
  buttons, 3D-printable cases, troubleshooting
- `make_pdf.py`, `make_legend.py`, `screen-legend.png` — PDF sources
  (needs `reportlab`)
