#pragma once

#include <HalStorage.h>

class Print;

class GifToBmpConverter {
  static bool gifFileToBmpStreamInternal(HalFile& gifFile, Print& bmpOut, int targetWidth, int targetHeight,
                                         bool oneBit, bool crop = true, bool originalThresholds = false,
                                         bool fillScreen = false);

 public:
  static bool gifFileToBmpStream(HalFile& gifFile, Print& bmpOut, bool crop = true, bool originalThresholds = false,
                                 bool landscape = false, bool fillScreen = false);
  static bool gifFileTo1BitBmpStreamWithSize(HalFile& gifFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight);
};
