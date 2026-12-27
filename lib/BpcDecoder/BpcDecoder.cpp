#include "BpcDecoder.h"

#include <string.h>

namespace {

uint8_t popcount2Bit(uint8_t value) {
  return static_cast<uint8_t>(((value >> 1) & 0x01U) + (value & 0x01U));
}

}  // namespace

BpcTimingConfig BpcDecoder::defaultConfig() {
  BpcTimingConfig cfg;
  cfg.widthMinMs = 50;
  cfg.widthTh01Ms = 150;
  cfg.widthTh12Ms = 250;
  cfg.widthTh23Ms = 350;
  cfg.widthMaxMs = 460;
  cfg.period1sMinMs = 850;
  cfg.period1sMaxMs = 1150;
  cfg.period2sMinMs = 1750;
  cfg.period2sMaxMs = 2250;
  return cfg;
}

BpcDecoder::BpcDecoder(const BpcTimingConfig &cfg)
    : cfg_(cfg),
      state_(STATE_WAIT_SYNC),
      hasLastPulse_(false),
      lastPulseStartMs_(0),
      lastDeltaMs_(0),
      lastFrameAnchorMs_(0),
      nextIndex_(0),
      glitchInSecCount_(0),
      lastSymbol_(-1),
      lastSymbolIndex_(0),
      lastError_(BPC_ERR_NONE) {
  memset(symbols_, 0, sizeof(symbols_));
  memset(&lastDecodedTime_, 0, sizeof(lastDecodedTime_));
}

void BpcDecoder::reset() {
  state_ = STATE_WAIT_SYNC;
  hasLastPulse_ = false;
  lastPulseStartMs_ = 0;
  lastDeltaMs_ = 0;
  lastFrameAnchorMs_ = 0;
  nextIndex_ = 0;
  glitchInSecCount_ = 0;
  lastSymbol_ = -1;
  lastSymbolIndex_ = 0;
  lastError_ = BPC_ERR_NONE;
  memset(symbols_, 0, sizeof(symbols_));
}

int8_t BpcDecoder::pulseWidthToSymbol(uint32_t widthMs, const BpcTimingConfig &cfg) {
  if (widthMs < cfg.widthMinMs || widthMs > cfg.widthMaxMs) {
    return -1;
  }
  if (widthMs < cfg.widthTh01Ms) {
    return 0;
  }
  if (widthMs < cfg.widthTh12Ms) {
    return 1;
  }
  if (widthMs < cfg.widthTh23Ms) {
    return 2;
  }
  return 3;
}

uint8_t BpcDecoder::popcountSymbols(const uint8_t sym[20], uint8_t startIdx, uint8_t endIdx) {
  uint8_t count = 0;
  for (uint8_t i = startIdx; i <= endIdx && i < 20; ++i) {
    count = static_cast<uint8_t>(count + popcount2Bit(sym[i] & 0x03U));
  }
  return count;
}

bool BpcDecoder::isLeapYear(uint16_t year) {
  return ((year % 4U == 0U) && (year % 100U != 0U)) || (year % 400U == 0U);
}

uint8_t BpcDecoder::daysInMonth(uint16_t year, uint8_t month) {
  static const uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) {
    return 0;
  }
  if (month == 2 && isLeapYear(year)) {
    return 29;
  }
  return kDays[month - 1];
}

void BpcDecoder::advanceOneSecond(BpcTime &t) {
  ++t.second;
  if (t.second >= 60) {
    t.second = 0;
    ++t.minute;
    if (t.minute >= 60) {
      t.minute = 0;
      ++t.hour;
      if (t.hour >= 24) {
        t.hour = 0;
        if (t.weekday >= 1 && t.weekday <= 7) {
          t.weekday = static_cast<uint8_t>((t.weekday % 7U) + 1U);
        }
        ++t.day;
        if (t.day > daysInMonth(t.year, t.month)) {
          t.day = 1;
          ++t.month;
          if (t.month > 12) {
            t.month = 1;
            ++t.year;
          }
        }
      }
    }
  }
  t.frameIndex = static_cast<uint8_t>(t.second / 20U);
  t.isPm = (t.hour >= 12);
}

