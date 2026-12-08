# ESP32-S3 BLE Telemetry Receiver

An Arduino sketch for the ESP32-S3-DevKitC that passively scans for Bluetooth Low Energy (BLE) manufacturer-specific telemetry packets (`Company ID: 0x3027`), decodes position and velocity data for up to 8 concurrent radiosondes/trackers, prints formatted telemetry to Serial, and provides visual status feedback via the onboard RGB LED. Questions or comments? [Email me](mailto:gregg@invisiblemountainllc.com)

---

## Features

- **Passive BLE Scanning:** Listens continuously (99 ms window / 100 ms interval) for 29-byte manufacturer data payloads matching Company ID `0x3027` (2-byte ID + 27-byte `TelemetryPacket`).
- **Multi-Sonde Tracking & Deduplication:** Tracks up to **8** simultaneous callsigns (`MAX_TRACKED_SONDES`) using an LRU-style eviction slot when full.
  - Filters out rapid burst duplicates (`< 7s` with identical timestamp, latitude, and longitude).
  - Accepts cached/repeated payloads when operating in slow-update mode (`>= 7s` interval).
- **Onboard RGB LED Status Indicator:**
  - **Startup Self-Test:** Cycles **Blue → Amber → Red** (250 ms each) on boot.
  - **Blue Flash (200 ms):** Normal telemetry packet received (`< 7s` since last unique packet).
  - **Amber Flash (200 ms):** Slow-mode telemetry packet received (`>= 7s` interval or first packet heard `>= 7s` after boot).
  - **Red Flash (200 ms every 2s):** Signal loss alert triggered after **60 seconds** without any `0x3027` packets. Automatically times out and turns off after **1 hour** to save power until a new packet arrives.
- **Human-Readable Serial Output:** Converts raw fixed-point telemetry into decimal degrees, feet, degrees heading, and feet/minute climb/ground speeds at `115200` baud.

---

## Hardware Requirements

- **Board:** ESP32-S3 development board with an onboard addressable RGB LED (`RGB_BUILTIN` defined in the ESP32 Arduino core, such as ESP32-S3-DevKitC-1).
- **USB Cable:** Data-capable USB cable for flashing and Serial Monitor output.

---

## Packet Structure (`0x3027`)

The receiver expects a **29-byte** BLE Manufacturer Specific Data field:
- **Bytes 0–1:** Company Identifier (`0x3027`, little-endian)
- **Bytes 2–28:** Packed 27-byte `TelemetryPacket` struct:

| Field | Type | Size | Scaling / Notes |
| :--- | :--- | :--- | :--- |
| `callsign` | `char[9]` | 9 B | Null-terminated callsign identifier |
| `latitude` | `int32_t` | 4 B | Degrees × `1,000,000` |
| `longitude` | `int32_t` | 4 B | Degrees × `1,000,000` |
| `altitude` | `uint16_t` | 2 B | Meters (converted to feet in output: `× 3.28084`) |
| `speed` | `uint16_t` | 2 B | Scaled by `÷ 100.0` |
| `heading` | `uint8_t` | 1 B | Binary angle (`× 360.0 / 256.0` degrees) |
| `sec_of_day` | `uint16_t` | 2 B | UTC/Day seconds (`0–86399`, formatted as `HH:MM:SS`) |
| `vel_v` | `int16_t` | 2 B | Vertical velocity (`196.85 × (vel_v / 100.0)` ft/min) |
| `vel_h` | `uint8_t` | 1 B | Horizontal velocity (`196.85 × (vel_h / 2.0)` ft/min) |

---

## Getting Started

### 1. Software Setup
1. Install the **Arduino IDE** (v2.x recommended).
2. Install the **esp32** board package by Espressif Systems via **Boards Manager** (v3.x+ recommended for `rgbLedWrite` support).
3. No external third-party libraries are required—`BLEDevice.h`, `BLEScan.h`, and `BLEAdvertisedDevice.h` are built into the ESP32 Arduino core.

### 2. Board Configuration
In **Tools**, select your ESP32-S3 board (e.g., **ESP32S3 Dev Module**) and verify:
- **USB CDC On Boot:** `Enabled` (if connecting via the native ESP32-S3 USB port for Serial output)
- **Partition Scheme:** Default or `Huge APP` (BLE stack requires sufficient flash space)

### 3. Build & Flash
1. Open the `.ino` sketch in the Arduino IDE.
2. Select the correct COM/tty port and click **Upload**.
3. Open the **Serial Monitor** at **115200 baud**.

---

## Example Serial Output

```text
Initializing ESP32-S3 BLE Telemetry Receiver...
Scanning continuously for 0x3027 telemetry frames...
RX [S1234567 @ 18:42:10] (dt: 1012 ms, RSSI: -68 dBm) -> Lat: 43.615000, Lon: -116.202300, Alt: 12450 ft, Spd: 14.25, Hdg: 274.2°, VelV: -984.25 ft/min, VelH: 1574.8 ft/min
RX [S1234567 @ 18:42:18] [SLOW] (dt: 8004 ms, RSSI: -74 dBm) -> Lat: 43.614820, Lon: -116.203100, Alt: 12310 ft, Spd: 13.80, Hdg: 271.4°, VelV: -1023.62 ft/min, VelH: 1476.4 ft/min
WARNING: No 0x3027 BLE packets received for 60s (Signal Lost).
INFO: 0x3027 BLE packet stream resumed.
```

---

## Configuration Constants

You can tune timing, tracking capacity, and LED brightness at the top of the sketch:

```cpp
// Timing thresholds
const unsigned long LED_FLASH_DURATION_MS     = 200;     // LED pulse width (ms)
const unsigned long SLOW_MODE_THRESHOLD_MS    = 7000;    // Interval >= 7s triggers Amber
const unsigned long PACKET_LOSS_TIMEOUT_MS    = 60000;   // 60s timeout triggers Red alert
const unsigned long RED_FLASH_INTERVAL_MS     = 2000;    // Red alert flash cadence
const unsigned long RED_ALERT_MAX_DURATION_MS = 3600000; // Stop Red alert after 1 hour

// Low-glare LED brightness (0–255)
const uint8_t LED_BLUE_B  = 3;
const uint8_t LED_AMBER_R = 3;
const uint8_t LED_AMBER_G = 2;
const uint8_t LED_RED_R   = 3;

// BLE & Sonde tracking
const uint16_t TARGET_COMPANY_ID  = 0x3027;
const size_t   MAX_TRACKED_SONDES = 8;
```
---

## License

This project is licensed under the **MIT License** — see the [LICENSE](LICENSE) file for details.

