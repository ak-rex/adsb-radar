# adsb-radar

A live ADS-B aircraft radar for Linux, written in C with [LVGL](https://lvgl.io) (v9.6). Plug in an RTL-SDR dongle and it tunes to 1090 MHz, decodes the planes itself and draws them on a map. It can also show the traffic from another receiver's Beast feed, and serve its own. It's the Linux port of the CrowPanel ESP32-P4 firmware in [ak-rex/ESP-32](https://github.com/ak-rex/ESP-32/tree/main/CrowPanel-P4/adsb-radar): the same screen, and the same decoder extended to read more message types. Runs on arm64 (uConsole, DevTerm, Raspberry Pi) and x86-64.

![adsb-radar in a 1024x600 window with six aircraft, one selected with its photo and details](screenshot.png)

## What you see

- **Radar:** north-up scope over the map tiles, centred on the middle of the traffic (the median plane position, settling once five planes are heard, so one far-away plane doesn't pull it off), three range rings in nautical miles, each plane as an arrow along its track with its callsign and flight level. Planes not heard for 20 s are dimmed.
- **Panel:** receiver and tuner, aircraft count, messages per second, total messages, sample rate and decoder CPU, then the nearest aircraft (flight, altitude, speed, distance), as many rows as fit.
- **ZOOM + / -** and **GAIN + / -** at the top left of the radar. Zoom and gain come back the way you left them (gain starts at maximum the first time); the gain shows under the buttons (`--` with no dongle).
- **Mouse wheel** over the radar zooms in and out one level per notch, on the centre of the map (same as ZOOM + / -). Works in the window and with a mouse on the framebuffer.
- **Drag the map** to move it. The centre stops following the planes (the bottom line says `PANNED`) and **RE-CENTRE** appears under the buttons to go back to following them, or to your home if one is set. Distances are from the centre of the map.
- **Tap or click a plane:** highlights it, shows its callsign, ICAO address and category above the panel, and the table turns into a details card like tar1090's: a photo of that aircraft with the photographer's credit, registration, type, year built, the full type name and the owner, then the live data (see [Plane details](#plane-details)). On a panel 700 px or wider (1280x480) the photo sits on the left and the rest on the right. Tap empty map to go back to the table. With demo traffic there's no card, just the detail line.
- **Settings** (top right): the feed-in address, the feed-out switch, **Set home to map centre** (drag the map to your spot first; **Clear home** goes back to following the planes) and **About** (see [Network feed](#network-feed)).
- With no dongle connected it shows labelled DEMO traffic (`--no-demo` turns that off).

## Keys

| Key | What it does |
|---|---|
| Tab / Shift+Tab | Next / previous plane on the radar, closest first, with its details card |
| Backspace | Back to the plane list |
| Arrows | Move the map a third of the radar (F, X, Z, C on the Cardputer Zero, like its launcher) |
| Enter | Re-centre after moving the map |
| + / - | Zoom in / out (= works for +) |
| G / Shift+G | Gain up / down |
| P | Photo of the selected plane, on small screens |
| S | Settings: Tab moves between the fields, Enter sets the feed, Esc closes |
| A | About (any key goes back) |
| Q, Esc | Quit |

## Screen

| Situation | What it does |
|---|---|
| A desktop is running (`DISPLAY` or `WAYLAND_DISPLAY` set) | Opens a 1024x600 window (SDL), mouse or touch through the desktop. `--size WxH` for another size. The window can be resized or maximised and the layout follows (smallest 320x170). |
| No desktop (console only) | Fullscreen on `/dev/fb0`, turned the same way as the console (`fbcon=rotate:N`), touch and mouse from `/dev/input`. A mouse or trackball (the uConsole's) gets a small cursor, shown once it moves, that follows the screen's rotation and stops at its edges; mice plugged in later are picked up within 2 s. Keyboards are taken over while it runs, so keys don't reach the console behind it |

`--window` and `--fullscreen` override the choice. Fullscreen while a desktop is running fights the desktop for the screen, so don't.

**Layout:** on a wide screen the radar is a square as tall as the screen and the panel fills the rest (at least 360 px wide; the radar shrinks if it has to). On a tall screen the radar sits on top and the panel goes underneath. 1024x600 looks exactly like the CrowPanel; 1280x480 (DevTerm) gets a 480 px radar and 11 table rows. Screens under 300 px tall or 600 wide (the Cardputer Zero's 320x170, or a small window) get a compact layout: the radar on the left with small zoom buttons, and on the right the receiver, the aircraft count and a short list (flight, altitude, distance), or the selected plane's registration, type, altitude, speed, vertical rate, track, squawk and distance. P swaps that for the photo. Settings and About shrink to fit, and the on-screen keyboard stays hidden.

## Cardputer Zero

On the M5Stack Cardputer Zero it's in the APPLaunch launcher as **ADS-B Radar** and runs fullscreen on its 320x170 screen. The Cardputer has no receiver of its own: plug an RTL-SDR into its USB port, or set a Beast feed from another receiver under Settings (S). Esc or Q goes back to the launcher.

## Options

```
-r, --range NM       range shown at start, in nautical miles (default: the last one, else 60)
-H, --home LAT,LON   fix the centre here instead of following the planes
-m, --maps DIR       folder of map styles
-s, --style NAME     map style (default dark-matter, else the first found)
-d, --device N       which RTL-SDR to use (default 0)
-n, --no-demo        no demo traffic without a dongle
-o, --offline        no internet: no photos, database or map downloads
-b, --beast-in HOST[:PORT]  also show traffic from a Beast feed (default port 30005)
-N, --net-out        serve the dongle's messages: Beast on 30005, raw on 30002
-w, --window         open a window
-W, --size WxH       window size (default 1024x600)
-f, --fullscreen     draw on the framebuffer
-F, --fb DEV         framebuffer device (default /dev/fb0)
-R, --rotate DEG     0, 90, 180 or 270 (default: same as the console)
-v, --verbose        receiver stats every second
-V, --version, -h, --help
```

With no home set the centre follows the planes: it moves to their average position when they drift past three quarters of the visible range.

## Maps

Tiles are `STYLE/Z/X/Y.png`, the same as the CrowPanel SD card. It looks in `~/.local/share/adsb-radar/maps` first, then `/usr/share/adsb-radar/maps`, or wherever `--maps` points.

- **Starter packs** (zoom 0-6, whole world): `atlas`, `dark-matter-brown`, `osm`, `positron` from [ak-rex.com](https://ak-rex.com): open Custom OS Images and Software, then Misc. Software. Each zip holds `maps/STYLE/`, so unzip it into `~/.local/share/adsb-radar/`.
- **Detail for your area:** download a region from download.tiles.coalition.space and unzip it into `~/.local/share/adsb-radar/maps/STYLE/`.

When a zoom level is missing it stretches the deepest one it has, and fills gaps from the next coarser level. The credit for the style shows bottom right.

### Downloaded tiles

Online, any tile that comes on screen and isn't on disk is downloaded and saved in the same layout, so it's there offline next time. Only the tiles on screen are fetched, never whole areas.

- **No maps at all:** it makes `~/.local/share/adsb-radar/maps/osm/` and uses [OpenStreetMap](https://www.openstreetmap.org)'s tiles, drawn slightly darkened; the planes and the labels on the map have dark outlines so they stay readable. Nothing to set up.
- **Dark Matter and Positron:** CARTO's tiles need an API key, free for non-commercial use from https://carto.com/basemaps/apikey. Put it on the first line of `~/.local/share/adsb-radar/carto-key.txt` and the `dark-matter` and `positron` styles download too. The key is yours: don't ship it in a package.
- **Anything else**, and any tiles you unzipped yourself, is used as it is and never downloaded or changed.

Each downloaded tile gets a `.tag` file next to it (fetched, expires, ETag). An expired tile still shows and is checked again in the background, usually a "not changed" answer of a few bytes. CARTO tiles older than 30 days are removed, as CARTO's terms ask; their terms also rule out moving vehicles and aircraft, so use OSM or your own tiles on a uConsole in the car. Downloads only go into a folder you can write to, so with `--maps /usr/share/...` it just reads.

## Network feed

Both directions can be set from **Settings** at the top right of the panel, or with options. Settings has the feed-in field (tap it for an on-screen keyboard, or just type), a feed-out switch that shows this computer's address for the other receiver, and an About page. What you set there is saved in `~/.local/share/adsb-radar/settings` and used next time; together with your home, range and gain; `-b`, `-N`, `-H` and `-r` override them for one run.

**Feed in:** type an IP or host name and it finds the port, trying 30005 and then 30002; give `host:port` for anything else. It reads Beast and raw hex, told apart by the first bytes; a port sending something else (SBS on 30003, JSON) is reported and skipped. Sources: readsb, dump1090, the CrowPanel firmware or another adsb-radar. Those planes are added to the radar. With a dongle plugged in both are merged; without one it works as a remote display. The status line shows `+ Beast feed` or `Beast feed HOST port N Beast, N msg/s`, and Settings shows the same with what went wrong if it can't connect. It reconnects every 10 s if the feed drops.

**Feed out:** the switch in Settings (or `--net-out`) serves every message the dongle decodes, like dump1090:

| Port | Format |
|---|---|
| 30005 | Beast binary (12 MHz timestamp, signal level) |
| 30002 | Raw hex (`*8DA27A5C58B98316A0AD13D06010;`) |

Up to 8 programs can connect, for example `readsb --net-only --net-connector HOST,30005,beast_in` or `nc HOST 30002`. It's off by default so the app doesn't open ports on its own; if readsb or dump1090 already has them, Settings says so and it keeps trying. Messages that came in from a feed are never sent back out, so two receivers can feed each other without a loop.

## Plane details

| What | Where it comes from |
|---|---|
| Registration, type code, year, full type name, owner | [tar1090-db](https://github.com/wiedehopf/tar1090-db) `aircraft.csv.gz` (built from the [Mictronics](https://www.mictronics.de/aircraft-database/) database, about 650,000 aircraft, 9 MB). Downloaded to `~/.local/share/adsb-radar/` on the first run and again when it's more than 30 days old; `/usr/share/adsb-radar/aircraft.csv.gz` is used if there's none in your home. Looked up offline, in memory |
| Photo | [planespotters.net](https://www.planespotters.net) photo API (`api.planespotters.net/pub/photos/hex/ICAO`), the 420x280 thumbnail, credited to its photographer under the picture |

Live data on the card, updated every second; a `-` means the plane hasn't sent it:

| Field | What it is |
|---|---|
| ALT | Barometric altitude in feet and flight level |
| GPS | GPS altitude, from the GPS-position messages or the altitude difference in velocity messages |
| SPD | Ground speed in knots, mph and km/h |
| SQK | Squawk code. 7500, 7600, 7700 and the emergency status (medical, minimum fuel, no comms...) show in red with their meaning |
| DIST | Distance and bearing from the home position, or from the radar centre |
| POS | Latitude and longitude |
| V/S | Climb or descent rate in feet per minute, with an arrow |
| TRK | Track over the ground in degrees and compass point |
| HDG | Magnetic heading, and IAS or TAS, from the airspeed velocity messages (only sent when the plane has no GPS velocity, so usually `-`) |
| CAT | Aircraft category: Light, Small, Large, Heavy, Helicopter, Glider, Drone... |
| RSSI | Average signal strength in dBFS (0 is the loudest the dongle can measure) |
| SEEN | Seconds since the last message, and the message count |
| NAV | Autopilot settings when the plane sends them: selected altitude (rounded to 100 ft, it's sent in 32 ft steps), selected heading, QNH, and the active modes (AP, VNAV, ALT HOLD, APPROACH, LNAV, TCAS) |

Messages read for this: ADS-B identification (category), airborne position (baro and GPS altitude), velocity (ground speed, airspeed, heading, vertical rate, GPS altitude difference), aircraft status (squawk, emergency) and target state (autopilot), plus Mode S surveillance replies (DF4/5/20/21) for the squawk and altitude of planes already tracked. Those replies have no checksum of their own, so a reply is only used when its address matches a tracked plane, and a squawk only after it's been seen twice in a row.

- Lookups happen only when you tap a plane, one at a time, in the background, so the radar never stalls. The last 32 planes are kept in memory; photos are never written to disk.
- Planespotters wants a contact in the User-Agent, so every request says `adsb-radar/0.9 (+https://github.com/ak-rex)`.
- No route (origin and destination): the only free source found, hexdb.io, needs a paid plan for any published app.
- The owner is the registered owner from the database, which for airliners is often a bank or leasing trust rather than the airline.
- Privacy: tapping a plane tells planespotters.net which aircraft you're receiving, and map downloads tell OpenStreetMap or CARTO which area you're looking at; both hint at roughly where you are. `--offline` stops every internet request (an already downloaded database and tiles are still used); a `--beast-in` feed on your own network still works.

## Permissions

- **The dongle:** `librtlsdr0`'s udev rules give the `plugdev` group access, and librtlsdr unloads the DVB-T TV driver from the dongle by itself, so no blacklist is needed. "no permission" on screen means the user isn't in `plugdev`.
- **Fullscreen:** the `video` group for `/dev/fb0` and the `input` group for touch, mouse and keyboard.

## Building

LVGL is bundled in `lvgl/` (the same copy as [firstboot-wizard](https://github.com/ak-rex/Small-C-Projects/tree/main/firstboot-wizard); see `lvgl/VENDORED.txt`). The settings are in `lv_conf.h`: fbdev, evdev and SDL drivers, LodePNG, stdio file access (`S:`), a 12 MB image cache, Montserrat 12-48. It also needs the development files for librtlsdr, SDL2, libcurl, libjpeg and zlib. Photos are decoded with libjpeg because planespotters serves progressive JPEGs, which LVGL's built-in decoder can't read.

```sh
git clone https://github.com/ak-rex/adsb-radar.git
cd adsb-radar
sudo apt install gcc-aarch64-linux-gnu librtlsdr-dev libsdl2-dev libcurl4-openssl-dev libjpeg62-turbo-dev zlib1g-dev
# to cross-compile, the same -dev packages with :arm64
make -j$(nproc)              # arm64 (aarch64-linux-gnu-gcc) -> build/aarch64-linux-gnu/adsb-radar
make -j$(nproc) CC=gcc       # native: x86 PC, or on the device itself
make test                    # decoder and Beast codec tests
make clean
```

Each compiler gets its own folder under `build/`. Extra include and library paths go in `CPPFLAGS` and `LDFLAGS`. The binary needs glibc 2.38 or newer (Debian trixie, Ubuntu 24.04).

## Building the .deb

```sh
# 1. compile and put the binary in the package tree
make -j$(nproc)
install -m 755 build/aarch64-linux-gnu/adsb-radar adsb-radar/usr/bin/adsb-radar

# 2. copy the tree without the git placeholder, then build
rsync -a --delete --exclude=.gitkeep adsb-radar/ /tmp/adsb-radar/
dpkg-deb --root-owner-group --build /tmp/adsb-radar adsb-radar.deb
```

`usr/share/adsb-radar/maps/` holds only `.gitkeep`, so git keeps the empty folder. dpkg-deb can't leave a file out, so the deb is built from a copy without it; the package then installs an empty `/usr/share/adsb-radar/maps` for map styles.

For x86, build with `CC=gcc`, install `build/x86_64-linux-gnu/adsb-radar` instead and set `Architecture: amd64` in `adsb-radar/DEBIAN/control`. Install with `sudo apt install ./adsb-radar.deb` (it pulls in `librtlsdr0`, `libsdl2-2.0-0`, `libcurl4t64`, `libjpeg62-turbo` and `zlib1g`). It adds **ADS-B Radar** with its radar icon to the desktop menu under Accessories.

## Releases

`.github/workflows/release.yml` builds the debs on GitHub. Push a tag named after the version (`v1.0` for `VERSION := 1.0`) and it builds natively on an x86 and an arm64 runner inside Debian trixie, runs the tests, packages both the same way as above and publishes a release with `adsb-radar-amd64.deb` and `adsb-radar-arm64.deb`, using the top changelog entry as the notes. It stops if the tag, the Makefile and `DEBIAN/control` don't agree. Running it by hand from the Actions tab builds both debs as artifacts without making a release.

```sh
git tag v1.0
git push origin v1.0
```

## Files

| File | What it is |
|---|---|
| `src/main.c` | Options, the receiver thread (librtlsdr, 2 MS/s, waits for and reopens the dongle), gain, demo traffic, the LVGL loop |
| `src/ui.c` | The radar and panel: layout, map tiles, markers, table, buttons, tap a plane, the details card (the same file as the CrowPanel firmware's) |
| `src/details.c` | Plane details: downloads and loads the aircraft database, fetches and decodes photos in a background thread, 32-plane cache |
| `src/tiles.c` | Map tile downloads (OpenStreetMap, CARTO with a key), expiry and re-checks |
| `src/beast.c` | Network feed: in (client, tries 30005 then 30002) and out (Beast on 30005, raw on 30002), both changeable while it runs |
| `src/settings_ui.c` | The Settings and About screens (from the CrowPanel firmware, plus the home button) |
| `src/logo.c` | The AK-Rex logo for About, the PNG as a C array |
| `src/beast_codec.c` | Beast and raw encoding, and the feed reader (Beast or raw, told apart by the first bytes), shared with the CrowPanel firmware |
| `src/display.c` | SDL window, or fbdev + evdev fullscreen with console rotation; mice and keyboards (keys for the radar and for typing in Settings) |
| `src/adsb.c` | The decoder from the CrowPanel firmware, plus category, GPS altitude, airspeed and heading, squawk and emergency, autopilot targets, Mode S replies and signal strength |
| `tests/adsb_test.c` | Decoder test |
| `tests/beast_test.c` | Beast codec test: escaping, split reads, resync after junk, raw output, telling Beast/raw/SBS apart, raw and mlat lines |
| `screenshot.png` | The picture at the top of this README: the 1024x600 window with simulated traffic over New York and one plane's details card |
| `adsb-radar/` | Package tree: control, binary, menu entry, empty maps folder, icon (SVG plus 48 and 256 px PNGs in `usr/share/icons/hicolor`), the Cardputer Zero's APPLaunch entry and 100 px icon (`usr/share/APPLaunch`), man page, changelog, copyright |

## Licence

GPL-2.0, see [LICENSE](LICENSE). It links librtlsdr (GPL-2+), so the program as shipped is GPL-2+. LVGL is MIT.
