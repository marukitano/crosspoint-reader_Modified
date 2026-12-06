#pragma once

#include <string>

class GfxRenderer;

std::string shelfBmpPath(const std::string& bookPath);
std::string shelfXtgPath(const std::string& bookPath);
bool prepareShelfXtg(const std::string& bookPath);
// Draws the native XTG raster and selects its orientation on success.
bool drawShelfXtg(GfxRenderer& renderer, const std::string& path);
bool drawShelfBmpFallback(GfxRenderer& renderer, const std::string& bookPath);
