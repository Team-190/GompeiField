#include "gompeifield/manifest/duration.hpp"

#include <gtest/gtest.h>

using gompeifield::manifest::parseDuration;
using std::chrono::milliseconds;

TEST(Duration, ParsesEachUnit) {
  EXPECT_EQ(parseDuration("500ms"), milliseconds{500});
  EXPECT_EQ(parseDuration("15s"), milliseconds{15'000});
  EXPECT_EQ(parseDuration("2m"), milliseconds{120'000});
  EXPECT_EQ(parseDuration("0s"), milliseconds{0});
}

TEST(Duration, RejectsBadInput) {
  for (const char* text : {"", "s", "15", "15 s", "1.5s", "-1s", "15h", "15sec", "ms15"}) {
    EXPECT_FALSE(parseDuration(text).has_value()) << text;
  }
}

TEST(Duration, RejectsOverflow) {
  EXPECT_FALSE(parseDuration("99999999999999999999ms").has_value());
  EXPECT_FALSE(parseDuration("9223372036854775807m").has_value());
  EXPECT_TRUE(parseDuration("9223372036854775807ms").has_value());
}
