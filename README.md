# ESP32-S3 BLE Radiosonde Telemetry Receiver

An Arduino sketch for the **ESP32-S3** that passively scans for custom Bluetooth Low Energy (BLE) manufacturer advertising packets carrying radiosonde telemetry, deduplicates repeated frames, converts units to imperial measurements, and outputs formatted telemetry logs over Serial.

---

## Features

* **Passive BLE Scanning:** Listens for 29-byte BLE Manufacturer Specific Data payloads matching Company ID `0x3027` without initiating connections.
* **Compact Binary Decoding:** Unpacks a tightly packed 27-byte telemetry struct (`=9siiHHBHhB`) containing callsign, GPS coordinates, altitude, speed, heading, timestamp, and vertical/horizontal velocities.
* **Multi-Sonde Deduplication:** Tracks up to 8 concurrent radiosondes in memory using an LRU-style cache so repeated advertisements of the same telemetry frame are filtered out.
* **Unit Conversion:** Automatically converts incoming metric telemetry to imperial units (feet and ft/min) for Serial Monitor output.

---

## Packet Specification (`0x3027`)

The receiver expects a **29-byte** Manufacturer Data payload consisting of a 2-byte Little-Endian Company ID (`0x27, 0x30` → `0x3027`) followed by a 27-byte packed payload:

| Field | Type | Size | Struct Format | Scaling / Description |
| :--- | :--- | :--- | :--- | :--- |
| `companyId` | `uint16_t` | 2 B | `<H` | Must equal `0x3027` |
| `callsign` | `char[9]` | 9 B | `9s` | Up to 8 characters + null terminator |
| `latitude` | `int32_t` | 4 B | `i` | Degrees × 1,000,000 |
| `longitude` | `int32_t` | 4 B | `i` | Degrees × 1,000,000 |
| `altitude` | `uint16_t` | 2 B | `H` | Altitude in meters (`0–65535`), converted to feet |
| `speed` | `uint16_t` | 2 B | `H` | Speed × 100 |
| `heading` | `uint8_t` | 1 B | `B` | Heading mapped `0–255` → `0–360°` |
| `sec_of_day`| `uint16_t` | 2 B | `H` | Seconds since midnight (`0–86399`), formatted as `HH:MM:SS` |
| `vel_v` | `int16_t` | 2 B | `h` | Vertical velocity × 100 (m/s), converted to `ft/min` |
| `vel_h` | `uint8_t` | 1 B | `B` | Horizontal velocity × 2 (`0.5 m/s` steps), converted to `ft/min` |

---

## Hardware & Software Requirements

* **Board:** ESP32-S3 (or compatible ESP32 board with BLE support)
* **IDE:** Arduino IDE 2.x (or Arduino CLI)
* **Board Core:** `esp32` by Espressif Systems (includes built-in `BLEDevice`, `BLEScan`, and `BLEAdvertisedDevice` libraries)

---

## Setup & Usage

1. **Clone or open the sketch** in the Arduino IDE (ensure the folder name matches the `.ino` filename).
2. **Select your board:** Go to **Tools > Board > esp32** and select your ESP32-S3 board model.
3. **Upload the code** to your microcontroller.
4. **Open the Serial Monitor** and set the baud rate to **`115200`**.

### Example Serial Output

```text
Initializing ESP32-S3 BLE Telemetry Receiver (Deduplicated)...
Scanning for new 0x3027 telemetry frames...
RX [S1234567 @ 14:22:05] (RSSI: -68 dBm) -> Lat: 43.615021, Lon: -116.202316, Alt: 12450ft, Spd: 18.42, Hdg: 142.0°, VelV: -984.25 ft/min, VelH: 3641.7 ft/min
```

---

## Configuration Notes

* **Tracked Sonde Limit:** Adjust `MAX_TRACKED_SONDES` (default: `8`) to increase or decrease the number of simultaneous callsigns cached for deduplication.
* **Scan Window:** The scan interval is set to `100 ms` with a `99 ms` window (`setActiveScan(false)`) for near-continuous passive listening.
* **Data Overflow Note:** Because `altitude` is stored as a `uint16_t` before multiplying by `3.28084`, altitudes above ~19,975 meters (~65,535 feet) will overflow a 16-bit integer unless cast to `uint32_t` prior to unit conversion.
