#pragma once

// NSReaderOS-style home panel for X4 Pro (800x480 landscape).
// Three stacked bands: a user-swappable wallpaper banner, a real month
// calendar with the current day ringed, and a two-column footer showing the
// current book and the recent-reading list. Drawn with GfxRenderer's native
// API so it stays independent of the FreeInkUI host/selector machinery.
//
// The bottom tab bar is still drawn by CoverGridHomeUi::drawTabs(); this
// component only paints the content area above it.

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../RecentBooksStore.h"
#include "../fontIds.h"
#include "../util/BookProgress.h"
#include "images/HomeBanner.h"

namespace nshome {

inline constexpr int kInkX = 24;
inline constexpr int kBannerH = 118;

// Paint the whole three-band panel into [x, y, x+w, y+h].
// `books` is the already-loaded recent-books vector (index 0 = current read).
inline void draw(GfxRenderer& r, int x, int y, int w, int h, const std::vector<RecentBook>& books) {
  const int contentBottom = y + h;

  // ---- Band 1: wallpaper banner (center-cover of the 800x132 source) ----
  r.drawImage(HomeBanner800x132, x, y, w, kBannerH);
  r.drawRect(x, y, w, kBannerH, true);

  // ---- Band 2: month calendar ----
  const int calTop = y + kBannerH + 10;
  const int calBottom = contentBottom - 150;
  std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  const int year = local.tm_year + 1900;
  const int mon = local.tm_mon + 1;
  const int todayDom = local.tm_mday;

  char monthText[24];
  std::snprintf(monthText, sizeof(monthText), "%04d.%02d", year, mon);
  r.drawText(NOTOSANS_16_FONT_ID, x + 4, calTop, monthText, true);

  // 0 = Sunday. Convert to Monday-first weekday index (0=Mon..6=Sun).
  std::tm first = local;
  first.tm_mday = 1;
  first.tm_hour = 12;
  std::mktime(&first);
  const int firstWd = (first.tm_wday + 6) % 7;
  static constexpr int kDaysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
  const int dim = kDaysInMonth[mon - 1] + (mon == 2 && leap ? 1 : 0);

  const int calBodyTop = calTop + 26;
  const int gridH = std::max(1, calBottom - calBodyTop);
  const int colW = w / 7;
  const int rowH = std::max(14, gridH / 6);

  // Weekday initials.
  static const char* kWeek[] = {"M", "T", "W", "T", "F", "S", "S"};
  for (int c = 0; c < 7; ++c)
    r.drawText(SMALL_FONT_ID, x + c * colW + (colW - 6) / 2, calTop + 4, kWeek[c], true);

  // Day cells.
  for (int d = 1; d <= dim; ++d) {
    const int slot = firstWd + d - 1;
    const int row = slot / 7, col = slot % 7;
    const int cx = x + col * colW + 2;
    const int cy = calBodyTop + row * rowH + 1;
    char dayText[4];
    std::snprintf(dayText, sizeof(dayText), "%d", d);
    if (d == todayDom) {
      r.fillRect(cx - 1, cy - 1, colW - 4, rowH - 2, true);
      r.drawText(SMALL_FONT_ID, cx + (colW - 8 - 6) / 2, cy, dayText, false);
    } else {
      r.drawText(SMALL_FONT_ID, cx + (colW - 8 - 6) / 2, cy, dayText, true);
    }
  }

  // ---- Band 3: two-column footer ----
  const int footTop = calBottom + 8;
  const int footH = contentBottom - footTop;
  const int dividerX = x + w * 38 / 100;
  r.drawLine(dividerX, footTop + 2, dividerX, contentBottom - 4, 1, true);
  r.drawLine(x, footTop, x + w, footTop, 1, true);

  const int leftW = dividerX - x - 12;
  const int rightX = dividerX + 12;
  const int rightW = x + w - rightX;

  r.drawText(UI_12_FONT_ID, x + 4, footTop + 4, tr(STR_NSHOME_NOW_READING), true);
  r.drawText(UI_12_FONT_ID, rightX, footTop + 4, tr(STR_NSHOME_RECENT_READ), true);
  r.drawLine(x, footTop + 22, dividerX - 6, footTop + 22, 1, true);
  r.drawLine(rightX, footTop + 22, x + w, footTop + 22, 1, true);

  const int listTop = footTop + 28;

  // Left: current book with a generated line-art cover + progress bar.
  if (!books.empty()) {
    const RecentBook& cur = books.front();
    const int coverW = std::min(56, leftW / 3);
    const int coverH = std::min(footH - 34, coverW * 4 / 3);
    const int coverX = x + 4;
    const int coverY = listTop;
    r.drawRect(coverX, coverY, coverW, coverH, true);
    r.drawLine(coverX + 3, coverY + 3, coverX + 3, coverY + coverH - 3, 1, true);
    // Truncated title beside the cover.
    char title[48];
    std::snprintf(title, sizeof(title), "%s", cur.title.c_str());
    r.drawText(UI_12_FONT_ID, coverX + coverW + 8, coverY + 2, title, true);
    const int pct = loadBookProgress(cur.path);
    if (pct >= 0) {
      const int barX = coverX + coverW + 8;
      const int barY = coverY + 24;
      const int barW = leftW - coverW - 12;
      r.fillRect(barX, barY, barW, 6, false);
      r.drawRect(barX, barY, barW, 6, true);
      r.fillRect(barX, barY, barW * pct / 100, 6, true);
      char pctText[12];
      std::snprintf(pctText, sizeof(pctText), "%d%%", pct);
      r.drawText(SMALL_FONT_ID, barX, barY + 10, pctText, true);
    }
  } else {
    r.drawText(SMALL_FONT_ID, x + 4, listTop, tr(STR_NSHOME_NO_BOOKS), true);
  }

  // Right: recent list (up to 4 rows), each a title + thin progress bar.
  const int rows = std::min<int>(4, static_cast<int>(books.size()));
  const int rowH2 = std::max(18, (footH - 34) / 4);
  for (int i = 0; i < rows; ++i) {
    const RecentBook& b = books[i];
    const int ry = listTop + i * rowH2;
    char title[40];
    std::snprintf(title, sizeof(title), "%s", b.title.c_str());
    r.drawText(SMALL_FONT_ID, rightX, ry, title, true);
    const int pct = loadBookProgress(b.path);
    const int barY = ry + 13;
    const int barW = rightW - 16;
    r.fillRect(rightX, barY, barW, 3, false);
    r.drawRect(rightX, barY, barW, 3, true);
    if (pct >= 0) r.fillRect(rightX, barY, barW * pct / 100, 3, true);
  }
}

}  // namespace nshome
