#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

// ==========================================
// 0. Core Types & Structs (Top of file for Arduino IDE)
// ==========================================
enum FlashColor {
  FLASH_NONE = 0,
  FLASH_BLUE,
  FLASH_AMBER,
  FLASH_RED
};

#pragma pack(push, 1)
struct TelemetryPacket {
  char callsign[9];
  int32_t latitude;
  int32_t longitude;
  uint16_t altitude;
  uint16_t speed;
  uint8_t heading;
  uint16_t sec_of_day;
  int16_t vel_v;
  uint8_t vel_h;
};
#pragma pack(pop)

static_assert(sizeof(TelemetryPacket) == 27, "TelemetryPacket must be exactly 27 bytes!");

struct SondeHistory {
  bool active = false;
  char callsign[9] = {0};
  uint16_t last_sec_of_day = 65535;
  int32_t last_latitude = 0;
  int32_t last_longitude = 0;
  unsigned long last_seen_ms = 0;
  unsigned long last_unique_rx_ms = 0;
};

// ==========================================
// 1. RGB LED & Timing Configuration
// ==========================================
const unsigned long LED_FLASH_DURATION_MS     = 200;     // Crisp 200ms flash
const unsigned long SLOW_MODE_THRESHOLD_MS    = 7000;    // Interval >= 7s triggers amber
const unsigned long PACKET_LOSS_TIMEOUT_MS    = 60000;   // 60s without any packet triggers red
const unsigned long RED_FLASH_INTERVAL_MS     = 2000;    // Flash red every 2s when signal lost
const unsigned long RED_ALERT_MAX_DURATION_MS = 3600000; // Stop red flashing after 1 hour (60 * 60 * 1000 ms)

// Brightness Levels (0-255)
const uint8_t LED_BLUE_B  = 3;
const uint8_t LED_AMBER_R = 3;
const uint8_t LED_AMBER_G = 2;
const uint8_t LED_RED_R   = 3;

volatile FlashColor pendingFlash = FLASH_NONE;
volatile unsigned long lastAnyPacketRxMs = 0;

unsigned long lastRedFlashMs = 0;
unsigned long redAlertStartMs = 0;
bool packetLossActive = false;
bool redAlertExpired = false;

const uint16_t TARGET_COMPANY_ID = 0x3027;
BLEScan* pBLEScan = nullptr;

const size_t MAX_TRACKED_SONDES = 8;
SondeHistory history[MAX_TRACKED_SONDES];

// ==========================================
// 2. Deduplication & Per-Sonde Interval Tracking
// ==========================================
// Returns: 0 = rapid duplicate (ignore), 1 = normal mode (Blue), 2 = slow mode >= 7s (Amber)
int evaluatePacket(const TelemetryPacket& pkt, unsigned long& outIntervalMs, bool& outIsRepeatPayload) {
  unsigned long now = millis();
  int emptySlot = -1;
  int oldestSlot = 0;
  outIntervalMs = 0;
  outIsRepeatPayload = false;

  for (size_t i = 0; i < MAX_TRACKED_SONDES; i++) {
    if (history[i].active) {
      if (strncmp(history[i].callsign, pkt.callsign, 9) == 0) {
        bool sameData = (history[i].last_sec_of_day == pkt.sec_of_day) &&
                        (history[i].last_latitude == pkt.latitude) &&
                        (history[i].last_longitude == pkt.longitude);

        history[i].last_seen_ms = now;
        outIntervalMs = now - history[i].last_unique_rx_ms;
        bool isSlow = (outIntervalMs >= SLOW_MODE_THRESHOLD_MS);

        // Ignore rapid burst duplicates (< 7s) with identical payload,
        // but ALLOW >= 7s slow-mode packets even if the payload repeated!
        if (sameData && !isSlow) {
          return 0;
        }

        outIsRepeatPayload = sameData;
        history[i].last_sec_of_day = pkt.sec_of_day;
        history[i].last_latitude = pkt.latitude;
        history[i].last_longitude = pkt.longitude;
        history[i].last_unique_rx_ms = now;

        return isSlow ? 2 : 1;
      }

      if (history[i].last_seen_ms < history[oldestSlot].last_seen_ms) {
        oldestSlot = i;
      }
    } else if (emptySlot == -1) {
      emptySlot = i;
    }
  }

  // First sighting of this callsign after boot:
  // If we waited >= 7s since boot to hear it, treat as slow mode (Amber); otherwise Blue.
  int slot = (emptySlot != -1) ? emptySlot : oldestSlot;
  history[slot].active = true;
  strncpy(history[slot].callsign, pkt.callsign, 9);
  history[slot].last_sec_of_day = pkt.sec_of_day;
  history[slot].last_latitude = pkt.latitude;
  history[slot].last_longitude = pkt.longitude;
  history[slot].last_seen_ms = now;
  history[slot].last_unique_rx_ms = now;

  return (now >= SLOW_MODE_THRESHOLD_MS) ? 2 : 1;
}

// ==========================================
// 3. Scan Callback
// ==========================================
class TelemetryScanCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) override {
    if (!advertisedDevice.haveManufacturerData()) {
      return;
    }

    String mfgData = advertisedDevice.getManufacturerData();
    if (mfgData.length() != (2 + sizeof(TelemetryPacket))) {
      return;
    }

    const uint8_t* raw = (const uint8_t*)mfgData.c_str();
    uint16_t companyId = (uint16_t)raw[0] | ((uint16_t)raw[1] << 8);
    if (companyId != TARGET_COMPANY_ID) {
      return;
    }

