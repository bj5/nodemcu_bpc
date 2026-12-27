#include <stdio.h>
#include <string.h>

#include "BpcDecoder.h"

#ifdef PIO_UNIT_TESTING
#include <unity.h>
#else
#include <assert.h>
#define TEST_ASSERT_TRUE(cond) assert(cond)
#define TEST_ASSERT_FALSE(cond) assert(!(cond))
#define TEST_ASSERT_EQUAL_UINT8(expected, actual) assert(static_cast<uint8_t>(expected) == static_cast<uint8_t>(actual))
#define TEST_ASSERT_EQUAL_UINT16(expected, actual) assert(static_cast<uint16_t>(expected) == static_cast<uint16_t>(actual))
#define TEST_ASSERT_EQUAL_INT(expected, actual) assert(static_cast<int>(expected) == static_cast<int>(actual))
#endif

static BpcTime makeTime(uint16_t year, uint8_t month, uint8_t day, uint8_t weekday,
                        uint8_t hour, uint8_t minute, uint8_t second) {
  BpcTime t;
  memset(&t, 0, sizeof(t));
  t.year = year;
  t.month = month;
  t.day = day;
  t.weekday = weekday;
  t.hour = hour;
  t.minute = minute;
  t.second = second;
  t.frameIndex = static_cast<uint8_t>(second / 20U);
  t.isPm = (hour >= 12);
  return t;
}

static void assertTimeEqual(const BpcTime &exp, const BpcTime &act) {
  TEST_ASSERT_EQUAL_UINT16(exp.year, act.year);
  TEST_ASSERT_EQUAL_UINT8(exp.month, act.month);
  TEST_ASSERT_EQUAL_UINT8(exp.day, act.day);
  TEST_ASSERT_EQUAL_UINT8(exp.weekday, act.weekday);
  TEST_ASSERT_EQUAL_UINT8(exp.hour, act.hour);
  TEST_ASSERT_EQUAL_UINT8(exp.minute, act.minute);
  TEST_ASSERT_EQUAL_UINT8(exp.second, act.second);
  TEST_ASSERT_EQUAL_UINT8(exp.frameIndex, act.frameIndex);
  TEST_ASSERT_TRUE(exp.isPm == act.isPm);
}

static void test_decode_pm_frame_p1_0() {
  const BpcTime expected = makeTime(2026, 12, 27, 7, 20, 56, 19);
  uint8_t sym[20];
  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(expected, sym));

  BpcTime decoded;
  BpcDecodeError err = BPC_ERR_NONE;
  TEST_ASSERT_TRUE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_NONE, err);
  assertTimeEqual(expected, decoded);
}

static void test_decode_midnight_am_p1_1() {
  const BpcTime expected = makeTime(2026, 1, 1, 4, 0, 0, 39);
  uint8_t sym[20];

  // Test both 0..11 (hourRaw=0) and 1..12 (hourRaw=12) conventions.
  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(expected, sym, false));
  BpcTime decoded;
  TEST_ASSERT_TRUE(BpcDecoder::decodeSymbols(sym, decoded));
  assertTimeEqual(expected, decoded);

  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(expected, sym, true));
  TEST_ASSERT_TRUE(BpcDecoder::decodeSymbols(sym, decoded));
  assertTimeEqual(expected, decoded);
}

static void test_decode_noon_pm_p1_2() {
  const BpcTime expected = makeTime(2026, 6, 15, 1, 12, 30, 59);
  uint8_t sym[20];

  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(expected, sym, false));
  BpcTime decoded;
  TEST_ASSERT_TRUE(BpcDecoder::decodeSymbols(sym, decoded));
  assertTimeEqual(expected, decoded);

  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(expected, sym, true));
  TEST_ASSERT_TRUE(BpcDecoder::decodeSymbols(sym, decoded));
  assertTimeEqual(expected, decoded);
}

static void test_decode_leap_year_msb64() {
  const BpcTime expected = makeTime(2064, 2, 29, 5, 23, 59, 59);
  uint8_t sym[20];
  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(expected, sym));
  TEST_ASSERT_TRUE((sym[19] & 0x02U) != 0);

  BpcTime decoded;
  BpcDecodeError err = BPC_ERR_NONE;
  TEST_ASSERT_TRUE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_NONE, err);
  assertTimeEqual(expected, decoded);
}

static void test_parity_error_rejection() {
  const BpcTime sample = makeTime(2026, 12, 27, 7, 20, 56, 19);
  uint8_t sym[20];
  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(sample, sym));

  sym[10] ^= 0x01U;  // Flip P3 parity bit
  BpcTime decoded;
  BpcDecodeError err = BPC_ERR_NONE;
  TEST_ASSERT_FALSE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_PARITY_P3, err);

  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(sample, sym));
  sym[19] ^= 0x01U;  // Flip P4 parity bit
  TEST_ASSERT_FALSE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_PARITY_P4, err);
}

