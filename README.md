# Zectrix Note4 E-Ink Weather Station & Clock

Battery-powered **4.2" (400×300 B&W) e-paper weather station, clock, and forecast display** built with **ESP-IDF 5.4+** (`v1.4`) for the [Zectrix Note4 Developer Kit](https://www.zectrix.com/en/note4-developer-kit.html) (ESP32-S3).

The Note4 spends >99% of its time in deep sleep, waking on its onboard **PCF8563 RTC** to perform flicker-free 1bpp partial clock updates, and syncing periodically over **ESP-NOW** with an always-on ESP32 bridge running **ESPHome** connected to **Home Assistant**.

![Zectrix Note4 mounted on the wall](docs/images/wall_mounted.png)

---

## Display Gallery

All previews below are rendered directly from the C++ firmware UI engine, upscaled 2× (`800×600`) with nearest-neighbor sampling.

| Main Screen (Day) | Main Screen (Winter Night / Low Battery) |
| :---: | :---: |
| <img src="docs/images/main_sunny.png" alt="Main screen daytime" width="400"> | <img src="docs/images/main_winter_night.png" alt="Main screen winter night" width="400"> |

| Forecast Screen (5 Hourly + 3 Daily) | Wi-Fi Push OTA Mode |
| :---: | :---: |
| <img src="docs/images/forecast.png" alt="Forecast screen" width="400"> | <img src="docs/images/ota_mode.png" alt="OTA mode screen" width="400"> |

| Away Mode |
| :---: |
| <img src="docs/images/away_mode.png" alt="Away mode screen" width="400"> |

### Design Highlights
- **Home & Garden layout:** House silhouette frames indoor temperature & humidity; tree silhouette frames outdoor temperature, humidity, and bold `Feels` line (hidden automatically when equal to actual temperature, shifting outdoor values down to align with indoor).
- **Top status bar:** Date + next **sunrise/sunset** icon & time on the left; optional `[NIGHT]` badge, last sync time (`↻ HH:MM` / `NO SYNC`), and battery icon + percentage on the right.
- **Frameless wind readout:** `15 px` DemiBold speed in `kph` with cardinal direction (`N`/`NE`/`SE`/etc.); automatically expands to `speed/gust kph` when gusts are `≥ 15 kph` and at least `5 kph` above sustained wind.
- **Optical centering:** Large temperatures center on the digits (excluding the trailing `°`), paired with vertically centered `:` and `-` glyphs in the hero clock.

---

## Communication & Architecture

Instead of connecting the battery-powered display directly to Wi-Fi on every wake, the Note4 uses a single lightweight **ESP-NOW** packet exchange with an always-on ESP32 bridge (e.g. an ESP32-C3 already running ESPHome). Wi-Fi is only powered on during **Push OTA** updates.

```mermaid
flowchart LR
    HA["Home Assistant\n(Sensors, Weather, Sun,\nForecast Template, OTA Switch)"]
    C3["ESP32 Bridge\n(ESPHome 2025.8+,\nespnow: + Native API)"]
    N4["Zectrix Note4\n(ESP32-S3, Deep Sleep >99%)"]
    DEV["Developer Machine\n(make ota / curl)"]

    HA <-->|"ESPHome Native API\n(Wi-Fi)"| C3
    N4 -->|"ESP-NOW v4 SyncRequest (14 B)\nBat V/%, Charge, FW, CRC16"| C3
    C3 -->|"ESP-NOW v4 SyncResponse (67 B)\nTime, Sensors, Wind, Sun, Forecast, OTA Flag"| N4
    DEV -.->|"Wi-Fi HTTP POST /ota\n(only in OTA Mode)"| N4
```

### Protocol v4 (Packed Binary, Little-Endian, CRC16-CCITT)
- **Magic / Version:** `0x5A34`, version `4`.
- **Reliability:** The Note4 transmits at `20 dBm` with up to **5 attempts** (`250 ms` timeout). The ESPHome bridge caches `(seq, cmd_flags)` for `5 s` so retried packets never accidentally clear a pending `kCmdEnterOta` flag if the first reply is dropped.
- **No dynamic discovery:** Both devices operate on your AP's locked 2.4 GHz Wi-Fi channel so no channel scanning is needed on wake.