bool BpcDecoder::isConsecutiveFrame(const BpcTime &prev, const BpcTime &curr) {
  BpcTime expected = prev;
  for (uint8_t i = 0; i < 20; ++i) {
    advanceOneSecond(expected);
  }
  return expected.year == curr.year &&
         expected.month == curr.month &&
         expected.day == curr.day &&
         expected.weekday == curr.weekday &&
         expected.hour == curr.hour &&
         expected.minute == curr.minute &&
         expected.second == curr.second;
}

uint8_t BpcDecoder::toBcd(uint8_t value) {
  if (value > 99) {
    value = static_cast<uint8_t>(value % 100U);
  }
  return static_cast<uint8_t>(((value / 10U) << 4) | (value % 10U));
}

bool BpcDecoder::decodeSymbols(const uint8_t sym[20], BpcTime &out, BpcDecodeError *err) {
  if (err != nullptr) {
    *err = BPC_ERR_NONE;
  }

  for (uint8_t i = 1; i < 20; ++i) {
    if (sym[i] > 3) {
      if (err != nullptr) {
        *err = BPC_ERR_RANGE;
      }
      return false;
    }
  }

  // P1 (sym[1]): frame index within minute (0, 1, or 2)
  const uint8_t frameIndex = sym[1];
  if (frameIndex > 2) {
    if (err != nullptr) {
      *err = BPC_ERR_P1;
    }
    return false;
  }

  // P3 (sym[10]): bit 1 = AM/PM (0=AM, 1=PM), bit 0 = even parity over sym[1..9]
  const uint8_t p3 = sym[10];
  const uint8_t p3ParityExpected = static_cast<uint8_t>(popcountSymbols(sym, 1, 9) & 0x01U);
  if ((p3 & 0x01U) != p3ParityExpected) {
    if (err != nullptr) {
      *err = BPC_ERR_PARITY_P3;
    }
    return false;
  }

  // P4 (sym[19]): bit 1 = year MSB (+64), bit 0 = even parity over sym[11..18]
  const uint8_t p4 = sym[19];
  const uint8_t p4ParityExpected = static_cast<uint8_t>(popcountSymbols(sym, 11, 18) & 0x01U);
  if ((p4 & 0x01U) != p4ParityExpected) {
    if (err != nullptr) {
      *err = BPC_ERR_PARITY_P4;
    }
    return false;
  }

  const bool isPm = (p3 & 0x02U) != 0;
  const uint8_t hourRaw = static_cast<uint8_t>((sym[3] << 2) | sym[4]);
  const uint8_t minute = static_cast<uint8_t>((sym[5] << 4) | (sym[6] << 2) | sym[7]);
  const uint8_t weekday = static_cast<uint8_t>((sym[8] << 2) | sym[9]);
  const uint8_t day = static_cast<uint8_t>((sym[11] << 4) | (sym[12] << 2) | sym[13]);
  const uint8_t month = static_cast<uint8_t>((sym[14] << 2) | sym[15]);
  const uint8_t yearLow = static_cast<uint8_t>((sym[16] << 4) | (sym[17] << 2) | sym[18]);
  const uint8_t yearOffset = static_cast<uint8_t>(yearLow + ((p4 & 0x02U) ? 64U : 0U));
  const uint16_t year = static_cast<uint16_t>(2000U + yearOffset);

  if (hourRaw > 12 || minute > 59 || weekday < 1 || weekday > 7 ||
      month < 1 || month > 12 || yearOffset > 99) {
    if (err != nullptr) {
      *err = BPC_ERR_RANGE;
    }
    return false;
  }

  const uint8_t maxDay = daysInMonth(year, month);
  if (day < 1 || day > maxDay) {
    if (err != nullptr) {
      *err = BPC_ERR_RANGE;
    }
    return false;
  }

  // Handle both 0..11 and 1..12 hour encoding conventions safely.
  const uint8_t hour = static_cast<uint8_t>((hourRaw % 12U) + (isPm ? 12U : 0U));

  out.year = year;
  out.month = month;
  out.day = day;
  out.weekday = weekday;
  out.hour = hour;
  out.minute = minute;
  out.second = static_cast<uint8_t>(frameIndex * 20U + 19U);
  out.frameIndex = frameIndex;
  out.isPm = isPm;
  memcpy(out.rawSymbols, sym, 20);
  return true;
}

