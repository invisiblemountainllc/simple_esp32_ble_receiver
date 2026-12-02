#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

// ==========================================
// 0. RGB LED & Slow-Mode Configuration
// ==========================================
// Note: Most ESP32-S3 DevKits define RGB_BUILTIN (usually GPIO 48 or 38).
// If your board uses a different pin or fails to compile, uncomment and set the pin manually:
// #define RGB_BUILTIN 48

const unsigned long LED_FLASH_DURATION_MS = 120;   // Brief, clean flash duration
const unsigned long SLOW_MODE_THRESHOLD_MS = 7000; // Interval >= 7s triggers amber (~10s slow mode)

// Soft brightness (~10% level)
const uint8_t LED_BLUE_B = 25;
const uint8_t LED_AMBER_R = 25;
const uint8_t LED_AMBER_G = 10;

enum FlashColor {
  FLASH_NONE = 0,
  FLASH_BLUE,
  FLASH_AMBER
};

volatile FlashColor pendingFlash = FLASH_NONE;
unsigned long lastPacketRxMs = 0;
unsigned long ledOffTimeMs = 0;
bool ledIsOn = false;

// ==========================================
// 1. 27-Byte Tight-Packed Struct (=9siiHHBHhB)
// ==========================================
#pragma pack(push, 1)
struct TelemetryPacket {
  char callsign[9];      // 9s : callsign (up to 8 chars + null terminator)
  int32_t latitude;      // i  : latitude * 1,000,000
  int32_t longitude;     // i  : longitude * 1,000,000
  uint16_t altitude;     // H  : altitude in meters (0 to 65535)
  uint16_t speed;        // H  : speed * 100
  uint8_t heading;       // B  : heading scaled 0-255
  uint16_t sec_of_day;   // H  : seconds since midnight (0 to 86399)
  int16_t vel_v;         // h  : vel_v * 100 in cm/s
  uint8_t vel_h;         // B  : vel_h * 2 in 0.5 m/s steps
};
#pragma pack(pop)

static_assert(sizeof(TelemetryPacket) == 27, "TelemetryPacket must be exactly 27 bytes!");

const uint16_t TARGET_COMPANY_ID = 0x3027;
BLEScan* pBLEScan = nullptr;

// ==========================================
// 2. Deduplication State Tracking
// ==========================================
struct SondeHistory {
  bool active = false;
  char callsign[9] = {0};
  uint16_t last_sec_of_day = 65535;
  int32_t last_latitude = 0;
  int32_t last_longitude = 0;
  unsigned long last_seen_ms = 0;
};

const size_t MAX_TRACKED_SONDES = 8;
SondeHistory history[MAX_TRACKED_SONDES];

bool isDuplicatePacket(const TelemetryPacket& pkt) {
  unsigned long now = millis();
  int emptySlot = -1;
  int oldestSlot = 0;

  for (size_t i = 0; i < MAX_TRACKED_SONDES; i++) {
    if (history[i].active) {
      // Match by callsign
      if (strncmp(history[i].callsign, pkt.callsign, 9) == 0) {
        bool sameData = (history[i].last_sec_of_day == pkt.sec_of_day) &&
                        (history[i].last_latitude == pkt.latitude) &&
                        (history[i].last_longitude == pkt.longitude);

        history[i].last_seen_ms = now;

        if (sameData) {
          return true; // Duplicate broadcast—ignore
        }

        // New telemetry frame for this sonde—update cache and allow print
        history[i].last_sec_of_day = pkt.sec_of_day;
        history[i].last_latitude = pkt.latitude;
        history[i].last_longitude = pkt.longitude;
        return false;
      }

      if (history[i].last_seen_ms < history[oldestSlot].last_seen_ms) {
        oldestSlot = i;
      }
    } else if (emptySlot == -1) {
      emptySlot = i;
    }
  }

  // New callsign not seen yet: store in an empty slot (or overwrite the oldest)
  int slot = (emptySlot != -1) ? emptySlot : oldestSlot;
  history[slot].active = true;
  strncpy(history[slot].callsign, pkt.callsign, 9);
  history[slot].last_sec_of_day = pkt.sec_of_day;
  history[slot].last_latitude = pkt.latitude;
  history[slot].last_longitude = pkt.longitude;
  history[slot].last_seen_ms = now;

  return false;
}

// ==========================================
// 3. Scan Callback to Parse Incoming Packets
// ==========================================
class TelemetryScanCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) override {
    if (!advertisedDevice.haveManufacturerData()) {
      return;
    }

    String mfgData = advertisedDevice.getManufacturerData();

    // Must be exactly 29 bytes: 2 bytes Company ID + 27 bytes TelemetryPacket
    if (mfgData.length() != (2 + sizeof(TelemetryPacket))) {
      return;
    }