#### `SyncRequest` — Note4 → Bridge (`14 bytes`)
| Offset | Size | Field | Description |
| ---: | ---: | :--- | :--- |
| `0` | 2 | `magic` | `0x5A34` |
| `2` | 1 | `version` | `4` |
| `3` | 1 | `seq` | Rolling sequence number (retry deduplication key) |
| `4` | 2 | `battery_mv` | Battery voltage in mV |
| `6` | 1 | `battery_pct` | Estimated state of charge (`0..100`) |
| `7` | 1 | `charge_flags` | Bit 0: USB present, 1: charging, 2: full, 3: battery valid |
| `8` | 1 | `wake_reason` | `0` cold boot, `1` periodic, `2` button sync, `3` timer fallback, `4` button away |
| `9` | 1 | `error_flags` | Reserved diagnostic flags |
| `10` | 2 | `fw_version_major_minor` | `(major << 8) \| minor` |
| `12` | 2 | `crc16` | CRC16-CCITT (`0xFFFF`, poly `0x1021`) over bytes `0..11` |

#### `SyncResponse` — Bridge → Note4 (`67 bytes`)
| Offset | Size | Field | Description |
| ---: | ---: | :--- | :--- |
| `0` | 2 | `magic` | `0x5A34` |
| `2` | 1 | `version` | `4` |
| `3` | 1 | `seq` | Echoed from `SyncRequest` |
| `4` | 1 | `cmd_flags` | Bit 0: `kCmdEnterOta`, bit 1: `kCmdEnterAway`, bit 2: night mode |
| `5` | 1 | `weather_code` | Mapped weather icon ID (`0..11`) |
| `6` | 1 | `sync_interval_min` | Daytime sync interval (minutes, from HA `number`) |
| `7` | 1 | `night_clock_interval_min` | Nighttime clock interval (`60` min) |
| `8` | 4 | `unix_epoch` | Current UTC epoch |
| `12` | 2 | `tz_offset_min` | Local UTC offset in minutes (handles DST automatically) |
| `14` | 4 | `indoor_temp_x10`, `indoor_hum_x10` | Signed `i16` °C×10 (`INT16_MIN` invalid), `u16` %×10 |
| `18` | 4 | `outdoor_temp_x10`, `outdoor_hum_x10` | Signed `i16` °C×10, `u16` %×10 |
| `22` | 2 | `feels_like_x10` | Signed `i16` °C×10 |
| `24` | 4 | `wind_speed_kmh`, `wind_gust_kmh`, `wind_dir_deg` | `u8` km/h, `u8` km/h (`0xFF` invalid), `u16` 0..359° (10 min avg) |
| `28` | 20 | `hourly[5]` | 5 × `4 B`: `{hour, weather_code, temp_c, precip_prob_pct}` |
| `48` | 15 | `daily[3]` | 3 × `5 B`: `{weekday, weather_code, temp_high_c, temp_low_c, precip_prob_pct}` |
| `63` | 2 | `next_sun_packed` | Bit 15: `1` = sunrise / `0` = sunset; bits `0..10`: local min since midnight |
| `65` | 2 | `crc16` | CRC16-CCITT over bytes `0..64` |

### Sleep Schedule & Power Design
- **Daytime (`06:00–00:00`):** Wakes every **1 min** (radio OFF) for a partial 1bpp clock refresh; runs an **ESP-NOW sync every 30 min** (configurable in HA) followed by a full 1bpp refresh and PCF8563 RTC sync.
- **Nighttime (`00:00–06:00`):** Wakes every **60 min** for a partial clock refresh with no ESP-NOW sync.
- **Estimated battery life:** Based on a week of real-world usage with this setup, expected battery life is approximately **2–3 months** per charge.
- **Partial refresh across deep sleep:** `zectrix_epd_restore_shadow_1bpp()` restores the SSD2683 driver's 15 KB shadow buffer from `RTC_DATA_ATTR` state (~2 ms), allowing 1-minute updates to `kClockPartialRect = {16, 40, 232, 120}` without flashing the panel.
- **Zero-leakage rails & RTC pull-ups:** `GPIO17` (`VBAT_LATCH`) stays held `HIGH`; `GPIO42` (shared audio/I2C rail) and `GPIO21` (NFC) are driven `LOW` in deep sleep and pulsed on only during PCF8563 I2C access (`I2cPowerGuard`). RTC pull-ups keep `GPIO5` (`RTC_INT`) and `GPIO0` (`OK`) from floating `LOW`.
- **Fast wakes:** `CONFIG_SPIRAM_MEMTEST=n` skips the 8 MB PSRAM memtest on wake, reducing boot overhead to ~150–200 ms.