bool BpcDecoder::encodeSymbols(const BpcTime &t, uint8_t sym[20], bool useHour12ForMidnightNoon) {
  if (t.year < 2000 || t.year > 2099 || t.month < 1 || t.month > 12 ||
      t.day < 1 || t.day > daysInMonth(t.year, t.month) ||
      t.weekday < 1 || t.weekday > 7 || t.hour > 23 || t.minute > 59) {
    return false;
  }

  const uint8_t frameIndex = static_cast<uint8_t>(t.second / 20U);
  if (frameIndex > 2) {
    return false;
  }

  const bool isPm = (t.hour >= 12);
  uint8_t hourRaw = static_cast<uint8_t>(t.hour % 12U);
  if (useHour12ForMidnightNoon && hourRaw == 0) {
    hourRaw = 12;
  }

  const uint8_t yearOffset = static_cast<uint8_t>(t.year - 2000U);
  const uint8_t yearLow = static_cast<uint8_t>(yearOffset & 0x3FU);
  const uint8_t yearMsb = static_cast<uint8_t>((yearOffset >= 64U) ? 1U : 0U);

  memset(sym, 0, 20);
  sym[0] = 0;  // P0 missing pulse
  sym[1] = frameIndex;
  sym[2] = 0;  // P2 reserved
  sym[3] = static_cast<uint8_t>((hourRaw >> 2) & 0x03U);
  sym[4] = static_cast<uint8_t>(hourRaw & 0x03U);
  sym[5] = static_cast<uint8_t>((t.minute >> 4) & 0x03U);
  sym[6] = static_cast<uint8_t>((t.minute >> 2) & 0x03U);
  sym[7] = static_cast<uint8_t>(t.minute & 0x03U);
  sym[8] = static_cast<uint8_t>((t.weekday >> 2) & 0x03U);
  sym[9] = static_cast<uint8_t>(t.weekday & 0x03U);

  const uint8_t p3Parity = static_cast<uint8_t>(popcountSymbols(sym, 1, 9) & 0x01U);
  sym[10] = static_cast<uint8_t>((isPm ? 0x02U : 0x00U) | p3Parity);

  sym[11] = static_cast<uint8_t>((t.day >> 4) & 0x03U);
  sym[12] = static_cast<uint8_t>((t.day >> 2) & 0x03U);
  sym[13] = static_cast<uint8_t>(t.day & 0x03U);
  sym[14] = static_cast<uint8_t>((t.month >> 2) & 0x03U);
  sym[15] = static_cast<uint8_t>(t.month & 0x03U);
  sym[16] = static_cast<uint8_t>((yearLow >> 4) & 0x03U);
  sym[17] = static_cast<uint8_t>((yearLow >> 2) & 0x03U);
  sym[18] = static_cast<uint8_t>(yearLow & 0x03U);

  const uint8_t p4Parity = static_cast<uint8_t>(popcountSymbols(sym, 11, 18) & 0x01U);
  sym[19] = static_cast<uint8_t>((yearMsb ? 0x02U : 0x00U) | p4Parity);
  return true;
}

