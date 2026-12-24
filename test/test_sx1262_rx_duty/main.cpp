#include <gtest/gtest.h>
#include <helpers/radiolib/SX1262RxDutyCycle.h>

TEST(SX1262RxDuty, NarrowProfileIncludesTcxoStartup) {
  SX1262RxDutyCycle window{};
  ASSERT_TRUE(sx1262RxDutyCycle(8, 62.5f, 6000, window));
  EXPECT_EQ(52016u, window.rx_us);
  EXPECT_EQ(23750u, window.sleep_us);
}

TEST(SX1262RxDuty, RequiresAtLeastSixteenSleepTicksAfterStartup) {
  SX1262RxDutyCycle window{};
  ASSERT_TRUE(sx1262RxDutyCycle(8, 62.5f, 23506, window));
  EXPECT_EQ(250u, window.sleep_us - 23506);
  EXPECT_FALSE(sx1262RxDutyCycle(8, 62.5f, 23507, window));
  EXPECT_FALSE(sx1262RxDutyCycle(6, 250.0f, 6000, window));
}

TEST(SX1262RxDuty, RejectsInvalidParametersAndTimerOverflow) {
  SX1262RxDutyCycle window{};
  EXPECT_FALSE(sx1262RxDutyCycle(4, 125.0f, 1000, window));
  EXPECT_FALSE(sx1262RxDutyCycle(8, 0.0f, 1000, window));
  EXPECT_FALSE(sx1262RxDutyCycle(8, NAN, 1000, window));
  EXPECT_FALSE(sx1262RxDutyCycle(12, 0.01f, 1000, window));
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