---

## Controls

### `OK` Button (`GPIO0`)
| Press / Hold | LED Feedback (`GPIO3`) | Action |
| :--- | :--- | :--- |
| **Short press (`< 1 s`)** | None | Toggle **Main ↔ Forecast** screen (radio OFF; Forecast auto-returns after **30 s**) |
| **Medium hold (`1–3 s`)** | Turns steady **ON** at 1 s | Release to force immediate **ESP-NOW sync** + full refresh |
| **Long hold (`≥ 3 s`)** | Blinks **3× fast** at 3 s | Enter **Wi-Fi Push OTA** mode |
| **Press during OTA (`≥ 200 ms`)** | Turns OFF | Cancel OTA mode and return to deep sleep |
| **Single press in Away Mode** | None | Exit Away Mode, run immediate ESP-NOW sync, and redraw Main screen |

### `DOWN` Button (`GPIO18`)
| Press / Hold | LED Feedback (`GPIO3`) | Action |
| :--- | :--- | :--- |
| **Long hold (`≥ 2 s`)** | ON at 1 s, blinks **2× fast** at 2 s | Final ESP-NOW sync (turns `Away Active` ON), draw Away screen, enter indefinite deep sleep (no refreshes) |

---

## Home Assistant Integration

The ESPHome bridge exposes these entities to Home Assistant:

| Entity | Type | Description |
| :--- | :--- | :--- |
| `Battery Voltage` | `sensor` (`V`) | Note4 battery voltage at last sync |
| `Battery Level` | `sensor` (`%`) | Estimated SoC (holds resting value while actively charging) |
| `Charging` | `binary_sensor` | Active battery charging flag |
| `USB Power` | `binary_sensor` | USB-C cable connected |
| `ESP-NOW RSSI` | `sensor` (`dBm`) | Signal strength of last `SyncRequest` |
| `Firmware` | `text_sensor` | Reported Note4 firmware version (e.g. `v1.4`) |
| `Last Update` | `text_sensor` (`timestamp`) | UTC ISO-8601 timestamp of the last successful ESP-NOW sync |
| `OTA Active` | `binary_sensor` | Turns `ON` for 5 min when remote OTA is delivered |
| `Away Active` | `binary_sensor` | Turns `ON` when Away Mode activates on device; `OFF` on resume sync |
| `Wi-Fi OTA Mode` | `switch` | Queues OTA mode for the next ESP-NOW sync (auto-turns `OFF` on send) |
| `Away Mode` | `switch` | Queues Away Mode for the next ESP-NOW sync (auto-turns `OFF` on send) |
| `Sync Interval` | `number` (`min`) | Daytime ESP-NOW sync interval (`5..120`, default `30`) |

#### Home Assistant Screenshot

![Home Assistant entities](docs/images/home_assistant_entities.png)

### Optional: Telegram Notification When Remote OTA Activates
Because turning on `Wi-Fi OTA Mode` takes effect on the next sync (up to 30 min later), you can trigger a notification when `OTA Active` switches to `ON`:

```yaml
alias: "Zectrix Note4 - OTA Mode Notification"
trigger:
  - trigger: state
    entity_id: binary_sensor.<bridge>_zectrix_note4_ota_active
    to: "on"
action:
  - delay: "00:00:05"
  - action: notify.<your_notifier>
    data:
      message: "Zectrix Note4 entered Wi-Fi OTA mode (5 min window)."
```

---

## Setup & Flashing