    // Reset 60s packet-loss timer on ANY valid 0x3027 packet
    lastAnyPacketRxMs = millis();

    TelemetryPacket pkt;
    memcpy(&pkt, &raw[2], sizeof(TelemetryPacket));
    pkt.callsign[8] = '\0';

    unsigned long intervalMs = 0;
    bool isRepeatPayload = false;
    int status = evaluatePacket(pkt, intervalMs, isRepeatPayload);
    if (status == 0) {
      return;
    }

    bool isSlowMode = (status == 2);
    pendingFlash = isSlowMode ? FLASH_AMBER : FLASH_BLUE;

    double lat = pkt.latitude / 1000000.0;
    double lon = pkt.longitude / 1000000.0;
    uint32_t alt = (uint32_t)(3.28084 * pkt.altitude);
    double speed = pkt.speed / 100.0;
    double heading = (pkt.heading * 360.0) / 256.0;
    double velV = 196.85 * (pkt.vel_v / 100.0);
    double velH = 196.85 * (pkt.vel_h / 2.0);

    uint8_t hh = pkt.sec_of_day / 3600;
    uint8_t mm = (pkt.sec_of_day % 3600) / 60;
    uint8_t ss = pkt.sec_of_day % 60;

    Serial.printf(
      "RX [%s @ %02u:%02u:%02u]%s%s (dt: %lu ms, RSSI: %d dBm) -> "
      "Lat: %.6f, Lon: %.6f, Alt: %lu ft, Spd: %.2f, Hdg: %.1f°, VelV: %.2f ft/min, VelH: %.1f ft/min\n",
      pkt.callsign,
      hh, mm, ss,
      isSlowMode ? " [SLOW]" : "",
      isRepeatPayload ? " [CACHED]" : "",
      intervalMs,
      advertisedDevice.getRSSI(),
      lat, lon, (unsigned long)alt, speed, heading, velV, velH
    );
  }
};

// ==========================================
// 4. Crisp LED Pulse Helper (Runs on loopTask)
// ==========================================
void triggerCrispFlash(FlashColor color) {
#ifdef RGB_BUILTIN
  if (color == FLASH_AMBER) {
    rgbLedWrite(RGB_BUILTIN, LED_AMBER_R, LED_AMBER_G, 0);
  } else if (color == FLASH_RED) {
    rgbLedWrite(RGB_BUILTIN, LED_RED_R, 0, 0);
  } else if (color == FLASH_BLUE) {
    rgbLedWrite(RGB_BUILTIN, 0, 0, LED_BLUE_B);
  } else {
    return;
  }

  delay(LED_FLASH_DURATION_MS);
  rgbLedWrite(RGB_BUILTIN, 0, 0, 0);
#endif
}

void updateLedStatus() {
  unsigned long now = millis();

  // 1. If a telemetry packet arrived during the last scan window, flash immediately
  if (pendingFlash != FLASH_NONE) {
    FlashColor color = pendingFlash;
    pendingFlash = FLASH_NONE;
    packetLossActive = false;
    redAlertExpired = false;
    triggerCrispFlash(color);
    return;
  }

  // 2. Check 60s packet-loss timeout
  if ((now - lastAnyPacketRxMs) >= PACKET_LOSS_TIMEOUT_MS) {
    if (!packetLossActive) {
      packetLossActive = true;
      redAlertExpired = false;
      redAlertStartMs = now;
      Serial.println("WARNING: No 0x3027 BLE packets received for 60s (Signal Lost).");
    }

    // Check if the 1-hour red flash limit has been reached
    if (!redAlertExpired) {
      if ((now - redAlertStartMs) >= RED_ALERT_MAX_DURATION_MS) {
        redAlertExpired = true;
        Serial.println("INFO: Red alert timed out after 1 hour. LED off until next 0x3027 packet.");
      } else if ((now - lastRedFlashMs) >= RED_FLASH_INTERVAL_MS) {
        lastRedFlashMs = now;
        triggerCrispFlash(FLASH_RED);
      }
    }
  } else if (packetLossActive) {
    packetLossActive = false;
    redAlertExpired = false;
    Serial.println("INFO: 0x3027 BLE packet stream resumed.");
  }
}

// ==========================================
// 5. Main Setup & Loop
// ==========================================
void setup() {
  Serial.begin(115200);
  delay(2000);

#ifdef RGB_BUILTIN
  // Startup test: Blue -> Amber -> Red
  rgbLedWrite(RGB_BUILTIN, 0, 0, LED_BLUE_B);
  delay(250);
  rgbLedWrite(RGB_BUILTIN, LED_AMBER_R, LED_AMBER_G, 0);
  delay(250);
  rgbLedWrite(RGB_BUILTIN, LED_RED_R, 0, 0);
  delay(250);
  rgbLedWrite(RGB_BUILTIN, 0, 0, 0);
#endif

  Serial.println("Initializing ESP32-S3 BLE Telemetry Receiver...");

  BLEDevice::init("");
  pBLEScan = BLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(new TelemetryScanCallbacks(), true);
  pBLEScan->setActiveScan(false);
  pBLEScan->setInterval(100);
  pBLEScan->setWindow(99);

  lastAnyPacketRxMs = millis();

  Serial.println("Scanning continuously for 0x3027 telemetry frames...");
}

void loop() {
  // Scan for 1s, immediately flash if a packet arrived, and clear results every cycle
  pBLEScan->start(1, false);
  updateLedStatus();
  pBLEScan->clearResults();
}
