#pragma once

#include <cstdint>

// Thickest bright page band in the stored side view. Cap it at 8 device pixels.
constexpr int kStackSourceHeftPx = 19;
constexpr int kStackDeviceHeftPx = 8;

// Same pixels as images/ComicStack.h. That header stays in one translation unit,
// because the image is a static array and a second include would copy it into flash.
constexpr int kStackImageWidth = 800;
constexpr int kStackImageHeight = 244;

class HalFile;
class Print;

// Screen-sized 2-bit BMP. `topAlign` keeps a portrait cover flush with the top;
// the sideways X4 path ignores it and uses the centered right-strip crop.
bool composeStackCover(HalFile& coverFile, Print& out, int screenW, int screenH, int strip, bool stripOnRight,
                       bool topAlign = false);
uint8_t comicStackLevel(int sx, int sy);

// Height of the strip under the cover. One source heft stays at most kStackDeviceHeftPx tall.
inline int stackStripHeight(const int screenHeight, const int sourceHeight) {
  if (screenHeight <= 1 || sourceHeight <= 0 || kStackSourceHeftPx <= 0) return 0;
  int strip = sourceHeight * kStackDeviceHeftPx / kStackSourceHeftPx;
  if (strip < 1) strip = 1;
  if (strip > screenHeight - 1) strip = screenHeight - 1;
  return strip;
}

// An X4-prepared cover is already landscape. At 90° the logical bottom is the
// long side of the upright page, so the strip has to sit on the right.
inline bool stackStripOnRight(const bool landscape, const int sourceWidth, const int sourceHeight) {
  return landscape && sourceWidth > 0 && sourceHeight > 0 && sourceWidth >= sourceHeight;
}

// One source row becomes one column, so the page bands stay horizontal upright.
inline void rightStripStackPixel(const int x, const int y, const int coverW, const int screenH, const int strip,
                                 const int srcW, const int srcH, int& srcX, int& srcY) {
  srcX = 0;
  srcY = 0;
  if (screenH <= 0 || strip <= 0 || srcW <= 0 || srcH <= 0 || x < coverW) return;
  srcY = (x - coverW) * srcH / strip;
  srcX = (screenH - 1 - y) * srcW / screenH;
  if (srcX < 0) srcX = 0;
  if (srcY < 0) srcY = 0;
  if (srcX >= srcW) srcX = srcW - 1;
  if (srcY >= srcH) srcY = srcH - 1;
}

// Crop-to-fill. One scale covers the destination; the overflow is centered and dropped.
inline void coverSourcePixel(const int destX, const int destY, const int destW, const int destH, const int srcW,
                             const int srcH, int& srcX, int& srcY) {
  srcX = 0;
  srcY = 0;
  if (destW <= 0 || destH <= 0 || srcW <= 0 || srcH <= 0) return;

  const bool scaleToWidth = static_cast<int64_t>(destW) * srcH >= static_cast<int64_t>(destH) * srcW;
  if (scaleToWidth) {
    const int scaledH = static_cast<int>((static_cast<int64_t>(srcH) * destW) / srcW);
    int y0 = (scaledH - destH) / 2;
    if (y0 < 0) y0 = 0;
    srcX = static_cast<int>((static_cast<int64_t>(destX) * srcW) / destW);
    srcY = static_cast<int>((static_cast<int64_t>(destY + y0) * srcW) / destW);
  } else {
    const int scaledW = static_cast<int>((static_cast<int64_t>(srcW) * destH) / srcH);
    int x0 = (scaledW - destW) / 2;
    if (x0 < 0) x0 = 0;
    srcX = static_cast<int>((static_cast<int64_t>(destX + x0) * srcH) / destH);
    srcY = static_cast<int>((static_cast<int64_t>(destY) * srcH) / destH);
  }
  if (srcX < 0) srcX = 0;
  if (srcY < 0) srcY = 0;
  if (srcX >= srcW) srcX = srcW - 1;
  if (srcY >= srcH) srcY = srcH - 1;
}

// Same fill as coverSourcePixel, but extra height is dropped from the bottom
// so the cover stays flush with the top of the page.
inline void coverSourcePixelTop(const int destX, const int destY, const int destW, const int destH, const int srcW,
                                const int srcH, int& srcX, int& srcY) {
  srcX = 0;
  srcY = 0;
  if (destW <= 0 || destH <= 0 || srcW <= 0 || srcH <= 0) return;

  const bool scaleToWidth = static_cast<int64_t>(destW) * srcH >= static_cast<int64_t>(destH) * srcW;
  if (scaleToWidth) {
    srcX = static_cast<int>((static_cast<int64_t>(destX) * srcW) / destW);
    srcY = static_cast<int>((static_cast<int64_t>(destY) * srcW) / destW);
  } else {
    const int scaledW = static_cast<int>((static_cast<int64_t>(srcW) * destH) / srcH);
    int x0 = (scaledW - destW) / 2;
    if (x0 < 0) x0 = 0;
    srcX = static_cast<int>((static_cast<int64_t>(destX + x0) * srcH) / destH);
    srcY = static_cast<int>((static_cast<int64_t>(destY) * srcH) / destH);
  }
  if (srcX < 0) srcX = 0;
  if (srcY < 0) srcY = 0;
  if (srcX >= srcW) srcX = srcW - 1;
  if (srcY >= srcH) srcY = srcH - 1;
}