static void test_invalid_calendar_rejection() {
  uint8_t sym[20];
  BpcTime decoded;
  BpcDecodeError err = BPC_ERR_NONE;

  // Helper: construct raw frame with valid parity for invalid fields.
  const auto finalizeParity = [](uint8_t s[20], bool isPm, bool yearMsb) {
    s[10] = static_cast<uint8_t>((isPm ? 0x02U : 0x00U) | (BpcDecoder::popcountSymbols(s, 1, 9) & 0x01U));
    s[19] = static_cast<uint8_t>((yearMsb ? 0x02U : 0x00U) | (BpcDecoder::popcountSymbols(s, 11, 18) & 0x01U));
  };

  // 2025-02-29 (non-leap year)
  memset(sym, 0, sizeof(sym));
  sym[1] = 0;  // P1=0
  sym[8] = 1; sym[9] = 2;                 // weekday=6 (Sat)
  sym[11] = 1; sym[12] = 3; sym[13] = 1;  // day=29
  sym[14] = 0; sym[15] = 2;               // month=2
  sym[16] = 1; sym[17] = 2; sym[18] = 1;  // year=25
  finalizeParity(sym, false, false);
  TEST_ASSERT_FALSE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_RANGE, err);

  // month=13
  sym[11] = 0; sym[12] = 0; sym[13] = 1;  // day=1
  sym[14] = 3; sym[15] = 1;               // month=13
  finalizeParity(sym, false, false);
  TEST_ASSERT_FALSE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_RANGE, err);

  // minute=60
  sym[14] = 0; sym[15] = 1;               // month=1
  sym[5] = 3; sym[6] = 3; sym[7] = 0;     // minute=60
  finalizeParity(sym, false, false);
  TEST_ASSERT_FALSE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_RANGE, err);

  // P1=3
  sym[1] = 3;
  sym[5] = 0; sym[6] = 0; sym[7] = 0;
  finalizeParity(sym, false, false);
  TEST_ASSERT_FALSE(BpcDecoder::decodeSymbols(sym, decoded, &err));
  TEST_ASSERT_EQUAL_INT(BPC_ERR_P1, err);
}

static void feedFrame(BpcDecoder &dec, uint32_t frameStartMs, const uint8_t sym[20],
                      bool injectGlitch, BpcFeedResult &finalRes) {
  finalRes = BPC_FEED_WAIT_SYNC;
  // Trailing pulse from previous frame's second 19 to establish 2s P0 gap
  dec.feedPulse(frameStartMs - 1000UL, 100);
  for (uint8_t i = 1; i < 20; ++i) {
    const uint32_t pulseMs = frameStartMs + static_cast<uint32_t>(i) * 1000UL;
    const uint32_t widthMs = static_cast<uint32_t>(sym[i] + 1U) * 100UL;
    finalRes = dec.feedPulse(pulseMs, widthMs);
    if (injectGlitch && i == 7) {
      const BpcFeedResult g = dec.feedPulse(pulseMs + 500UL, 20UL);
      TEST_ASSERT_EQUAL_INT(BPC_FEED_GLITCH, g);
    }
  }
}

static void test_stream_feed_glitch_and_year_rollover() {
  BpcDecoder dec;
  const BpcTime frame1 = makeTime(2026, 12, 31, 4, 23, 59, 59);
  const BpcTime frame2 = makeTime(2027, 1, 1, 5, 0, 0, 19);

  uint8_t sym1[20], sym2[20];
  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(frame1, sym1));
  TEST_ASSERT_TRUE(BpcDecoder::encodeSymbols(frame2, sym2));

  BpcFeedResult res = BPC_FEED_WAIT_SYNC;
  feedFrame(dec, 10000UL, sym1, true, res);
  TEST_ASSERT_EQUAL_INT(BPC_FEED_FRAME_OK, res);
  const BpcTime d1 = dec.getLastDecodedTime();
  assertTimeEqual(frame1, d1);

  feedFrame(dec, 30000UL, sym2, false, res);
  TEST_ASSERT_EQUAL_INT(BPC_FEED_FRAME_OK, res);
  const BpcTime d2 = dec.getLastDecodedTime();
  assertTimeEqual(frame2, d2);

  TEST_ASSERT_TRUE(BpcDecoder::isConsecutiveFrame(d1, d2));
  TEST_ASSERT_EQUAL_UINT8(0x26, BpcDecoder::toBcd(26));
  TEST_ASSERT_EQUAL_UINT8(0x59, BpcDecoder::toBcd(59));
}

#ifdef PIO_UNIT_TESTING
void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_decode_pm_frame_p1_0);
  RUN_TEST(test_decode_midnight_am_p1_1);
  RUN_TEST(test_decode_noon_pm_p1_2);
  RUN_TEST(test_decode_leap_year_msb64);
  RUN_TEST(test_parity_error_rejection);
  RUN_TEST(test_invalid_calendar_rejection);
  RUN_TEST(test_stream_feed_glitch_and_year_rollover);
  return UNITY_END();
}
#else
int main() {
  test_decode_pm_frame_p1_0();
  test_decode_midnight_am_p1_1();
  test_decode_noon_pm_p1_2();
  test_decode_leap_year_msb64();
  test_parity_error_rejection();
  test_invalid_calendar_rejection();
  test_stream_feed_glitch_and_year_rollover();
  printf("ALL 7 BPC DECODER TESTS PASSED\n");
  return 0;
}
#endif
