#pragma once

// Shared drawing primitives for the four InkApp native ports (DeepSeek usage,
// course schedule, train board, white RSS). These are copied verbatim in shape
// from the compiled WeatherActivity helpers so they are known to build against
// this SDK. Screens use UI_12_FONT_ID, whose CJK fallback is bound in main.cpp,
// so Chinese and Latin render in one size-consistent path.

#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "GfxRenderer.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace inkui {

struct Layout {
  Rect header;
  Rect card;
  Rect buttons[4];
  int buttonCount = 0;
};

inline Layout layoutFor(const GfxRenderer& renderer, const int buttonCount) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, true);
  int viewTop, viewRight, viewBottom, viewLeft;
  renderer.getOrientedViewableTRBL(&viewTop, &viewRight, &viewBottom, &viewLeft);

  const int left = safe.x + std::max(metrics.contentSidePadding, viewLeft);
  const int top = safe.y + std::max(metrics.topPadding, viewTop);
  const int right = safe.x + safe.width - std::max(metrics.contentSidePadding, viewRight);
  const int bottom = safe.y + safe.height - std::max(metrics.verticalSpacing, viewBottom);
  const int width = std::max(0, right - left);
  const int gap = std::max(12, metrics.verticalSpacing);
  const Rect header{left, top, width, metrics.headerHeight};

  const int count = std::max(1, std::min(4, buttonCount));
  const int buttonHeight = std::max(36, metrics.keyboardKeyHeight - 20);
  const int buttonGap = std::max(8, metrics.keyboardKeySpacing);
  const int buttonWidth = std::max(1, (width - buttonGap * (count - 1)) / count);
  const int buttonsTop = std::max(header.y + header.height + gap, bottom - buttonHeight);
  Layout out;
  out.buttonCount = count;
  for (int i = 0; i < count; ++i) {
    out.buttons[i] = Rect{left + i * (buttonWidth + buttonGap), buttonsTop, buttonWidth, buttonHeight};
  }
  out.card = Rect{left, header.y + header.height + gap, width,
                  std::max(0, buttonsTop - gap - (header.y + header.height + gap))};
  return out;
}

inline int buttonFromPoint(const Layout& layout, const int x, const int y) {
  for (int i = 0; i < layout.buttonCount; ++i) {
    const Rect& b = layout.buttons[i];
    if (x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height) return i;
  }
  return -1;
}

inline void fillRounded(const GfxRenderer& renderer, const Rect& r, const int radius) {
  renderer.fillRoundedRect(r.x, r.y, r.width, r.height, radius, Color::Black);
}

inline void drawButton(const GfxRenderer& renderer, const Rect button, const char* label, const bool selected,
                       const int radius) {
  bool foregroundBlack = true;
  if (selected) {
    fillRounded(renderer, button, radius);
    foregroundBlack = false;
  } else {
    renderer.drawRoundedRect(button.x, button.y, button.width, button.height, 1, radius, true);
  }
  const int textWidth = renderer.getTextWidth(UI_12_FONT_ID, label);
  const int textHeight = renderer.getTextHeight(UI_12_FONT_ID);
  renderer.drawText(UI_12_FONT_ID, button.x + (button.width - textWidth) / 2,
                    button.y + (button.height - textHeight) / 2, label, foregroundBlack);
}

// Fit text into a fixed width by trimming whole UTF-8 codepoints.
inline void drawFittedText(const GfxRenderer& renderer, int fontId, int x, int y, int maxWidth, const char* text,
                           bool black = true, EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  if (!text || maxWidth <= 0) return;
  std::string fitted = text;
  while (!fitted.empty() && renderer.getTextWidth(fontId, fitted.c_str(), style) > maxWidth) {
    size_t n = fitted.size() - 1;
    while (n > 0 && (static_cast<unsigned char>(fitted[n]) & 0xC0) == 0x80) --n;
    fitted.erase(n);
  }
  renderer.drawText(fontId, x, y, fitted.c_str(), black, style);
}

inline void drawCenteredFitted(const GfxRenderer& renderer, int fontId, int centerX, int y, int maxWidth,
                               const char* text, bool black = true,
                               EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  if (!text) return;
  const int width = renderer.getTextWidth(fontId, text, style);
  drawFittedText(renderer, fontId, centerX - std::min(width, maxWidth) / 2, y, maxWidth, text, black, style);
}

// Wrap a UTF-8 string into at most `maxLines` lines that fit `maxWidth`, drawing
// each at `lineStep`. Used for article bodies and notices.
inline int drawWrapped(const GfxRenderer& renderer, int fontId, int x, int y, int maxWidth, const char* text,
                       int maxLines, int lineStep, bool black = true) {
  if (!text || maxLines <= 0 || maxWidth <= 0) return 0;
  const std::string src(text);
  size_t pos = 0;
  int line = 0;
  while (pos < src.size() && line < maxLines) {
    size_t take = pos;
    while (take < src.size() && src[take] != '\n') {
      size_t step = 1;
      const unsigned char c = static_cast<unsigned char>(src[take]);
      if ((c & 0xE0) == 0xC0) step = 2;
      else if ((c & 0xF0) == 0xE0) step = 3;
      else if ((c & 0xF8) == 0xF0) step = 4;
      if (take + step > src.size()) step = 1;
      const std::string candidate = src.substr(pos, take + step - pos);
      if (renderer.getTextWidth(fontId, candidate.c_str()) > maxWidth) break;
      take += step;
    }
    if (take == pos && src[pos] != '\n') take = std::min(src.size(), pos + 1);
    const std::string one = src.substr(pos, take - pos);
    renderer.drawText(fontId, x, y + line * lineStep, one.c_str(), black);
    ++line;
    pos = (take < src.size() && src[take] == '\n') ? take + 1 : take;
  }
  return line;
}

}  // namespace inkui