### 1. Build Environment (ESP-IDF v5.4.1)
On macOS (prepend Homebrew Python 3.11 so ESP-IDF does not pick up system Python 3.9):
```bash
brew install cmake ninja dfu-util ccache python@3.11
mkdir -p ~/esp && cd ~/esp
git clone -b v5.4.1 --recursive https://github.com/espressif/esp-idf.git
cd ~/esp/esp-idf
export PATH="/opt/homebrew/opt/python@3.11/libexec/bin:$PATH"
./install.sh esp32s3
```

Add an alias to your `~/.zshrc`:
```bash
alias get_idf='export PATH="/opt/homebrew/opt/python@3.11/libexec/bin:$PATH" && source ~/esp/esp-idf/export.sh'
```

### 2. Configure the Note4 Firmware
Run `get_idf` in your terminal, then configure your Wi-Fi credentials, bridge MAC, and locked 2.4 GHz channel:
```bash
make menuconfig
```
Under **Zectrix Weather Station**, configure your Wi-Fi, ESP-NOW bridge, and schedule options:

| Option (`CONFIG_ZECTRIX_*`) | Default | Description |
| :--- | :--- | :--- |
| `WIFI_SSID` | `"MyWiFi"` | Wi-Fi SSID (used only during Push OTA mode) |
| `WIFI_PASSWORD` | `"MyPassword"` | Wi-Fi password (used only during Push OTA mode) |
| `ESPNOW_PEER_MAC` | `"AA:BB:CC:DD:EE:FF"` | `WIFI_STA` MAC of your ESPHome ESP-NOW bridge |
| `ESPNOW_CHANNEL` | `6` | Locked 2.4 GHz Wi-Fi / ESP-NOW channel (`1–13`) |
| `SYNC_INTERVAL_MIN` | `30` | Daytime ESP-NOW sync interval in minutes (`5–240`) |
| `NIGHT_SYNC_INTERVAL_MIN` | `0` | Nighttime ESP-NOW sync interval in minutes (`0` = disabled, `0–240`) |
| `NIGHT_START_HOUR` | `0` | Night mode start hour (`0–23`, default midnight) |
| `NIGHT_END_HOUR` | `6` | Night mode end hour (`0–23`, default 06:00) |
| `NIGHT_CLOCK_INTERVAL_MIN` | `60` | Nighttime clock update interval in minutes (`1–60`) |
| `FULL_REFRESH_EVERY_PARTIALS` | `60` | Full display refresh every N partial clock updates (`10–240`) |
| `OTA_TIMEOUT_SEC` | `300` | OTA Wi-Fi inactivity timeout in seconds (`60–1800`) |
| `MDNS_HOSTNAME` | `"zectrix-weather"` | mDNS hostname in OTA mode (`<host>.local`) |

*(Avoid running `idf.py set-target esp32s3` after configuring, as it resets `sdkconfig`. `make build` runs it automatically only when `sdkconfig` is missing.)*

### 3. Build & Initial USB-C Flash
```bash
make build
make flash PORT=/dev/cu.usbmodemXXXX
make monitor PORT=/dev/cu.usbmodemXXXX
```
Copy the Note4's `WIFI_STA` MAC printed on boot (`wifi:mode : sta (XX:XX:XX:XX:XX:XX)`).

### 4. Home Assistant Forecast Template
Copy [ha/forecast_template.yaml](ha/forecast_template.yaml) into your Home Assistant `configuration.yaml` (under `template:`), then reload **Template Entities** (or restart Home Assistant). It polls `weather.openweathermap` every 30 min and publishes `sensor.zectrix_forecast_data`.

### 5. ESPHome Bridge Package
1. Copy [esphome/zectrix_bridge.example.yaml](esphome/zectrix_bridge.example.yaml) to `/config/esphome/packages/zectrix_bridge.yaml` *(using `packages/` prevents ESPHome Device Builder from listing it as a separate device)*.
2. Edit the Home Assistant entity IDs (`sensor.indoor_temperature`, `sensor.outdoor_temperature`, wind sensors, etc.) to match your setup.
3. Include it in your always-on ESP32 bridge YAML:
   ```yaml
   substitutions:
     zectrix_note4_mac: "XX:XX:XX:XX:XX:XX"

   packages:
     zectrix_bridge: !include packages/zectrix_bridge.yaml
   ```
4. Validate and flash your bridge node.

