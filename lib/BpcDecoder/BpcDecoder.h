#pragma once

#include <stddef.h>
#include <stdint.h>

struct BpcTime {
  uint16_t year;       // Full year, e.g. 2026 (range 2000..2099)
  uint8_t month;       // 1..12
  uint8_t day;         // 1..31
  uint8_t weekday;     // 1..7 (1=Monday .. 7=Sunday)
  uint8_t hour;        // 0..23
  uint8_t minute;      // 0..59
  uint8_t second;      // 0..59 (at the leading edge of sym[19]: 19, 39, or 59)
  uint8_t frameIndex;  // P1: 0 (00-19s), 1 (20-39s), 2 (40-59s)
  bool isPm;           // true when P3 bit 1 is set (PM / 12:00..23:59)
  uint8_t rawSymbols[20];
};

enum BpcDecodeError : uint8_t {
  BPC_ERR_NONE = 0,
  BPC_ERR_P1,
  BPC_ERR_PARITY_P3,
  BPC_ERR_PARITY_P4,
  BPC_ERR_RANGE
};

enum BpcFeedResult : uint8_t {
  BPC_FEED_GLITCH = 0,
  BPC_FEED_INVALID_WIDTH,
  BPC_FEED_WAIT_SYNC,
  BPC_FEED_FRAME_START,
  BPC_FEED_SYMBOL,
  BPC_FEED_FRAME_OK,
  BPC_FEED_FRAME_ERROR,
  BPC_FEED_SYNC_LOST
};

struct BpcTimingConfig {
  uint32_t widthMinMs;
  uint32_t widthTh01Ms;
  uint32_t widthTh12Ms;
  uint32_t widthTh23Ms;
  uint32_t widthMaxMs;
  uint32_t period1sMinMs;
  uint32_t period1sMaxMs;
  uint32_t period2sMinMs;
  uint32_t period2sMaxMs;
};

class BpcDecoder {
 public:
  explicit BpcDecoder(const BpcTimingConfig &cfg = defaultConfig());

  static BpcTimingConfig defaultConfig();

  void reset();

  // Feeds a single pulse described by its leading-edge timestamp (ms) and width (ms).
  BpcFeedResult feedPulse(uint32_t pulseStartMs, uint32_t widthMs);

  // Accessors for the most recently processed pulse / frame.
  int8_t getLastSymbol() const { return lastSymbol_; }
  uint8_t getLastSymbolIndex() const { return lastSymbolIndex_; }
  uint8_t getReceivedCount() const { return nextIndex_; }
  uint32_t getLastDeltaMs() const { return lastDeltaMs_; }
  uint32_t getLastFrameAnchorMs() const { return lastFrameAnchorMs_; }
  const BpcTime &getLastDecodedTime() const { return lastDecodedTime_; }
  BpcDecodeError getLastError() const { return lastError_; }
  const uint8_t *getRawSymbols() const { return symbols_; }

  // Pure protocol decoder for a 20-slot frame (sym[0] ignored, sym[1..19] in 0..3).
  static bool decodeSymbols(const uint8_t sym[20], BpcTime &out, BpcDecodeError *err = nullptr);

  // Encodes a BpcTime into a valid 20-slot BPC symbol frame (useful for tests/diagnostics).
  static bool encodeSymbols(const BpcTime &t, uint8_t sym[20], bool useHour12ForMidnightNoon = false);

  // Maps a pulse width in ms to a quaternary symbol 0..3, or -1 if out of range.
  static int8_t pulseWidthToSymbol(uint32_t widthMs, const BpcTimingConfig &cfg = defaultConfig());

  // Counts total set bits across symbols[startIdx..endIdx] (inclusive).
  static uint8_t popcountSymbols(const uint8_t sym[20], uint8_t startIdx, uint8_t endIdx);

  static bool isLeapYear(uint16_t year);
  static uint8_t daysInMonth(uint16_t year, uint8_t month);
  static void advanceOneSecond(BpcTime &t);
  static bool isConsecutiveFrame(const BpcTime &prev, const BpcTime &curr);

  // Converts binary 0..99 into packed 8421 BCD byte (e.g., 56 -> 0x56).
  static uint8_t toBcd(uint8_t value);

  static const char *weekdayNameCn(uint8_t weekday);
  static const char *weekdayNameEn(uint8_t weekday);
  static const char *errorName(BpcDecodeError err);

 private:
  enum State : uint8_t {
    STATE_WAIT_SYNC = 0,
    STATE_RECEIVING
  };

  BpcTimingConfig cfg_;
  State state_;
  bool hasLastPulse_;
  uint32_t lastPulseStartMs_;
  uint32_t lastDeltaMs_;
  uint32_t lastFrameAnchorMs_;
  uint8_t symbols_[20];
  uint8_t nextIndex_;
  uint8_t glitchInSecCount_;
  int8_t lastSymbol_;
  uint8_t lastSymbolIndex_;
  BpcTime lastDecodedTime_;
  BpcDecodeError lastError_;
};
