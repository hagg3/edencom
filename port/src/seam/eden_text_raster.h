// eden_text_raster.h — the harness's view of the text raster's instruments (TextRaster_native.cpp).
// The raster itself is reached through plain extern "C" declarations at its call sites.
#pragma once
#include <string>
#include <vector>

// UI.1: one display-face (Jersey 10) raster: the text (cut to 47 bytes), the font size asked in px,
// the rows of ink drawn, and the rows the font's own glyph boxes give at that size (unsnapped).
struct EdenRasterRecord {
    std::string text;
    float fontPx;
    float inkRows;
    float idealRows;
};

// Rasterises a display-face sample at fontPx = from, from+step, ... to and counts the sizes whose ink
// height misses the font's own boxes by more than the snap tolerance (+1.5 px); -1 when no font.
// `worst` gets the worst miss.
extern "C" int eden_text_raster_ink_sweep(float fromPx, float toPx, float step, char* worst, int worstLen);
// Starts (1) or stops (0) recording display-face rasters; either clears the record.
extern "C" void eden_text_raster_record(int on);
// The records since the last take (or start), oldest first; clears them.
std::vector<EdenRasterRecord> eden_text_raster_take_records();