*(Tip: `esphome/zectrix_bridge.yaml` is `.gitignore`d so you can safely keep your personal entity IDs local.)*

---

## Over-the-Air (Push OTA) Updates

1. Enable **Zectrix Note4 Wi-Fi OTA Mode** in Home Assistant (takes effect on next sync), **or** hold the front **`OK` button** for `≥ 3 s` (wait for 3× fast LED blink).
2. Wait for the screen to show `http://zectrix-weather.local/ota` and the assigned IP address.
3. Build and upload:
   ```bash
   make build
   make ota
   # or target the IP directly (-H "Expect:" prevents curl 100-continue delay):
   curl --fail --progress-bar -H "Expect:" --data-binary @build/zectrix_weather.bin http://<DEVICE_IP>/ota
   ```
   *(If no upload begins within 5 minutes, or if you press `OK`, the Note4 exits Wi-Fi and returns to deep sleep.)*

### USB-C Monitoring While Deep Sleep Is Active
Because the ESP32-S3 uses its native USB-Serial/JTAG peripheral, `/dev/cu.usbmodem*` drops whenever the chip enters deep sleep:
- **Normal updates:** Use `make ota`.
- **Serial monitor:** Run `make monitor PORT=/dev/cu.usbmodemXXXX` and press `OK` (or wait for the next wake).
- **USB-C recovery flash:** Hold `OK` (`GPIO0`) while pressing reset or plugging in USB-C to stay in ROM download mode, then run `make flash`.

---

## Host Simulator & Unit Tests (No Hardware Needed)

```bash
make assets   # Regenerate 1bpp fonts, icons, and scene art headers
make test     # Run CRC16, Protocol v4, scheduler, and partial-rect unit tests
make sim      # Render 400x300 preview PNGs into sim/output/
```

Pass a second directory to `python3 sim/to_png.py sim/output <export_dir>` to export 2× nearest-neighbor (`800×600`) copies.

---

## Repository Layout

```text
CMakeLists.txt / partitions.csv / sdkconfig.defaults / Makefile
components/zectrix_epd/            SSD2683 1bpp/4bpp EPD driver (+ restore_shadow_1bpp)
components/zectrix_power/          VBAT latch, I2C rail guard, ADC battery, PCF8563 RTC, OK button
components/zectrix_protocol/       Packed binary Protocol v4 + CRC16-CCITT
components/zectrix_ui/             400x300 1bpp renderer + generated font/icon headers
docs/images/                       README screenshots & hardware photo
esphome/zectrix_bridge.example.yaml ESPHome bridge package template (zectrix_bridge.yaml is gitignored)
ha/forecast_template.yaml          Home Assistant trigger template for OpenWeatherMap forecasts
main/                              ESP-IDF app, sleep scheduler, ESP-NOW sync, Push OTA server
sim/                               Host C++ UI simulator, PNG converter, and unit tests
tools/generate_assets.py           Pillow-based font, icon, and scene art generator
```

---

## Troubleshooting

- **Wake cause codes (`boot wake_cause=...`):** `0` = cold boot/reset, `2` = `EXT0` (PCF8563 RTC alarm), `3` = `EXT1` (button), `4` = internal timer fallback.
- **Battery reads `4.17 V / 100%` on USB-C:** Normal during constant-voltage charging; resting voltage settles once unplugged.
- **Weak ESP-NOW signal (`ESP-NOW RSSI`):** Better than `-75 dBm` is ideal; `-75` to `-85 dBm` works reliably with 5× retries. Avoid mounting the Note4's magnetic back directly onto large steel surfaces (e.g. a fridge) if RSSI drops below `-85 dBm`.
- **ESP-NOW sync fails completely:** Double-check both MAC addresses (`menuconfig` on Note4 and `zectrix_note4_mac` in ESPHome) and verify the locked 2.4 GHz channel matches your access point.

---

## Credits & License

- Built on the **`zectrix_epd`** driver from [itopinion/zectrix-note4-epd-demo](https://github.com/itopinion/zectrix-note4-epd-demo) (MIT License, Zectrix Lab), extended with `zectrix_epd_restore_shadow_1bpp()` for deep-sleep partial clock updates.
- Project license: [MIT](LICENSE).
