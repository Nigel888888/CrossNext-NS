#pragma once

// NSReaderOS-style home panel for X4 Pro in its default PORTRAIT orientation
// (480x800 logical). Three stacked bands: a user-swappable wallpaper banner
// with a "read this month" caption, a real month calendar with the current day
// ringed, and a two-column footer showing the current book and recent books.
// Drawn with GfxRenderer's native API so it stays independent of the FreeInkUI
// host/selector machinery. The bottom tab bar is drawn by
// CoverGridHomeUi::drawTabs(); this component paints only the content area.

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../RecentBooksStore.h"
#include "../apps_local/reading/ReadingStatsCore.h"
#include "../fontIds.h"
#include "../util/BookProgress.h"
#include "images/HomeBanner.h"

namespace nshome {

inline constexpr int kInkX = 16;

// A hit rectangle handed back to the host so the footer cards can be wired to
// the existing SELECT action (value = recent-book index).
struct HitArea {
  int16_t x = 0, y = 0, w = 0, h = 0;
};
struct HitAreas {
  HitArea nowReading{};
  HitArea recent[4]{};
  int recentCount = 0;
};

// GfxRenderer::drawImage() only rotates the origin corner; it never rotates the
// bitmap bits (see the "TODO: Rotate bits" in GfxRenderer.cpp). On a Portrait
// panel that turns a 456x150 landscape banner into a narrow vertical strip on
// the left. Plotting each pixel through drawPixel() applies the renderer's
// orientation transform per pixel, so the picture keeps its logical landscape
// shape inside the portrait coordinate system. The source is 1-bit MSB-first,
// 1 = white, 0 = ink.
inline void drawBannerPixels(GfxRenderer& r, const uint8_t bits[], int srcW, int srcH, int boxX, int boxY, int boxW,
                             int boxH) {
  if (srcW <= 0 || srcH <= 0 || boxW <= 0 || boxH <= 0) return;
  const float scale = std::min(float(boxW) / float(srcW), float(boxH) / float(srcH));
  const int drawW = std::max(1, int(srcW * scale));
  const int drawH = std::max(1, int(srcH * scale));
  const int drawX = boxX + (boxW - drawW) / 2;
  const int drawY = boxY + (boxH - drawH) / 2;
  const int rowBytes = (srcW + 7) / 8;
  for (int dy = 0; dy < drawH; ++dy) {
    const int sy = std::min(srcH - 1, dy * srcH / drawH);
    const uint8_t* row = bits + size_t(sy) * rowBytes;
    for (int dx = 0; dx < drawW; ++dx) {
      const int sx = std::min(srcW - 1, dx * srcW / drawW);
      const bool white = (row[sx >> 3] >> (7 - (sx & 7))) & 1u;
      r.drawPixel(drawX + dx, drawY + dy, !white);
    }
  }
}

// Read the cached "read this month" total from the goal-days cache without
// scanning the journal or touching the network. The cache is written by the
// reading-stats / sleep screens; when absent, the caption is simply omitted.
// The buffer is read at most once every 30 s.
inline void monthReadText(char* out, size_t size, int year, int mon, int dom) {
  out[0] = '\0';
  constexpr size_t kBytes = 48 + 4 * readingstats::kHistoryDays + 4;
  constexpr const char* kPath = "/.crosspoint/reading-history/goal-days.bin";
  static uint8_t buf[kBytes];
  static time_t lastCheck = 0;
  static bool cached = false;
  const time_t now = std::time(nullptr);
  if (lastCheck && now - lastCheck < 30 && cached) {
    // fall through to parse the buffer we already loaded
  } else {
    cached = false;
    lastCheck = now;
    HalFile file;
    if (Storage.ready() && Storage.exists(kPath) &&
        Storage.openFileForRead("NSHOME", kPath, file) && file.fileSize64() == kBytes &&
        file.read(buf, kBytes) == static_cast<int>(kBytes)) {
      cached = !std::memcmp(buf, "CGD1", 4);
    }
    file.close();
  }
  if (!cached) return;

  auto le32 = [](const uint8_t* p) -> uint32_t {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
  };
  const int anchor = int(le32(buf + 4));
  const int today = readingstats::dayIndex({year, mon, dom});
  if (!anchor || !today) return;
  const int last = std::min(today, anchor);  // cache may be one day old
  const int first = readingstats::dayIndex({year, mon, 1});
  if (last < first) return;
  uint64_t seconds = 0;
  for (int day = first; day <= last; ++day) {
    const int idx = anchor - day;
    if (idx >= 0 && idx < readingstats::kHistoryDays) seconds += le32(buf + 48 + 4 * idx);
  }
  if (!seconds) return;
  const unsigned long long minutes = seconds / 60;
  std::snprintf(out, size, "%lluh%02llm", minutes / 60, minutes % 60);
}

// Paint the whole three-band panel into [x, y, x+w, y+h].
// `books` is the already-loaded recent-books vector (index 0 = current read).
inline void draw(GfxRenderer& r, int x, int y, int w, int h, const std::vector<RecentBook>& books,
                 HitAreas* hits = nullptr) {
  const int contentBottom = y + h;

  std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  const int year = local.tm_year + 1900;
  const int mon = local.tm_mon + 1;
  const int todayDom = local.tm_mday;

  // ---- Band 1: wallpaper banner (456x150 landscape source, plotted per pixel) ----
  const int bannerH = std::min(h * 3 / 10, HomeBanner456x150_HEIGHT * w / HomeBanner456x150_WIDTH);
  drawBannerPixels(r, HomeBanner456x150, HomeBanner456x150_WIDTH, HomeBanner456x150_HEIGHT, x, y, w, bannerH);
  r.drawRect(x, y, w, bannerH, true);
  const int capY = y + bannerH;
  char monthText[24];
  std::snprintf(monthText, sizeof(monthText), "%04d.%02d", year, mon);
  r.drawText(NOTOSANS_14_FONT_ID, x + 4, capY + 2, monthText, true);
  char readText[32];
  monthReadText(readText, sizeof(readText), year, mon, todayDom);
  if (readText[0]) {
    // One string in the built-in CJK face (which also carries ASCII glyphs)
    // so the label and duration never need mixed-font width math.
    char caption[96];
    std::snprintf(caption, sizeof(caption), tr(STR_NSHOME_MONTH_READ), readText);
    const int wApprox = int(std::strlen(caption)) * 11;
    r.drawText(CJK_BUILTIN_FONT_ID, x + w - 4 - wApprox, capY + 2, caption, true);
  }

  // ---- Band 2: month calendar ----
  const int calTop = capY + 40;
  const int calBottom = contentBottom - 168;
  std::tm first = local;
  first.tm_mday = 1;
  first.tm_hour = 12;
  std::mktime(&first);
  const int firstWd = (first.tm_wday + 6) % 7;  // 0=Mon .. 6=Sun
  static constexpr int kDaysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
  const int dim = kDaysInMonth[mon - 1] + (mon == 2 && leap ? 1 : 0);

  const int calBodyTop = calTop + 22;
  const int gridH = std::max(1, calBottom - calBodyTop);
  const int colW = w / 7;
  const int rowH = std::max(18, gridH / 6);

  static const char* kWeek[] = {"M", "T", "W", "T", "F", "S", "S"};
  for (int c = 0; c < 7; ++c)
    r.drawText(SMALL_FONT_ID, x + c * colW + (colW - 6) / 2, calTop + 2, kWeek[c], true);
  r.drawLine(x, calTop + 18, x + w, calTop + 18, 1, true);

  for (int d = 1; d <= dim; ++d) {
    const int slot = firstWd + d - 1;
    const int row = slot / 7, col = slot % 7;
    const int cx = x + col * colW + 2;
    const int cy = calBodyTop + row * rowH + 1;
    char dayText[4];
    std::snprintf(dayText, sizeof(dayText), "%d", d);
    if (d == todayDom) {
      r.fillRect(cx - 1, cy - 1, colW - 4, rowH - 3, true);
      r.drawText(SMALL_FONT_ID, cx + (colW - 8 - 6) / 2, cy + 1, dayText, false);
    } else {
      r.drawText(SMALL_FONT_ID, cx + (colW - 8 - 6) / 2, cy + 1, dayText, true);
    }
  }
  r.drawLine(x, calBottom + 2, x + w, calBottom + 2, 1, true);

  // ---- Band 3: two-column footer ----
  const int footTop = calBottom + 8;
  const int footH = contentBottom - footTop;
  const int dividerX = x + w * 50 / 100;
  r.drawLine(dividerX, footTop + 2, dividerX, contentBottom - 4, 1, true);
  const int leftW = dividerX - x - 10;
  const int rightX = dividerX + 10;
  const int rightW = x + w - rightX;

  // The built-in CJK face is noticeably taller than SMALL_FONT_ID: its label
  // used to collide with the first row of book text. Reserve a full 38px band
  // for the two headings so the footer reads as three clean tiers.
  r.drawText(CJK_BUILTIN_FONT_ID, x + 4, footTop + 4, tr(STR_NSHOME_NOW_READING), true);
  r.drawText(CJK_BUILTIN_FONT_ID, rightX, footTop + 4, tr(STR_NSHOME_RECENT_READ), true);
  r.drawLine(x, footTop + 26, dividerX - 6, footTop + 26, 1, true);
  r.drawLine(rightX, footTop + 26, x + w, footTop + 26, 1, true);
  const int listTop = footTop + 38;
  if (hits) {
    hits->nowReading = {int16_t(x + 2), int16_t(listTop - 6), int16_t(std::max(0, leftW + 4)),
                        int16_t(std::max(0, footH - 44))};
  }

  if (!books.empty()) {
    const RecentBook& cur = books.front();
    const int coverW = std::min(52, leftW / 2);
    const int coverH = std::min(footH - 44, coverW * 4 / 3);
    const int coverX = x + 4;
    const int coverY = listTop;
    r.drawRect(coverX, coverY, coverW, coverH, true);
    r.drawLine(coverX + 3, coverY + 3, coverX + 3, coverY + coverH - 3, 1, true);
    char title[36];
    std::snprintf(title, sizeof(title), "%s", cur.title.c_str());
    r.drawText(SMALL_FONT_ID, coverX + coverW + 6, coverY + 2, title, true);
    const int pct = loadBookProgress(cur.path);
    if (pct >= 0) {
      const int barX = coverX + coverW + 6;
      const int barY = coverY + 20;
      const int barW = leftW - coverW - 8;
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

  const int rows = std::min<int>(4, static_cast<int>(books.size()));
  const int rowH2 = std::max(18, (footH - 42) / 4);
  for (int i = 0; i < rows; ++i) {
    const RecentBook& b = books[i];
    const int ry = listTop + i * rowH2;
    if (hits && i < 4) {
      hits->recent[i] = {int16_t(rightX - 2), int16_t(ry - 2), int16_t(std::max(0, rightW + 4)),
                         int16_t(std::max(0, rowH2 - 2))};
      hits->recentCount = i + 1;
    }
    char title[34];
    std::snprintf(title, sizeof(title), "%s", b.title.c_str());
    r.drawText(SMALL_FONT_ID, rightX, ry, title, true);
    const int pct = loadBookProgress(b.path);
    const int barY = ry + 13;
    const int barW = rightW - 12;
    r.fillRect(rightX, barY, barW, 3, false);
    r.drawRect(rightX, barY, barW, 3, true);
    if (pct >= 0) r.fillRect(rightX, barY, barW * pct / 100, 3, true);
  }
}

}  // namespace nshome
