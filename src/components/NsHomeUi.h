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
inline void draw(GfxRenderer& r, int x, int y, int w, int h, const std::vector<RecentBook>& books) {
  const int contentBottom = y + h;

  std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  const int year = local.tm_year + 1900;
  const int mon = local.tm_mon + 1;
  const int todayDom = local.tm_mday;

  // ---- Band 1: wallpaper banner (456x150 source stretched to the panel) ----
  const int bannerH = std::min(h * 3 / 10, HomeBanner456x150_HEIGHT * w / HomeBanner456x150_WIDTH);
  r.drawImage(HomeBanner456x150, x, y, w, bannerH);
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

  r.drawText(CJK_BUILTIN_FONT_ID, x + 4, footTop + 4, tr(STR_NSHOME_NOW_READING), true);
  r.drawText(CJK_BUILTIN_FONT_ID, rightX, footTop + 4, tr(STR_NSHOME_RECENT_READ), true);
  r.drawLine(x, footTop + 20, dividerX - 6, footTop + 20, 1, true);
  r.drawLine(rightX, footTop + 20, x + w, footTop + 20, 1, true);
  const int listTop = footTop + 26;

  if (!books.empty()) {
    const RecentBook& cur = books.front();
    const int coverW = std::min(52, leftW / 2);
    const int coverH = std::min(footH - 30, coverW * 4 / 3);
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
  const int rowH2 = std::max(18, (footH - 30) / 4);
  for (int i = 0; i < rows; ++i) {
    const RecentBook& b = books[i];
    const int ry = listTop + i * rowH2;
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