    const uint8_t* raw = (const uint8_t*)mfgData.c_str();

    // Verify Little-Endian Company ID (0x27, 0x30 -> 0x3027)
    uint16_t companyId = (uint16_t)raw[0] | ((uint16_t)raw[1] << 8);
    if (companyId != TARGET_COMPANY_ID) {
      return;
    }

    // Copy the 27-byte payload starting at byte index 2
    TelemetryPacket pkt;
    memcpy(&pkt, &raw[2], sizeof(TelemetryPacket));
    pkt.callsign[8] = '\0'; // Guarantee null termination

    // Skip if we already printed this exact telemetry frame
    if (isDuplicatePacket(pkt)) {
      return;
    }

    // Determine whether packet arrived in normal or slow (~10s) broadcast mode
    unsigned long now = millis();
    bool isSlowMode = (lastPacketRxMs != 0) && ((now - lastPacketRxMs) >= SLOW_MODE_THRESHOLD_MS);
    lastPacketRxMs = now;

    // Flag the main loop to flash the built-in RGB LED
    pendingFlash = isSlowMode ? FLASH_AMBER : FLASH_BLUE;

    // Reverse the scaling math
    double lat = pkt.latitude / 1000000.0;
    double lon = pkt.longitude / 1000000.0;
    uint32_t alt = pkt.altitude;
    double speed = pkt.speed / 100.0;
    double heading = (pkt.heading * 360.0) / 256.0;
    double velV = pkt.vel_v / 100.0;
    double velH = pkt.vel_h / 2.0;

    uint8_t hh = pkt.sec_of_day / 3600;
    uint8_t mm = (pkt.sec_of_day % 3600) / 60;
    uint8_t ss = pkt.sec_of_day % 60;

    alt = (uint32_t)(3.28084 * alt); // convert altitude to feet (32-bit safe >100k ft)
    velV = 196.85 * velV;            // convert velV to ft/min
    velH = 196.85 * velH;            // convert velH to ft/min

    Serial.printf(
      "RX [%s @ %02u:%02u:%02u]%s (RSSI: %d dBm) -> "
      "Lat: %.6f, Lon: %.6f, Alt: %lu ft, Spd: %.2f, Hdg: %.1f°, VelV: %.2f ft/min, VelH: %.1f ft/min\n",
      pkt.callsign,
      hh, mm, ss,
      isSlowMode ? " [SLOW]" : "",
      advertisedDevice.getRSSI(),
      lat, lon, (unsigned long)alt, speed, heading, velV, velH
    );
  }
};

// ==========================================
// 4. Non-Blocking LED Handler
// ==========================================
void updateLedStatus() {
#ifdef RGB_BUILTIN
  unsigned long now = millis();

  if (pendingFlash != FLASH_NONE) {
    FlashColor color = pendingFlash;
    pendingFlash = FLASH_NONE;

    if (color == FLASH_AMBER) {
      rgbLedWrite(RGB_BUILTIN, LED_AMBER_R, LED_AMBER_G, 0); // Amber
    } else {
      rgbLedWrite(RGB_BUILTIN, 0, 0, LED_BLUE_B);            // Blue
    }

    ledIsOn = true;
    ledOffTimeMs = now + LED_FLASH_DURATION_MS;
  }

  if (ledIsOn && (long)(now - ledOffTimeMs) >= 0) {
    rgbLedWrite(RGB_BUILTIN, 0, 0, 0); // Turn off LED
    ledIsOn = false;
  }
#endif
}

// ==========================================
// 5. Main Setup & Loop
// ==========================================
unsigned long lastClearMs = 0;

void setup() {
  Serial.begin(115200);
  delay(1000);

#ifdef RGB_BUILTIN
  rgbLedWrite(RGB_BUILTIN, 0, 0, 0); // Ensure RGB LED starts off
#else
  Serial.println("WARNING: RGB_BUILTIN is not defined for this board!");
#endif

  Serial.println("Initializing ESP32-S3 BLE Telemetry Receiver (Deduplicated)...");

  BLEDevice::init("");
  pBLEScan = BLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(new TelemetryScanCallbacks(), true);
  pBLEScan->setActiveScan(false);
  pBLEScan->setInterval(100);
  pBLEScan->setWindow(99);

  Serial.println("Scanning for new 0x3027 telemetry frames...");
}

void loop() {
  // Run a non-blocking scan pass (or 1s scan) so loop() continues executing
  pBLEScan->start(1, false);
  updateLedStatus();

  unsigned long now = millis();
  if (now - lastClearMs >= 5000) {
    lastClearMs = now;
    pBLEScan->clearResults();
  }
}
