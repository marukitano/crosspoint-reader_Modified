#include "ShelfCover.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <Xtc.h>
#include <Xtc/XtcTypes.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>

#include "activities/boot_sleep/StackCover.h"

namespace {

std::string bookCacheDirectory(const std::string& bookPath) {
  if (bookPath.empty() || !FsHelpers::hasShelfBookExtension(bookPath)) return {};
  if (FsHelpers::hasXtcExtension(bookPath)) {
    const auto xtc = makeUniqueNoThrow<Xtc>(bookPath, "/.crosspoint");
    return xtc ? xtc->getCachePath() : std::string{};
  }
  const auto epub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");
  return epub ? epub->getCachePath() : std::string{};
}

std::string shelfCachePath(const std::string& cacheDir) { return cacheDir + "/cover_shelf.bmp"; }

bool shelfFileMatches(const std::string& path, const int panelW, const int panelH) {
  HalFile file;
  if (!Storage.openFileForRead("HOME", path, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;
  const int width = bitmap.getWidth();
  const int height = bitmap.getHeight();
  if (file.size() < static_cast<uint64_t>(bitmap.getDataOffset()) +
                        static_cast<uint64_t>(bitmap.getRowBytes()) * height) return false;
  return (width == panelW && height == panelH) || (width == panelH && height == panelW);
}

// Writes cover_shelf.bmp from an existing cover BMP. The source file stays.
bool writeShelfFromSource(const std::string& sourceBmp, const std::string& destPath) {
  const int panelW = display.getDisplayWidth();
  const int panelH = display.getDisplayHeight();

  HalFile src;
  if (!Storage.openFileForRead("HOME", sourceBmp, src)) return false;
  bool sourceLandscape = false;
  {
    Bitmap probe(src);
    if (probe.parseHeaders() != BmpReaderError::Ok) {
      src.close();
      return false;
    }
    sourceLandscape = probe.getWidth() >= probe.getHeight();
  }

  const int screenW = sourceLandscape ? panelW : panelH;
  const int screenH = sourceLandscape ? panelH : panelW;
  const int strip = stackStripHeight(screenH, kStackImageHeight);
  if (strip <= 0) {
    src.close();
    return false;
  }

  const std::string tmpOut = destPath + ".tmp";
  Storage.remove(tmpOut.c_str());
  HalFile dst;
  if (!Storage.openFileForWrite("HOME", tmpOut, dst)) {
    src.close();
    return false;
  }

  const bool composed = composeStackCover(src, dst, screenW, screenH, strip, sourceLandscape, !sourceLandscape);
  const bool srcClosed = src.close();
  const bool dstClosed = dst.close();
  if (!composed || !srcClosed || !dstClosed || !Storage.rename(tmpOut.c_str(), destPath.c_str())) {
    Storage.remove(tmpOut.c_str());
    Storage.remove(destPath.c_str());
    LOG_ERR("HOME", "Shelf cover compose failed");
    return false;
  }

  return true;
}

bool prepareShelfCover(const std::string& bookPath, const std::string& path) {
  if (shelfFileMatches(path, display.getDisplayWidth(), display.getDisplayHeight())) return true;

  if (FsHelpers::hasXtcExtension(bookPath)) {
    auto xtc = makeUniqueNoThrow<Xtc>(bookPath, "/.crosspoint");
    if (!xtc) {
      LOG_ERR("HOME", "OOM: shelf XTC");
      return false;
    }
    // cover.bmp is the first page. Sleep still uses that file as it is.
    if (!Storage.exists(xtc->getCoverBmpPath().c_str())) {
      if (!xtc->load() || !xtc->generateCoverBmp()) {
        LOG_ERR("HOME", "Shelf XTC cover failed");
        return false;
      }
    }
    Storage.remove(path.c_str());
    return writeShelfFromSource(xtc->getCoverBmpPath(), path);
  }

  auto epub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");
  if (!epub) {
    LOG_ERR("HOME", "OOM: shelf EPUB");
    return false;
  }

  const int panelW = display.getDisplayWidth();
  const int panelH = display.getDisplayHeight();
  Storage.remove(path.c_str());

  if (!epub->load(true, true)) {
    LOG_ERR("HOME", "Shelf cover metadata failed");
    return false;
  }

  const std::string tempCover = epub->getCachePath() + "/.cover_shelf_src.bmp";
  Storage.remove(tempCover.c_str());
  if (!epub->generateCoverBmpSized(tempCover, panelW, panelH, true, false)) {
    Storage.remove(tempCover.c_str());
    LOG_ERR("HOME", "Shelf cover source failed");
    return false;
  }

  const bool written = writeShelfFromSource(tempCover, path);
  Storage.remove(tempCover.c_str());
  return written;
}


std::string xtgCachePath(const std::string& cacheDir) { return cacheDir + "/cover_shelf_v1.xtg"; }

void drawXtgRow(GfxRenderer& renderer, const uint8_t* pixels, const int width, const int y) {
  for (int x = 0; x < width; ++x) {
    if (!(pixels[x >> 3] & (0x80 >> (x & 7)))) renderer.drawPixel(x, y);
  }
}

template <typename EmitRow>
bool ditherShelfRows(const Bitmap& bitmap, EmitRow emit) {
  const int width = bitmap.getWidth();
  const int stride = (width + 7) / 8;
  const auto scratch = makeUniqueNoThrow<uint8_t[]>(bitmap.getRowBytes() + width + stride);
  if (!scratch) return false;
  Atkinson1BitDitherer dither(width);
  auto* gray = scratch.get() + bitmap.getRowBytes();
  auto* packed = gray + width;

  for (int y = 0; y < bitmap.getHeight(); ++y) {
    if (bitmap.readRowGray(y, gray, scratch.get()) != BmpReaderError::Ok) return false;
    memset(packed, 0, stride);
    for (int x = 0; x < width; ++x) {
      const uint8_t pixel = dither.isValid() ? dither.processPixel(gray[x], x) : quantize1bit(gray[x], x, y);
      packed[x >> 3] |= pixel << (7 - (x & 7));
    }
    dither.nextRow();
    if (!emit(packed, stride, y)) return false;
    if ((y & 31) == 31) vTaskDelay(1);
  }
  return true;
}

bool writeXtg(const std::string& source, HalFile& out) {
  HalFile file;
  if (!Storage.openFileForRead("HOME", source, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;

  xtc::XtgPageHeader header{};
  header.magic = xtc::XTG_MAGIC;
  header.width = bitmap.getWidth();
  header.height = bitmap.getHeight();
  header.dataSize = static_cast<uint32_t>((header.width + 7) / 8) * header.height;
  if (out.write(&header, sizeof(header)) != sizeof(header)) return false;
  return ditherShelfRows(bitmap, [&](const uint8_t* row, const int stride, int) {
    return out.write(row, stride) == static_cast<size_t>(stride);
  });
}

bool orientShelf(GfxRenderer& renderer, const int width, const int height) {
  const int panelW = renderer.getDisplayWidth();
  const int panelH = renderer.getDisplayHeight();
  const bool landscape = width == panelW && height == panelH;
  if (!landscape && (width != panelH || height != panelW)) return false;
  renderer.setOrientation(landscape ? GfxRenderer::Orientation::LandscapeCounterClockwise
                                    : GfxRenderer::Orientation::Portrait);
  return true;
}

}  // namespace

std::string shelfBmpPath(const std::string& bookPath) {
  const auto cacheDir = bookCacheDirectory(bookPath);
  return cacheDir.empty() ? std::string{} : shelfCachePath(cacheDir);
}

std::string shelfXtgPath(const std::string& bookPath) {
  const std::string cacheDir = bookCacheDirectory(bookPath);
  return cacheDir.empty() ? std::string{} : xtgCachePath(cacheDir);
}

bool prepareShelfXtg(const std::string& bookPath) {
  const std::string cacheDir = bookCacheDirectory(bookPath);
  if (cacheDir.empty()) return false;
  const auto bmpPath = shelfCachePath(cacheDir);
  if (!prepareShelfCover(bookPath, bmpPath)) return false;

  const std::string path = xtgCachePath(cacheDir);
  const std::string temporary = path + ".tmp";
  Storage.remove(temporary.c_str());
  HalFile out;
  if (!Storage.openFileForWrite("HOME", temporary, out)) return false;
  const bool written = writeXtg(bmpPath, out);
  const bool closed = out.close();
  if (written && closed) {
    Storage.remove(path.c_str());
    if (Storage.rename(temporary.c_str(), path.c_str())) return true;
  }
  Storage.remove(temporary.c_str());
  LOG_ERR("HOME", "Unable to write shelf XTG");
  return false;
}

bool drawShelfXtg(GfxRenderer& renderer, const std::string& path) {
  HalFile file;
  if (path.empty() || !Storage.openFileForRead("HOME", path, file)) return false;
  xtc::XtgPageHeader header{};
  if (file.read(&header, sizeof(header)) != sizeof(header) || header.magic != xtc::XTG_MAGIC ||
      header.compression != 0 || header.colorMode != 0) return false;

  const int stride = (header.width + 7) / 8;
  if (header.dataSize != static_cast<uint32_t>(stride) * header.height ||
      file.size() != sizeof(header) + header.dataSize) return false;

  if (!orientShelf(renderer, header.width, header.height)) return false;
  renderer.clearScreen();
  if (renderer.getOrientation() == GfxRenderer::Orientation::LandscapeCounterClockwise &&
      stride == renderer.getDisplayWidthBytes()) {
    return file.read(renderer.getWriteTarget(), header.dataSize) == static_cast<int>(header.dataSize);
  }

  // Portrait XTG rows use the same logical coordinates as manga pages.
  const int batchRows = 4096 / stride;
  const auto rows = makeUniqueNoThrow<uint8_t[]>(batchRows * stride);
  if (!rows) return false;
  for (int y = 0; y < header.height;) {
    const int count = std::min(batchRows, header.height - y);
    const int bytes = count * stride;
    if (file.read(rows.get(), bytes) != bytes) return false;
    for (int row = 0; row < count; ++row, ++y) {
      drawXtgRow(renderer, rows.get() + row * stride, header.width, y);
    }
  }
  return true;
}

bool drawShelfBmpFallback(GfxRenderer& renderer, const std::string& bookPath) {
  const auto cacheDir = bookCacheDirectory(bookPath);
  HalFile file;
  if (cacheDir.empty() || !Storage.openFileForRead("HOME", shelfCachePath(cacheDir), file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok ||
      !orientShelf(renderer, bitmap.getWidth(), bitmap.getHeight())) return false;
  renderer.clearScreen();
  return ditherShelfRows(bitmap, [&](const uint8_t* row, int, const int y) {
    drawXtgRow(renderer, row, bitmap.getWidth(), y);
    return true;
  });
}
