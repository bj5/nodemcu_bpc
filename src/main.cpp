#include <Arduino.h>
#include <ESP8266WiFi.h>

#include "BpcDecoder.h"
#include "config.h"

#if BPC_ENABLE_OLED
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Wire.h>
#endif

#ifndef IRAM_ATTR
#define IRAM_ATTR ICACHE_RAM_ATTR
#endif

namespace {

struct EdgeEvent {
  uint32_t tsMs;
  uint8_t level;
};

constexpr size_t kRingMask = BPC_EDGE_RING_SIZE - 1;
static_assert((BPC_EDGE_RING_SIZE & kRingMask) == 0, "BPC_EDGE_RING_SIZE must be a power of 2");

volatile EdgeEvent g_edgeRing[BPC_EDGE_RING_SIZE];
volatile uint8_t g_ringHead = 0;
volatile uint8_t g_ringTail = 0;
volatile uint32_t g_ringDropped = 0;
volatile uint32_t g_isrEdgeCount = 0;

uint8_t g_prevLevel = HIGH;
uint32_t g_lastEdgeMs = 0;

BpcDecoder g_decoderHigh;
BpcDecoder g_decoderLow;

const uint8_t g_polarityMode = BPC_DEFAULT_POLARITY_MODE;
const bool g_debugPulses = BPC_DEBUG_PULSES_DEFAULT;
const bool g_tconPullup = BPC_TCON_PULLUP_DEFAULT;
bool g_receiverEnabled = true;

uint32_t g_lastDiagMs = 0;
uint32_t g_lastDiagEdges = 0;
uint32_t g_lastRawWidthMs = 0;
uint8_t g_lastRawPulseLevel = 0;

bool g_hasLastValidFrame = false;
BpcTime g_lastValidBpcTime = {};
const char *g_lastPolarityTag = "AUTO";

bool g_timeSynced = false;
BpcTime g_localTime = {};
uint32_t g_localTickAnchorMs = 0;
uint32_t g_lastSyncMs = 0;
uint32_t g_framesOkCount = 0;
uint32_t g_framesErrCount = 0;

#if BPC_ENABLE_OLED
Adafruit_SSD1306 g_display(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);
bool g_oledReady = false;
uint8_t g_oledAddr = 0;
uint32_t g_lastOledRefreshMs = 0;
#endif

IRAM_ATTR void onTconChange() {
  const uint32_t nowMs = millis();
  const uint8_t level = static_cast<uint8_t>(digitalRead(PIN_BPC_TCON) ? 1 : 0);
  ++g_isrEdgeCount;
  const uint8_t head = g_ringHead;
  const uint8_t nextHead = static_cast<uint8_t>((head + 1U) & kRingMask);
  if (nextHead == g_ringTail) {
    ++g_ringDropped;
    return;
  }
  g_edgeRing[head].tsMs = nowMs;
  g_edgeRing[head].level = level;
  g_ringHead = nextHead;
}

BpcTimingConfig buildTimingConfig() {
  BpcTimingConfig cfg;
  cfg.widthMinMs = BPC_WIDTH_MIN_MS;
  cfg.widthTh01Ms = BPC_WIDTH_TH_0_1_MS;
  cfg.widthTh12Ms = BPC_WIDTH_TH_1_2_MS;
  cfg.widthTh23Ms = BPC_WIDTH_TH_2_3_MS;
  cfg.widthMaxMs = BPC_WIDTH_MAX_MS;
  cfg.period1sMinMs = BPC_PERIOD_1S_MIN_MS;
  cfg.period1sMaxMs = BPC_PERIOD_1S_MAX_MS;
  cfg.period2sMinMs = BPC_PERIOD_2S_MIN_MS;
  cfg.period2sMaxMs = BPC_PERIOD_2S_MAX_MS;
  return cfg;
}

const char *polarityModeName(uint8_t mode) {
  switch (mode) {
    case BPC_POLARITY_ACTIVE_HIGH:
      return "ACTIVE_HIGH";
    case BPC_POLARITY_ACTIVE_LOW:
      return "ACTIVE_LOW";
    default:
      return "AUTO";
  }
}

void formatBcdTime(const BpcTime &t, char *buf, size_t bufSize) {
  const uint8_t yy = static_cast<uint8_t>(t.year % 100U);
  snprintf(buf, bufSize, "%02X-%02X-%02X %02X:%02X:%02X",
           BpcDecoder::toBcd(yy),
           BpcDecoder::toBcd(t.month),
           BpcDecoder::toBcd(t.day),
           BpcDecoder::toBcd(t.hour),
           BpcDecoder::toBcd(t.minute),
           BpcDecoder::toBcd(t.second));
}

uint8_t activeReceivedCount() {
  const uint8_t ch = g_decoderHigh.getReceivedCount();
  const uint8_t cl = g_decoderLow.getReceivedCount();
  return (ch >= cl) ? ch : cl;
}

#if BPC_ENABLE_OLED
bool probeI2cAddr(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

void renderOled() {
  if (!g_oledReady) {
    return;
  }

  g_display.clearDisplay();
  g_display.setTextColor(SSD1306_WHITE);
  g_display.setTextWrap(false);

  // Header bar (y=0..10)
  g_display.setTextSize(1);
  g_display.setCursor(0, 0);
  g_display.print(F("BPC 68.5kHz"));

  const uint8_t rxCount = activeReceivedCount();
  if (g_timeSynced) {
    g_display.setCursor(104, 0);
    g_display.print(F("SYNC"));
  } else if (rxCount > 1) {
    g_display.setCursor(80, 0);
    g_display.printf("RX %02u/19", static_cast<unsigned>(rxCount - 1));
  } else {
    g_display.setCursor(104, 0);
    g_display.print(F("WAIT"));
  }
  g_display.drawLine(0, 11, OLED_WIDTH - 1, 11, SSD1306_WHITE);

  if (g_timeSynced) {
    const uint8_t yy = static_cast<uint8_t>(g_localTime.year % 100U);
    const uint32_t ageSec = (millis() - g_lastSyncMs) / 1000UL;

    // Large HH:MM:SS (8 chars * 12px = 96px, centered at x=16)
    g_display.setTextSize(2);
    g_display.setCursor(16, 16);
    g_display.printf("%02u:%02u:%02u",
                     g_localTime.hour,
                     g_localTime.minute,
                     g_localTime.second);

    // Date, weekday, AM/PM
    g_display.setTextSize(1);
    g_display.setCursor(0, 36);
    g_display.printf("%04u-%02u-%02u %s %s",
                     g_localTime.year,
                     g_localTime.month,
                     g_localTime.day,
                     BpcDecoder::weekdayNameEn(g_localTime.weekday),
                     g_localTime.isPm ? "PM" : "AM");

    // 8421 BCD packed representation
    g_display.setCursor(0, 46);
    g_display.printf("BCD %02X%02X%02X %02X%02X%02X",
                     BpcDecoder::toBcd(yy),
                     BpcDecoder::toBcd(g_localTime.month),
                     BpcDecoder::toBcd(g_localTime.day),
                     BpcDecoder::toBcd(g_localTime.hour),
                     BpcDecoder::toBcd(g_localTime.minute),
                     BpcDecoder::toBcd(g_localTime.second));

    // Sync counters & polarity
    g_display.setCursor(0, 56);
    g_display.printf("OK:%lu A:%lus %s",
                     static_cast<unsigned long>(g_framesOkCount),
                     static_cast<unsigned long>(ageSec),
                     g_lastPolarityTag);
  } else {
    g_display.setTextSize(2);
    g_display.setCursor(16, 16);
    g_display.print(F("--:--:--"));

    g_display.setTextSize(1);
    g_display.setCursor(0, 36);
    if (rxCount > 1) {
      g_display.printf("Receiving: %02u/19", static_cast<unsigned>(rxCount - 1));
    } else {
      g_display.print(F("Waiting BPC..."));
    }

    g_display.setCursor(0, 46);
    g_display.printf("TCON:%s E:%lu",
                     digitalRead(PIN_BPC_TCON) ? "HIGH" : "LOW",
                     static_cast<unsigned long>(g_isrEdgeCount));

    g_display.setCursor(0, 56);
    g_display.printf("L:%c %lums ERR:%lu",
                     g_lastRawPulseLevel ? 'H' : 'L',
                     static_cast<unsigned long>(g_lastRawWidthMs),
                     static_cast<unsigned long>(g_framesErrCount));
  }

  g_display.display();
}

void initOled() {
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
  Wire.setClock(100000); // 100 kHz standard I2C to minimize EMI near 68.5 kHz antenna

  uint8_t foundAddr = 0;
  if (probeI2cAddr(OLED_I2C_ADDR_PRIMARY)) {
    foundAddr = OLED_I2C_ADDR_PRIMARY;
  } else if (probeI2cAddr(OLED_I2C_ADDR_ALT)) {
    foundAddr = OLED_I2C_ADDR_ALT;
  }

  if (foundAddr == 0) {
    g_oledReady = false;
    Serial.printf("[OLED] Not detected on SCL=GPIO%u / SDA=GPIO%u (checked 0x%02X, 0x%02X)\n",
                  PIN_OLED_SCL, PIN_OLED_SDA, OLED_I2C_ADDR_PRIMARY, OLED_I2C_ADDR_ALT);
    return;
  }

  if (!g_display.begin(SSD1306_SWITCHCAPVCC, foundAddr)) {
    g_oledReady = false;
    Serial.printf("[OLED] SSD1306 init failed at 0x%02X\n", foundAddr);
    return;
  }

  g_oledReady = true;
  g_oledAddr = foundAddr;
  g_lastOledRefreshMs = millis();
  Serial.printf("[OLED] SSD1306 ready at 0x%02X (SCL=GPIO%u, SDA=GPIO%u)\n",
                g_oledAddr, PIN_OLED_SCL, PIN_OLED_SDA);
  renderOled();
}
#endif

void printDecodedFrame(const char *tag, const BpcTime &t, bool verifiedDouble) {
  char bcdBuf[24];
  formatBcdTime(t, bcdBuf, sizeof(bcdBuf));

  Serial.println(F("============================================================"));
  Serial.printf("[BPC OK] Polarity=%s | Frame=P1:%u (%02u-%02us) | %s\n",
                tag,
                t.frameIndex,
                static_cast<unsigned>(t.frameIndex * 20U),
                static_cast<unsigned>(t.frameIndex * 20U + 19U),
                t.isPm ? "PM" : "AM");
  Serial.print(F("[RAW] P0=- "));
  for (uint8_t i = 1; i < 20; ++i) {
    Serial.printf("%u", t.rawSymbols[i]);
    if (i == 2 || i == 4 || i == 7 || i == 9 || i == 10 || i == 13 || i == 15 || i == 18) {
      Serial.print(' ');
    }
  }
  Serial.println();
  Serial.printf("[DEC] %04u-%02u-%02u %02u:%02u:%02u %s (%s) | BCD: %s%s\n",
                t.year,
                t.month,
                t.day,
                t.hour,
                t.minute,
                t.second,
                BpcDecoder::weekdayNameCn(t.weekday),
                BpcDecoder::weekdayNameEn(t.weekday),
                bcdBuf,
                verifiedDouble ? " | [VERIFIED x2]" : "");
  Serial.println(F("============================================================"));
}

void handleDecoderResult(const char *tag, BpcDecoder &decoder, uint32_t widthMs, BpcFeedResult res) {
  switch (res) {
    case BPC_FEED_FRAME_START:
      if (g_debugPulses) {
        Serial.printf("[SYNC][%s] dT=%lums w=%lums -> sym[1]=%d (P1)\n",
                      tag,
                      static_cast<unsigned long>(decoder.getLastDeltaMs()),
                      static_cast<unsigned long>(widthMs),
                      decoder.getLastSymbol());
      }
      break;

    case BPC_FEED_SYMBOL:
      if (g_debugPulses) {
        Serial.printf("[SYM][%s] idx=%02u dT=%lums w=%lums -> %d\n",
                      tag,
                      decoder.getLastSymbolIndex(),
                      static_cast<unsigned long>(decoder.getLastDeltaMs()),
                      static_cast<unsigned long>(widthMs),
                      decoder.getLastSymbol());
      }
      break;

    case BPC_FEED_FRAME_OK: {
      ++g_framesOkCount;
      const BpcTime &decoded = decoder.getLastDecodedTime();
      const bool verifiedDouble = g_hasLastValidFrame &&
                                  BpcDecoder::isConsecutiveFrame(g_lastValidBpcTime, decoded);
      g_lastValidBpcTime = decoded;
      g_hasLastValidFrame = true;
      g_lastPolarityTag = tag;

      printDecodedFrame(tag, decoded, verifiedDouble);

      const bool acceptSync = !BPC_REQUIRE_DOUBLE_VERIFY || verifiedDouble;
      if (acceptSync) {
        g_localTime = decoded;
        g_localTickAnchorMs = decoder.getLastFrameAnchorMs();
        g_lastSyncMs = millis();
        g_timeSynced = true;
#if BPC_ENABLE_OLED
        renderOled();
        g_lastOledRefreshMs = g_lastSyncMs;
#endif
      } else {
        Serial.println(F("[INFO] Waiting for next consecutive +20s frame to verify..."));
      }
      break;
    }

    case BPC_FEED_FRAME_ERROR:
      ++g_framesErrCount;
      Serial.printf("[BPC ERR][%s] %s | RAW: ", tag, BpcDecoder::errorName(decoder.getLastError()));
      {
        const uint8_t *raw = decoder.getRawSymbols();
        for (uint8_t i = 1; i < 20; ++i) {
          Serial.print(raw[i]);
        }
        Serial.println();
      }
      break;

    case BPC_FEED_SYNC_LOST:
      if (g_debugPulses) {
        Serial.printf("[LOST][%s] dT=%lums w=%lums\n",
                      tag,
                      static_cast<unsigned long>(decoder.getLastDeltaMs()),
                      static_cast<unsigned long>(widthMs));
      }
      break;

    case BPC_FEED_INVALID_WIDTH:
      if (g_debugPulses && widthMs < 900) {
        Serial.printf("[WIDE][%s] w=%lums\n", tag, static_cast<unsigned long>(widthMs));
      }
      break;

    case BPC_FEED_WAIT_SYNC:
      if (g_debugPulses) {
        Serial.printf("[PULSE][%s] dT=%lums w=%lums\n",
                      tag,
                      static_cast<unsigned long>(decoder.getLastDeltaMs()),
                      static_cast<unsigned long>(widthMs));
      }
      break;

    case BPC_FEED_GLITCH:
    default:
      break;
  }
}

void processEdgeBuffer() {
  while (g_ringTail != g_ringHead) {
    const uint8_t tail = g_ringTail;
    const EdgeEvent ev = {g_edgeRing[tail].tsMs, g_edgeRing[tail].level};
    g_ringTail = static_cast<uint8_t>((tail + 1U) & kRingMask);

    if (ev.level == g_prevLevel) {
      continue;
    }

    const uint32_t pulseStartMs = g_lastEdgeMs;
    const uint32_t widthMs = static_cast<uint32_t>(ev.tsMs - g_lastEdgeMs);
    const uint8_t pulseLevel = g_prevLevel;
    g_lastEdgeMs = ev.tsMs;
    g_prevLevel = ev.level;
    g_lastRawWidthMs = widthMs;
    g_lastRawPulseLevel = pulseLevel;

    if (!g_receiverEnabled) {
      continue;
    }

    if (pulseLevel == HIGH &&
        (g_polarityMode == BPC_POLARITY_AUTO || g_polarityMode == BPC_POLARITY_ACTIVE_HIGH)) {
      const BpcFeedResult res = g_decoderHigh.feedPulse(pulseStartMs, widthMs);
      handleDecoderResult("HIGH", g_decoderHigh, widthMs, res);
    } else if (pulseLevel == LOW &&
               (g_polarityMode == BPC_POLARITY_AUTO || g_polarityMode == BPC_POLARITY_ACTIVE_LOW)) {
      const BpcFeedResult res = g_decoderLow.feedPulse(pulseStartMs, widthMs);
      handleDecoderResult("LOW", g_decoderLow, widthMs, res);
    }
  }
}

void processLocalClockTick() {
  if (!g_timeSynced) {
    return;
  }

  const uint32_t nowMs = millis();
  uint8_t guard = 0;
  bool ticked = false;
  while (static_cast<uint32_t>(nowMs - g_localTickAnchorMs) >= 1000UL && guard < 5) {
    g_localTickAnchorMs += 1000UL;
    BpcDecoder::advanceOneSecond(g_localTime);
    ticked = true;
    ++guard;
  }

  if (ticked) {
    char bcdBuf[24];
    formatBcdTime(g_localTime, bcdBuf, sizeof(bcdBuf));
    const uint32_t ageSec = (nowMs - g_lastSyncMs) / 1000UL;
    Serial.printf("[TIME] %04u-%02u-%02u %02u:%02u:%02u %s (%s) | BCD: %s | SyncAge: %lus\n",
                  g_localTime.year,
                  g_localTime.month,
                  g_localTime.day,
                  g_localTime.hour,
                  g_localTime.minute,
                  g_localTime.second,
                  BpcDecoder::weekdayNameCn(g_localTime.weekday),
                  BpcDecoder::weekdayNameEn(g_localTime.weekday),
                  bcdBuf,
                  static_cast<unsigned long>(ageSec));
#if BPC_ENABLE_OLED
    renderOled();
    g_lastOledRefreshMs = nowMs;
#endif
  }
}

void processDiagHeartbeat() {
  if (!g_debugPulses || g_timeSynced) {
    return;
  }
  const uint32_t nowMs = millis();
  if (static_cast<uint32_t>(nowMs - g_lastDiagMs) < BPC_DIAG_INTERVAL_MS) {
    return;
  }
  g_lastDiagMs = nowMs;
  const uint32_t totalEdges = g_isrEdgeCount;
  const uint32_t deltaEdges = static_cast<uint32_t>(totalEdges - g_lastDiagEdges);
  g_lastDiagEdges = totalEdges;

  Serial.printf("[DIAG] TCON=%s | Pullup=%s | Edges=+%lu (total=%lu) | LastRaw=%s:%lums\n",
                digitalRead(PIN_BPC_TCON) ? "HIGH" : "LOW",
                g_tconPullup ? "ON" : "OFF",
                static_cast<unsigned long>(deltaEdges),
                static_cast<unsigned long>(totalEdges),
                g_lastRawPulseLevel ? "HIGH" : "LOW",
                static_cast<unsigned long>(g_lastRawWidthMs));
}

#if BPC_ENABLE_OLED
void processOledWaitRefresh() {
  if (!g_oledReady || g_timeSynced) {
    return;
  }
  const uint32_t nowMs = millis();
  if (static_cast<uint32_t>(nowMs - g_lastOledRefreshMs) < OLED_WAIT_REFRESH_MS) {
    return;
  }
  g_lastOledRefreshMs = nowMs;
  renderOled();
}
#endif

}  // namespace

void setup() {
  // Disable Wi-Fi RF to minimize 68.5 kHz noise and 3.3V supply ripple.
  WiFi.persistent(false);
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();
  delay(1);

  Serial.begin(SERIAL_BAUD);
  delay(50);

  Serial.println();
  Serial.println(F("============================================================"));
  Serial.println(F("ESP8266 BPC 68.5kHz Radio Clock Decoder (CMAX952)"));
  Serial.printf("Board   : %s\n", BOARD_NAME_STR);
  Serial.printf("Pins    : TCON -> %s, PCON -> %s\n",
                PIN_BPC_TCON_NAME, PIN_BPC_PCON_NAME);
#if BPC_ENABLE_OLED
  Serial.printf("OLED    : SSD1306 128x64 I2C (SCL=GPIO%u/D1, SDA=GPIO%u/D2)\n",
                PIN_OLED_SCL, PIN_OLED_SDA);
#endif
  Serial.printf("Mode    : Polarity=%s | Pullup=%s | Debug=%s | DoubleVerify=%s\n",
                polarityModeName(g_polarityMode),
                g_tconPullup ? "ON" : "OFF",
                g_debugPulses ? "ON" : "OFF",
                BPC_REQUIRE_DOUBLE_VERIFY ? "ON" : "OFF");
  Serial.println(F("============================================================"));

#if BPC_ENABLE_OLED
  initOled();
#endif

  const BpcTimingConfig timingCfg = buildTimingConfig();
  g_decoderHigh = BpcDecoder(timingCfg);
  g_decoderLow = BpcDecoder(timingCfg);

  if (PIN_BPC_PCON >= 0) {
    // Keep CMAX952 off briefly right after boot, then assert PCON active level.
    pinMode(PIN_BPC_PCON, OUTPUT);
    digitalWrite(PIN_BPC_PCON, BPC_PCON_INACTIVE_LEVEL);
    delay(BPC_PCON_BOOT_DELAY_MS);
    digitalWrite(PIN_BPC_PCON, BPC_PCON_ACTIVE_LEVEL);
  }
  g_receiverEnabled = true;

  pinMode(PIN_BPC_TCON, g_tconPullup ? INPUT_PULLUP : INPUT);
  g_prevLevel = static_cast<uint8_t>(digitalRead(PIN_BPC_TCON) ? 1 : 0);
  g_lastEdgeMs = millis();
  g_lastDiagMs = g_lastEdgeMs;

  attachInterrupt(digitalPinToInterrupt(PIN_BPC_TCON), onTconChange, CHANGE);
  Serial.printf("[INIT] Listening for BPC 68.5kHz signal on %s (level=%s, pullup=%s)...\n",
                PIN_BPC_TCON_NAME,
                g_prevLevel ? "HIGH" : "LOW",
                g_tconPullup ? "ON" : "OFF");
}

void loop() {
  processEdgeBuffer();
  processLocalClockTick();
  processDiagHeartbeat();
#if BPC_ENABLE_OLED
  processOledWaitRefresh();
#endif
}
