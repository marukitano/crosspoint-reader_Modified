#pragma once
#include <string>

#include "activities/Activity.h"

class Bitmap;
class Epub;
class HalFile;

class SleepActivity final : public Activity {
 public:
  explicit SleepActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool fromTimeout = false)
      : Activity("Sleep", renderer, mappedInput), fromTimeout(fromTimeout) {}
  void onEnter() override;

 private:
  void renderDefaultSleepScreen() const;
  void renderCustomSleepScreen() const;
  bool renderCustomSleepBmp(const std::string& path) const;
  void renderCoverSleepScreen() const;
  bool prepareBakedStackCover(const Epub& epub, int coverRotation, bool originalThresholds, std::string& path) const;
  bool drawBakedStackCover(const std::string& path, int coverRotation) const;
  bool renderBakedStackCover(const Epub& epub, int coverRotation, bool originalThresholds) const;
  void renderBitmapSleepScreen(const Bitmap& bitmap, bool preserveBackground = false, bool pageStack = false) const;
  bool renderSleepOverlayFile(HalFile& file, const char* pathForLog) const;
  bool renderTransparentOverlayPng(const std::string& path) const;
  bool renderSleepOverlayPath(const std::string& path) const;
  void renderLastScreenSleepScreen() const;
  void renderTransparentCustomSleepScreen() const;
  void renderBlankSleepScreen() const;

  bool fromTimeout = false;
  // Cover + Transparent: the cover under the overlay, and the same cover while its gray planes are redrawn.
  mutable const Bitmap* overlayCover = nullptr;
  mutable const Bitmap* overlayGrayCover = nullptr;
  // Set while Cover + Transparent tries an overlay, so a missing file can draw the baked stack.
  mutable std::string bakedStackPath;
  mutable int bakedStackRotation = 0;
};