BpcFeedResult BpcDecoder::feedPulse(uint32_t pulseStartMs, uint32_t widthMs) {
  lastSymbol_ = -1;

  // Reject short noise spikes without disturbing pulse timing reference.
  if (widthMs < cfg_.widthMinMs) {
    return BPC_FEED_GLITCH;
  }

  // Overly wide pulse invalidates frame synchronization.
  if (widthMs > cfg_.widthMaxMs) {
    state_ = STATE_WAIT_SYNC;
    nextIndex_ = 0;
    glitchInSecCount_ = 0;
    lastPulseStartMs_ = pulseStartMs;
    hasLastPulse_ = true;
    lastDeltaMs_ = 0;
    return BPC_FEED_INVALID_WIDTH;
  }

  const int8_t sym = pulseWidthToSymbol(widthMs, cfg_);
  if (sym < 0) {
    return BPC_FEED_INVALID_WIDTH;
  }

  if (!hasLastPulse_) {
    hasLastPulse_ = true;
    lastPulseStartMs_ = pulseStartMs;
    lastDeltaMs_ = 0;
    state_ = STATE_WAIT_SYNC;
    nextIndex_ = 0;
    glitchInSecCount_ = 0;
    return BPC_FEED_WAIT_SYNC;
  }

  const uint32_t deltaStartMs = static_cast<uint32_t>(pulseStartMs - lastPulseStartMs_);
  lastDeltaMs_ = deltaStartMs;

  // 2-second gap indicates P0 missing pulse; current pulse is sym[1] (P1).
  if (deltaStartMs >= cfg_.period2sMinMs && deltaStartMs <= cfg_.period2sMaxMs) {
    memset(symbols_, 0, sizeof(symbols_));
    symbols_[0] = 0;
    symbols_[1] = static_cast<uint8_t>(sym);
    nextIndex_ = 2;
    glitchInSecCount_ = 0;
    state_ = STATE_RECEIVING;
    lastPulseStartMs_ = pulseStartMs;
    lastSymbol_ = sym;
    lastSymbolIndex_ = 1;
    return BPC_FEED_FRAME_START;
  }

  if (state_ == STATE_RECEIVING) {
    if (deltaStartMs >= cfg_.period1sMinMs && deltaStartMs <= cfg_.period1sMaxMs) {
      const uint8_t idx = nextIndex_;
      symbols_[idx] = static_cast<uint8_t>(sym);
      ++nextIndex_;
      glitchInSecCount_ = 0;
      lastPulseStartMs_ = pulseStartMs;
      lastSymbol_ = sym;
      lastSymbolIndex_ = idx;

      if (nextIndex_ == 20) {
        lastFrameAnchorMs_ = pulseStartMs;
        const bool ok = decodeSymbols(symbols_, lastDecodedTime_, &lastError_);
        state_ = STATE_WAIT_SYNC;
        nextIndex_ = 0;
        return ok ? BPC_FEED_FRAME_OK : BPC_FEED_FRAME_ERROR;
      }
      return BPC_FEED_SYMBOL;
    }

    // Tolerate at most one spurious mid-second pulse while staying locked to lastPulseStartMs_.
    if (deltaStartMs < cfg_.period1sMinMs) {
      if (glitchInSecCount_ == 0) {
        glitchInSecCount_ = 1;
        return BPC_FEED_GLITCH;
      }
      state_ = STATE_WAIT_SYNC;
      nextIndex_ = 0;
      glitchInSecCount_ = 0;
      lastPulseStartMs_ = pulseStartMs;
      return BPC_FEED_SYNC_LOST;
    }

    // Gap exceeded expected 1 s window (and wasn't a valid 2 s P0 gap).
    state_ = STATE_WAIT_SYNC;
    nextIndex_ = 0;
    glitchInSecCount_ = 0;
    lastPulseStartMs_ = pulseStartMs;
    return BPC_FEED_SYNC_LOST;
  }

  lastPulseStartMs_ = pulseStartMs;
  return BPC_FEED_WAIT_SYNC;
}

const char *BpcDecoder::weekdayNameCn(uint8_t weekday) {
  static const char *const kNames[8] = {
      "未知", "周一", "周二", "周三", "周四", "周五", "周六", "周日"};
  if (weekday > 7) {
    return kNames[0];
  }
  return kNames[weekday];
}

const char *BpcDecoder::weekdayNameEn(uint8_t weekday) {
  static const char *const kNames[8] = {
      "UNK", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
  if (weekday > 7) {
    return kNames[0];
  }
  return kNames[weekday];
}

const char *BpcDecoder::errorName(BpcDecodeError err) {
  switch (err) {
    case BPC_ERR_NONE:
      return "OK";
    case BPC_ERR_P1:
      return "INVALID_P1";
    case BPC_ERR_PARITY_P3:
      return "PARITY_P3";
    case BPC_ERR_PARITY_P4:
      return "PARITY_P4";
    case BPC_ERR_RANGE:
      return "OUT_OF_RANGE";
    default:
      return "UNKNOWN";
  }
}
