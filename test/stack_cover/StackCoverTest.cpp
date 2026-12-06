#include <gtest/gtest.h>

#include "src/activities/boot_sleep/StackCover.h"

TEST(StackCover, CapsTheThickestBookletAtEightPixels) {
  const int strip = stackStripHeight(800, 244);
  EXPECT_EQ(strip, 244 * kStackDeviceHeftPx / kStackSourceHeftPx);
  EXPECT_EQ(stackStripHeight(480, 244), strip);
  EXPECT_EQ(stackStripHeight(10, 244), 9);
  EXPECT_EQ(stackStripHeight(1, 244), 0);

  int worst = 0;
  for (int start = 0; start + kStackSourceHeftPx <= 244; ++start) {
    int hits = 0;
    for (int row = 0; row < strip; ++row) {
      const int sy = row * 244 / strip;
      if (sy >= start && sy < start + kStackSourceHeftPx) ++hits;
    }
    if (hits > worst) worst = hits;
  }
  EXPECT_LE(worst, kStackDeviceHeftPx);
}

TEST(StackCover, LandscapeCoverPutsTheStripOnTheRight) {
  EXPECT_TRUE(stackStripOnRight(true, 800, 480));
  EXPECT_FALSE(stackStripOnRight(true, 480, 800));
  EXPECT_FALSE(stackStripOnRight(false, 800, 480));

  const int strip = stackStripHeight(800, 244);
  const int coverW = 800 - strip;
  int srcX = -1;
  int srcY = -1;
  rightStripStackPixel(coverW, 479, coverW, 480, strip, 800, 244, srcX, srcY);
  EXPECT_EQ(srcX, 0);
  EXPECT_EQ(srcY, 0);
  const int topBand = srcY;
  rightStripStackPixel(coverW, 0, coverW, 480, strip, 800, 244, srcX, srcY);
  EXPECT_EQ(srcY, topBand);
  EXPECT_GT(srcX, 700);
  rightStripStackPixel(799, 100, coverW, 480, strip, 800, 244, srcX, srcY);
  EXPECT_GT(srcY, 200);
  EXPECT_LT(srcY, 244);
}

TEST(StackCover, TopAlignedCoverKeepsTheTopEdge) {
  int srcX = -1;
  int srcY = -1;
  coverSourcePixelTop(0, 0, 480, 658, 480, 800, srcX, srcY);
  EXPECT_EQ(srcX, 0);
  EXPECT_EQ(srcY, 0);
  coverSourcePixelTop(479, 657, 480, 658, 480, 800, srcX, srcY);
  EXPECT_EQ(srcX, 479);
  EXPECT_LT(srcY, 700);

  coverSourcePixel(0, 0, 480, 658, 480, 800, srcX, srcY);
  EXPECT_GT(srcY, 0);
}

TEST(StackCover, CropsTheScaledCoverIntoTheRectangle) {
  int srcX = -1;
  int srcY = -1;
  coverSourcePixel(0, 0, 480, 678, 480, 720, srcX, srcY);
  EXPECT_EQ(srcX, 0);
  EXPECT_EQ(srcY, 21);
  coverSourcePixel(479, 677, 480, 678, 480, 720, srcX, srcY);
  EXPECT_EQ(srcX, 479);
  EXPECT_EQ(srcY, 698);

  coverSourcePixel(0, 0, 480, 400, 800, 400, srcX, srcY);
  EXPECT_EQ(srcX, 160);
  EXPECT_EQ(srcY, 0);
  coverSourcePixel(479, 399, 480, 400, 800, 400, srcX, srcY);
  EXPECT_EQ(srcX, 639);
  EXPECT_EQ(srcY, 399);
}

TEST(StackCover, EveryDestinationPixelLandsInTheSource) {
  const int cases[][4] = {{480, 678, 480, 720}, {480, 678, 533, 800}, {800, 358, 600, 900}, {10, 10, 3, 3}};
  for (const auto& box : cases) {
    for (int y = 0; y < box[1]; ++y) {
      for (int x = 0; x < box[0]; ++x) {
        int srcX = 0;
        int srcY = 0;
        coverSourcePixel(x, y, box[0], box[1], box[2], box[3], srcX, srcY);
        ASSERT_GE(srcX, 0);
        ASSERT_LT(srcX, box[2]);
        ASSERT_GE(srcY, 0);
        ASSERT_LT(srcY, box[3]);
      }
    }
  }
}
