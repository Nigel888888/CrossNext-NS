#pragma once

// NSReaderOS-style home panel for X4 Pro in its default PORTRAIT orientation
// (480x800 logical). Three stacked bands: a user-swappable wallpaper banner,
// a compact month calendar with the current day ringed, and a two-column
// footer showing the current book and recent books. Drawn with GfxRenderer's
// native API so it stays independent of the FreeInkUI host/selector machinery.
// The bottom tab bar is drawn by CoverGridHomeUi::drawTabs(); this component
// paints only the content area.

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../RecentBooksStore.h"
#include "../fontIds.h"
#include "../util/BookProgress.h"
#include "images/HomeBanner.h"
#include "images/HomeBannerAlternates.h"

namespace nshome {

inline constexpr int kInkX = 16;

// A hit rectangle handed back to the host so custom-painted controls can be
// wired to the existing SELECT action. Book rectangles use recent-book indices;
// banner/choice rectangles use negative values owned by CoverGridHomeUi.
struct HitArea {
  int16_t x = 0, y = 0, w = 0, h = 0;
};
struct HitAreas {
  HitArea banner{};
  HitArea bannerChoices[4]{};  // v16: three built-ins + one local BMP slot
  int bannerChoiceCount = 0;
  HitArea calendar{};  // v14: long-press opens Reading Stats
  HitArea nowReading{};
  HitArea nowReadingCover{};
  HitArea recent[5]{};
  int recentCount = 0;
  // v12: Recent Books no longer repeats the Now Reading title, so recent[i]
  // maps to books[recentStartIndex + i].
  int recentStartIndex = 0;
};

struct BannerSpec {
  const uint8_t* bits = nullptr;
  int width = 0;
  int height = 0;
  const char* label = "";
};

inline constexpr BannerSpec kBanners[] = {
    {HomeBanner456x150, HomeBanner456x150_WIDTH, HomeBanner456x150_HEIGHT, "1"},
    {HomeBannerBoy456x150, HomeBannerBoy456x150_WIDTH, HomeBannerBoy456x150_HEIGHT, "2"},
    {HomeBannerGirl456x150, HomeBannerGirl456x150_WIDTH, HomeBannerGirl456x150_HEIGHT, "3"},
    {nullptr, 0, 0, "4"},  // v16: local BMP from the SD card (drawn separately)
};
inline constexpr int kBannerCount = int(sizeof(kBanners) / sizeof(kBanners[0]));
inline constexpr int kLocalBannerIndex = kBannerCount - 1;
// v17: the local wallpaper path is chosen with the SD-card file picker and
// stored by CoverGridHomeUi, so there is no fixed folder or file name.
//   format : any Windows BMP bit depth (1/2/4/8/24/32); PNG/JPEG are converted
//            to a 1-bit BMP cache when selected in the picker
//   pixels : 456 x 150 recommended (any size is letterboxed to fit)

inline const BannerSpec& bannerAt(int index) {
  if (index < 0 || index >= kBannerCount) index = 0;
  return kBanners[index];
}

// GfxRenderer::drawImage() only rotates the origin corner; it never rotates the
// bitmap bits (see the "TODO: Rotate bits" in GfxRenderer.cpp). On a Portrait
// panel that turns a 456x150 landscape banner into a narrow vertical strip on
// the left. Plotting each pixel through drawPixel() applies the renderer's
// orientation transform per pixel, so the picture keeps its logical landscape
// shape inside the portrait coordinate system. The source is 1-bit MSB-first,
// 1 = white, 0 = ink.
inline void drawBannerPixels(GfxRenderer& r, const uint8_t bits[], int srcW, int srcH, int boxX, int boxY, int boxW,
                             int boxH) {
  if (!bits || srcW <= 0 || srcH <= 0 || boxW <= 0 || boxH <= 0) return;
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

// v21: user-picked local wallpaper. The old build only accepted 1-bit BMP and
// silently showed a crossed box for every 24/32-bit BMP, PNG-derived BMP, etc.
// Decode any BMP bit depth through Bitmap::readRowGray() and threshold to the
// panel's 1-bit ink. Rows are read on demand, so a large source needs only one
// raw row plus one grayscale row of RAM. A missing/invalid file still shows a
// crossed box instead of a silently blank slot.
inline void drawLocalBannerPixels(GfxRenderer& r, const char* path, int boxX, int boxY, int boxW, int boxH) {
  bool drawn = false;
  if (Storage.ready() && path && path[0] && boxW > 0 && boxH > 0) {
    HalFile file;
    if (Storage.openFileForRead("NSHOME", path, file)) {
      Bitmap bitmap(file, false);
      if (bitmap.parseHeaders() == BmpReaderError::Ok) {
        const int srcW = bitmap.getWidth(), srcH = bitmap.getHeight();
        const int rowBytes = bitmap.getRowBytes();
        // Bound the scratch buffers; absurd dimensions degrade to the crossed
        // box instead of aborting under -fno-exceptions.
        if (srcW > 0 && srcH > 0 && srcW <= 4096 && srcH <= 4096 && rowBytes > 0 && rowBytes <= 16384) {
          const float scale = std::min(float(boxW) / float(srcW), float(boxH) / float(srcH));
          const int drawW = std::max(1, int(srcW * scale));
          const int drawH = std::max(1, int(srcH * scale));
          const int drawX = boxX + (boxW - drawW) / 2;
          const int drawY = boxY + (boxH - drawH) / 2;
          // Note: build these from named size_t locals. Writing
          // `vector<uint8_t> gray(size_t(srcW))` is parsed as a function
          // declaration (most vexing parse) and breaks .data()/.operator[].
          const size_t grayCount = static_cast<size_t>(srcW);
          const size_t scratchCount = static_cast<size_t>(rowBytes);
          std::vector<uint8_t> gray(grayCount);
          std::vector<uint8_t> scratch(scratchCount);
          bool ok = true;
          for (int dy = 0; dy < drawH; ++dy) {
            const int sy = std::min(srcH - 1, dy * srcH / drawH);
            if (bitmap.readRowGray(sy, gray.data(), scratch.data()) != BmpReaderError::Ok) {
              ok = false;
              break;
            }
            for (int dx = 0; dx < drawW; ++dx) {
              const int sx = std::min(srcW - 1, dx * srcW / drawW);
              const bool white = gray[sx] >= 128;
              r.drawPixel(drawX + dx, drawY + dy, !white);
            }
          }
          drawn = ok;
        }
      }
    }
  }
  if (!drawn && boxW > 0 && boxH > 0) {
    r.drawRect(boxX, boxY, boxW, boxH, true);
    r.drawLine(boxX + 2, boxY + 2, boxX + boxW - 3, boxY + boxH - 3, 1, true);
    r.drawLine(boxX + boxW - 3, boxY + 2, boxX + 2, boxY + boxH - 3, 1, true);
  }
}

inline void drawBanner(GfxRenderer& r, int index, const char* localPath, int boxX, int boxY, int boxW, int boxH) {
  if (index == kLocalBannerIndex) {
    drawLocalBannerPixels(r, localPath, boxX, boxY, boxW, boxH);
    return;
  }
  const auto& spec = bannerAt(index);
  drawBannerPixels(r, spec.bits, spec.width, spec.height, boxX, boxY, boxW, boxH);
}

inline void drawFittedText(GfxRenderer& r, int fontId, int x, int y, const std::string& value, int maxWidth,
                           bool black = true) {
  if (maxWidth <= 0) return;
  if (r.getTextWidth(fontId, value.c_str()) <= maxWidth) {
    r.drawText(fontId, x, y, value.c_str(), black);
    return;
  }
  std::string out;
  for (char c : value) {
    const std::string candidate = out + c + "...";
    if (r.getTextWidth(fontId, candidate.c_str()) > maxWidth) break;
    out += c;
  }
  out += "...";
  r.drawText(fontId, x, y, out.c_str(), black);
}

inline void drawProgress(GfxRenderer& r, const int x, const int y, const int width, const int pct,
                         const int height = 5) {
  r.fillRect(x, y, width, height, false);
  r.drawRect(x, y, width, height, true);
  if (pct >= 0 && width > 2) r.fillRect(x + 1, y + 1, std::max(1, (width - 2) * pct / 100), height - 2, true);
}

// v39: single-colour checkbox used before "Recent Books". The e-ink font set
// has no colour emoji, so draw the glyph instead of relying on U+2611 FE0F.
inline void drawCheckMark(GfxRenderer& r, const int x, const int y, const int size) {
  r.drawRect(x, y, size, size, true);
  r.drawLine(x + 3, y + size / 2, x + size / 2 - 1, y + size - 4, 1, true);
  r.drawLine(x + size / 2 - 1, y + size - 4, x + size - 3, y + 3, 1, true);
}

// Paint the whole three-band panel into [x, y, x+w, y+h].
// `books` is the already-loaded recent-books vector (index 0 = current read).
inline void draw(GfxRenderer& r, int x, int y, int w, int h, const std::vector<RecentBook>& books,
                 int bannerIndex = 0, bool bannerMenuOpen = false, HitAreas* hits = nullptr,
                 const char* localBannerPath = nullptr) {
  const int contentBottom = y + h;

  std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  const int year = local.tm_year + 1900;
  const int mon = local.tm_mon + 1;
  const int todayDom = local.tm_mday;

  // ---- Band 1: wallpaper banner (456x150 landscape source, plotted per pixel) ----
  const int bannerH = std::min(h * 3 / 10, HomeBanner456x150_HEIGHT * w / HomeBanner456x150_WIDTH);
  drawBanner(r, bannerIndex, localBannerPath, x, y, w, bannerH);
  if (hits) hits->banner = {int16_t(x), int16_t(y), int16_t(w), int16_t(bannerH)};

  // ---- Band 2: compact month calendar ----
  // v19: all reading-time captions above the calendar are gone. The reclaimed
  // band goes back to the grid; the lower clamp still reserves footer room.
  const int capY = y + bannerH;
  const int calTop = capY + 2;
  const int calBottom = std::min(contentBottom - 138, calTop + 198);
  std::tm first = local;
  first.tm_mday = 1;
  first.tm_hour = 12;
  std::mktime(&first);
  const int firstWd = (first.tm_wday + 6) % 7;  // 0=Mon .. 6=Sun
  static constexpr int kDaysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
  const int dim = kDaysInMonth[mon - 1] + (mon == 2 && leap ? 1 : 0);

  // v11: weekday letters use the smallest face and sit in their own band with
  // clear air above the divider; day numbers are vertically centred in each row.
  const int kWeekBand = 22;
  const int calBodyTop = calTop + kWeekBand;
  const int gridH = std::max(1, calBottom - calBodyTop);
  const int colW = w / 7;
  const int rowH = std::max(16, gridH / 6);
  constexpr int kDayFontH = 12;  // SMALL glyph box height, for vertical centring

  static const char* kWeek[] = {"M", "T", "W", "T", "F", "S", "S"};
  for (int c = 0; c < 7; ++c)
    r.drawText(SMALL_FONT_ID, x + c * colW + (colW - 6) / 2, calTop + 1, kWeek[c], true);
  r.drawLine(x, calTop + kWeekBand - 1, x + w, calTop + kWeekBand - 1, 1, true);

  for (int d = 1; d <= dim; ++d) {
    const int slot = firstWd + d - 1;
    const int row = slot / 7, col = slot % 7;
    const int cx = x + col * colW + 2;
    const int rowTop = calBodyTop + row * rowH;
    const int cy = rowTop + std::max(1, (rowH - kDayFontH) / 2);
    char dayText[4];
    std::snprintf(dayText, sizeof(dayText), "%d", d);
    if (d == todayDom) {
      r.fillRect(cx - 1, rowTop + 1, colW - 4, rowH - 3, true);
      r.drawText(SMALL_FONT_ID, cx + (colW - 8 - 6) / 2, cy, dayText, false);
    } else {
      r.drawText(SMALL_FONT_ID, cx + (colW - 8 - 6) / 2, cy, dayText, true);
    }
  }
  r.drawLine(x, calBottom + 1, x + w, calBottom + 1, 1, true);
  // v14: hand the whole calendar band back so the host can wire a long-press
  // to Reading Stats. Filled even while the wallpaper picker is open; the host
  // decides whether to register it (it skips while the picker overlays this band).
  if (hits) hits->calendar = {int16_t(x), int16_t(calTop), int16_t(w), int16_t(calBottom - calTop + 1)};

  // ---- Band 3: two-column footer (v15) ----
  // NOTOSERIF_* ids are loaded lazily by SdCardFontSystem (reader defaults) and
  // are NOT inserted at boot. On the home screen drawText() with such an id
  // silently paints nothing, which made every book title disappear. The UI_*
  // faces are inserted unconditionally in setup() and carry the CJK fallback.
  // v15: the "Now Reading" heading and the current book title are removed; all
  // freed space goes to the cover. The cover and its equal-width progress bar
  // sit in the left column; "Recent Books" starts at the very top of the right
  // column with its text top level with the cover top. Five recent rows are
  // spread evenly so the fifth progress bar lines up with the cover's bar.
  constexpr int kHeaderFont = UI_10_FONT_ID;   // "Recent Books"
  constexpr int kListFont = SMALL_FONT_ID;     // Recent Books row titles
  const int footTop = calBottom + 7;
  const int dividerX = x + w * 47 / 100;
  const int leftW = dividerX - x - 6;
  const int rightX = dividerX + 12;
  const int rightW = x + w - 6 - rightX;
  const int listTop = footTop + 4;
  const int bottomPad = 6;

  // ---- Left column: full 2:3 cover + equal-width progress bar ----
  // Derive the cover width from the available height so the whole 2:3 art is
  // shown (no centre-crop), cap by the column width and re-derive the height
  // from that cap so the ratio always holds.
  const int coverBarH = 7;
  const int coverGap = 5;
  const int coverMaxBottom = contentBottom - bottomPad - coverBarH - coverGap;
  int coverH = std::max(60, coverMaxBottom - listTop);
  int coverW = coverH * 2 / 3;
  const int maxCoverW = std::max(60, leftW - 8);
  if (coverW > maxCoverW) {
    coverW = maxCoverW;
    coverH = coverW * 3 / 2;
  }
  coverW = std::max(48, coverW);
  // v15: centre the cover + bar group in the whole left-column region, both
  // horizontally and vertically. When the 2:3 art is width-capped (leaving
  // height slack), the leftover is split above/below instead of pooling at the
  // bottom; "Recent Books" and the last recent bar both key off these values,
  // so they move with the cover and stay aligned.
  const int coverX = x + (leftW - coverW) / 2;
  const int regionBottom = contentBottom - bottomPad;
  const int coverGroupH = coverH + coverGap + coverBarH;
  const int coverY = listTop + std::max(0, (regionBottom - listTop - coverGroupH) / 2);
  const int coverBarY = coverY + coverH + coverGap;

  // v15: the centre divider starts at the cover top and stops level with the
  // bottom of the two progress bars (short lower gap retained from v14).
  r.drawLine(dividerX, listTop, dividerX, coverBarY + coverBarH, 1, true);

  if (hits) {
    hits->nowReading = {int16_t(x + 2), int16_t(listTop - 3), int16_t(std::max(0, leftW + 4)),
                        int16_t(std::max(0, coverBarY + coverBarH - listTop + 3))};
  }

  // v15: "Recent Books" text top is level with the cover top, comfortably
  // below the calendar divider, with a larger gap to the five-book list.
  const int headerH = 14;
  // v39: a drawn checkbox keeps the ☑️ marker legible on 1-bit e-ink.
  drawCheckMark(r, rightX, coverY + 3, 12);
  r.drawText(kHeaderFont, rightX + 18, coverY + 1, tr(STR_NSHOME_RECENT_READ), true);

  // v12: Recent Books starts at index 1, skipping the Now Reading book so the
  // two columns never show the same title.
  const int recentStart = books.size() > 0 ? 1 : 0;
  if (hits) hits->recentStartIndex = recentStart;
  const int rows = std::min<int>(5, std::max(0, static_cast<int>(books.size()) - recentStart));

  if (!books.empty()) {
    // v12: no cover outline — it read as a vertical line painted on the art.
    if (hits) hits->nowReadingCover = {int16_t(coverX), int16_t(coverY), int16_t(coverW), int16_t(coverH)};
    const int pct = loadBookProgress(books.front().path);
    drawProgress(r, coverX, coverBarY, coverW, pct, coverBarH);
  } else {
    r.drawText(kHeaderFont, x + 4, listTop, tr(STR_NSHOME_NO_BOOKS), true);
  }

  // ---- Right column: five evenly spaced recent books ----
  // The last row's progress bar is pinned to coverBarY so both columns' bars
  // finish on the same horizontal line; the other rows divide the slack evenly.
  const int listBarH = 6;
  // v16: the v15 13px gap let the descender of SMALL_FONT_ID touch the bar
  // below it. Lift every row title by 6px; lastTitleY is derived from the same
  // gap so the fifth bar still lines up exactly with the cover's bar.
  const int titleBarGap = 30;   // v39: more air between row title and progress bar
  const int headGap = 32;       // v39: reclaim space so five rows still fit
  const int firstTitleY = coverY + 1 + headerH + headGap;
  const int lastTitleY = coverBarY - titleBarGap;
  const int rowH2 = std::max(24, (lastTitleY - firstTitleY) / 4);

  for (int i = 0; i < rows; ++i) {
    const RecentBook& b = books[recentStart + i];
    const int ry = (i == 4) ? lastTitleY : firstTitleY + i * rowH2;
    if (hits && i < 5) {
      // v39: the row is taller now that the title/bar gap grew; extend the hit
      // area through the progress bar so the whole visual row stays tappable.
      hits->recent[i] = {int16_t(rightX - 2), int16_t(ry - 2), int16_t(std::max(0, rightW + 4)),
                         int16_t(std::max(0, titleBarGap + listBarH + 2))};
      hits->recentCount = i + 1;
    }
    const int pct = loadBookProgress(b.path);
    char pctText[8] = {};
    int pctWidth = 0;
    if (pct >= 0) {
      std::snprintf(pctText, sizeof(pctText), "%d%%", pct);
      pctWidth = r.getTextWidth(kListFont, pctText);
    }
    const int titleMax = std::max(24, rightW - pctWidth - 8);
    drawFittedText(r, kListFont, rightX, ry, b.title, titleMax);
    if (pctWidth > 0) r.drawText(kListFont, rightX + rightW - pctWidth, ry, pctText, true);
    const int barY = ry + titleBarGap;
    drawProgress(r, rightX, barY, rightW, pct, listBarH);
    // v39: no rule between books — the extra vertical air is the separator.
  }

  // ---- Long-press wallpaper picker ----
  if (bannerMenuOpen) {
    const int panelX = x + 18;
    const int panelY = capY + 4;
    const int panelW = w - 36;
    const int panelH = 112;
    r.fillRect(panelX, panelY, panelW, panelH, false);
    r.drawRect(panelX, panelY, panelW, panelH, true);
    r.drawText(SMALL_FONT_ID, panelX + 8, panelY + 6, tr(STR_NSHOME_CHOOSE_WALLPAPER), true);
    const int gap = 8;
    const int previewW = (panelW - 16 - gap * 2) / kBannerCount;
    const int previewH = 50;
    const int previewY = panelY + 24;
    if (hits) hits->bannerChoiceCount = 0;
    for (int i = 0; i < kBannerCount; ++i) {
      const int px = panelX + 8 + i * (previewW + gap);
      drawBanner(r, i, localBannerPath, px, previewY, previewW, previewH);
      if (i == bannerIndex) {
        r.drawRect(px - 2, previewY - 2, previewW + 4, previewH + 4, true);
      } else {
        r.drawRect(px, previewY, previewW, previewH, true);
      }
      r.drawText(SMALL_FONT_ID, px + (previewW - 6) / 2, previewY + previewH + 3, kBanners[i].label, true);
      if (hits && i < kBannerCount) {
        hits->bannerChoices[i] = {int16_t(px - 2), int16_t(previewY - 2), int16_t(previewW + 4),
                                  int16_t(previewH + 18)};
        hits->bannerChoiceCount = i + 1;
      }
    }
  }
}

}  // namespace nshome
