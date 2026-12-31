#pragma once

#include "ui/Widgets.hpp"

namespace krax::ui {

void drawUpdatePanel(BandPainter& p, const Theme& t, uint8_t progress);
void redrawUpdateProgress(DirtyCanvas& canvas, const Theme& t, uint8_t previous, uint8_t next);
void drawShortcutPanel(BandPainter& p, const Theme& t, bool home, uint16_t rows = 5);

} // namespace krax::ui
