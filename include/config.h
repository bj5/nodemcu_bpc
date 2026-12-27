#pragma once

#include <Arduino.h>

// =============================================================================
// Board & Hardware Pin Mapping
// =============================================================================
#if defined(BOARD_NODEMCU) || defined(ARDUINO_ESP8266_NODEMCU) || defined(ARDUINO_ESP8266_NODEMCU_ESP12E)
// NodeMCU (ESP8266)
//   CMAX952 TCON -> D5 (GPIO14)
//   CMAX952 PCON -> D6 (GPIO12)
//   CMAX952 VCC  -> 3V3
//   CMAX952 GND  -> GND
constexpr const char *BOARD_NAME_STR = "NodeMCU (ESP8266)";
constexpr uint8_t PIN_BPC_TCON = 14; // D5 (GPIO14)
constexpr const char *PIN_BPC_TCON_NAME = "D5 (GPIO14)";
constexpr int8_t PIN_BPC_PCON = 12;  // D6 (GPIO12)
constexpr const char *PIN_BPC_PCON_NAME = "D6 (GPIO12)";

// 0.96" I2C OLED (SSD1306 128x64)
//   OLED SCL -> D1 (GPIO5)
//   OLED SDA -> D2 (GPIO4)
//   Note: Do NOT use CLK (GPIO6) or SDO (GPIO7) — internal SPI Flash bus!
#define BPC_ENABLE_OLED 1
constexpr uint8_t PIN_OLED_SCL = 5;  // D1 (GPIO5)
constexpr uint8_t PIN_OLED_SDA = 4;  // D2 (GPIO4)
constexpr uint8_t OLED_WIDTH = 128;
constexpr uint8_t OLED_HEIGHT = 64;
constexpr uint8_t OLED_I2C_ADDR_PRIMARY = 0x3C;
constexpr uint8_t OLED_I2C_ADDR_ALT = 0x3D;
constexpr uint32_t OLED_WAIT_REFRESH_MS = 1000;
#else
// Legacy ESP-01 / ESP-01S (ESP-01 Ext REV 1.0, J1 MUST be set to 3.3V)
//   J2 Pin 1 (silkscreen: CLK) -> TM_CLK/IO2 -> GPIO2 -> CMAX952 PCON
//   J2 Pin 2 (silkscreen: DIO) -> TM_DIO/IO0 -> GPIO0 -> CMAX952 TCON (via SW1)
//   J2 Pin 3 (silkscreen: VCC) -> 3.3V
//   J2 Pin 4 (silkscreen: GND) -> GND
constexpr const char *BOARD_NAME_STR = "ESP-01 / ESP-01S";
constexpr uint8_t PIN_BPC_TCON = 0;  // GPIO0 (IO0)
constexpr const char *PIN_BPC_TCON_NAME = "IO0 (GPIO0)";
constexpr int8_t PIN_BPC_PCON = 2;   // GPIO2 (IO2)
constexpr const char *PIN_BPC_PCON_NAME = "IO2 (GPIO2)";
#define BPC_ENABLE_OLED 0
#endif

// CMAX952 / CME6005 PCON (PON) active level when controlled by GPIO:
//   LOW  = receiver powered ON (active)
//   HIGH = receiver powered OFF (standby / sleep)
constexpr uint8_t BPC_PCON_ACTIVE_LEVEL = LOW;
constexpr uint8_t BPC_PCON_INACTIVE_LEVEL = (BPC_PCON_ACTIVE_LEVEL == LOW) ? HIGH : LOW;

// Delay after boot before asserting PCON active (clean HIGH -> LOW startup reset pulse).
constexpr uint32_t BPC_PCON_BOOT_DELAY_MS = 500;

// =============================================================================
// Polarity Selection
//   CME6005 TCON is typically active-HIGH during carrier drops, while some
//   compatible modules invert the logic to active-LOW. AUTO mode runs both
//   decoders in parallel so the firmware locks onto whichever polarity matches.
// =============================================================================
constexpr uint8_t BPC_POLARITY_AUTO = 0;
constexpr uint8_t BPC_POLARITY_ACTIVE_HIGH = 1;
constexpr uint8_t BPC_POLARITY_ACTIVE_LOW = 2;
constexpr uint8_t BPC_DEFAULT_POLARITY_MODE = BPC_POLARITY_AUTO;

// =============================================================================
// Serial & Decoding Behavior
// =============================================================================
constexpr uint32_t SERIAL_BAUD = 115200;

// true  = print detected pulse widths / symbols by default (useful for antenna tuning)
// false = quiet mode until a full frame is decoded
constexpr bool BPC_DEBUG_PULSES_DEFAULT = true;

// true  = use INPUT_PULLUP on TCON (for open-drain modules)
// false = use plain INPUT (recommended by CME6005)
constexpr bool BPC_TCON_PULLUP_DEFAULT = false;

// Interval (ms) for printing raw TCON level and edge-count heartbeat while Debug=ON
constexpr uint32_t BPC_DIAG_INTERVAL_MS = 2000;

// false = sync local clock immediately on the first valid BPC frame
// true  = require two consecutive valid frames separated by exactly +20 seconds
constexpr bool BPC_REQUIRE_DOUBLE_VERIFY = false;

// Ring buffer size for TCON edge timestamps captured inside the ISR (power of 2)
constexpr size_t BPC_EDGE_RING_SIZE = 64;

// =============================================================================
// BPC Pulse Width & Inter-Pulse Timing Windows (ms)
//   Ideal pulse widths: 0 -> 100 ms, 1 -> 200 ms, 2 -> 300 ms, 3 -> 400 ms
//   Ideal leading-edge spacing: normal -> 1000 ms, P0 missing-pulse gap -> 2000 ms
// =============================================================================
constexpr uint32_t BPC_WIDTH_MIN_MS = 50;
constexpr uint32_t BPC_WIDTH_TH_0_1_MS = 150;
constexpr uint32_t BPC_WIDTH_TH_1_2_MS = 250;
constexpr uint32_t BPC_WIDTH_TH_2_3_MS = 350;
constexpr uint32_t BPC_WIDTH_MAX_MS = 460;

constexpr uint32_t BPC_PERIOD_1S_MIN_MS = 850;
constexpr uint32_t BPC_PERIOD_1S_MAX_MS = 1150;
constexpr uint32_t BPC_PERIOD_2S_MIN_MS = 1750;
constexpr uint32_t BPC_PERIOD_2S_MAX_MS = 2250;
