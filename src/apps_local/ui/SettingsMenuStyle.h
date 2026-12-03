#pragma once
#include "../../../lib/GfxRenderer/ChromeRegion.h"
#include "PixelMenu.h"
namespace settingsui {
inline void styleRows(freeink::ui::ListProps& p, bool boxed = false) {
  pixelui::styleList(p, true);
  p.rowHeight = 60;
  p.rowPaddingY = 4;
  p.iconSize = 52;
  p.textGap = 16;
  p.sidePadding = 18;
  p.labelText.font = 0;
  p.labelText.bold = false;
  p.labelText.maxLines = 3;
  p.subtitleText.font = 3;
  p.subtitleText.maxLines = 3;
  p.valueText.font = 0;
  p.valueText.maxLines = 3;
  p.headerText.font = 0;
  p.headerText.bold = true;
  p.headerUnderline = false;
  p.headerRowHeight = 32;
  p.sectionGap = 8;
  p.rowStyles.normal.borderWidth = 1;
  p.trailingCentered = true;
  p.checkboxCheckmark = true;
  if (boxed) {
    p.toggleCheckbox = true;
    p.toggleWidth = p.toggleHeight = 38;
    p.rowStyles = toybox::rowStyles();
    // v31: no four-sided row boxes and no section frames -- the approved
    // Settings look keeps only the thin horizontal rules between rows.
    p.rowStyles.normal.borderWidth = 0;
    p.rowStyles.focused = p.rowStyles.active = p.rowStyles.selected;
    p.selectionMarker = freeink::ui::SelectionMarker::None;
    // v37: soften the Settings row separators. DarkGray dither was too heavy;
    // LightGray dither keeps the thin rules readable but unobtrusive.
    p.separatorPaint = chrome::lightHeader ? freeink::ui::Paint::dither(freeink::ui::Color::LightGray)
                                           : freeink::ui::Paint::dither(freeink::ui::Color::LightGray);
  } else if (chrome::lightHeader) {
    p.labelText.font = 0;
    p.labelText.maxLines = 3;
    p.subtitleText.font = 4;
    p.subtitleText.maxLines = 3;
    p.valueText.font = 0;
    p.rowHeight = 70;
    p.rowPaddingY = 10;
    p.headerText.bold = true;
    // v37: match the softened separator used on the boxed Settings rows.
    p.separatorPaint = freeink::ui::Paint::dither(freeink::ui::Color::LightGray);
    p.rowStyles.normal.borderWidth = 0;
    p.rowStyles.normal.background = freeink::ui::Paint::solid(freeink::ui::Color::White);
    p.rowStyles.normal.foreground = freeink::ui::Paint::solid(freeink::ui::Color::Black);
    p.rowStyles.selected = p.rowStyles.focused = p.rowStyles.active = p.rowStyles.normal;
    p.selectionMarker = freeink::ui::SelectionMarker::Underline;
    p.markerThickness = 1;
    p.markerPaint = lightui::rule;
  }
}
template <typename Screen>
void drawRows(Screen& screen, freeink::ui::ListProps& props, bool home) {
  if (home && chrome::lightHeader)
    freeink::ui::list(screen.frame(), screen.body(), props);
  else
    // v31: frameSections and a non-zero frameWidth are what draw the left and
    // right section rules. With the row borders already disabled above, pass
    // false/0 so only separatorPaint remains visible.
    pixelui::list(screen, props, false, false, 0, true, !home);
}
}  // namespace settingsui
