#pragma once

// Shared bottom navigation bar for the four top-level NSReaderOS tabs
// (Home / Library / Apps / Settings).
//
// Why a shared component: the four tabs are four independent Activities, each
// with its own render() that calls clearScreen() then displayBuffer(FAST).
// clearScreen() only memsets the in-memory framebuffer -- it does NOT drive a
// panel waveform -- and FAST_REFRESH is a pixel-differential refresh: only
// pixels whose target value changed are driven on the panel. So if every page
// paints a byte-identical bar into the SAME rectangle, the bar's pixels never
// change across a tab switch, the differential refresh leaves them alone, and
// the bar reads as permanently resident while only the content area changes.
// The only pixels that change are the 4px underline, which moves to the active
// tab -- exactly the "indicator moves, icons stay" effect we want.
//
// To stay byte-identical with Home's CoverGridHomeUi::drawTabs(), EVERY value
// below mirrors that function: the rect, the four v8nav glyphs in the same
// order, the plain white/black styles, iconSize 40, the 4px black underline,
// and the same TabBarProps. Do not "tidy up" any of these numbers on one page
// alone -- that is exactly what breaks the differential and brings the flicker
// back.

#include <FreeInkUI.h>

#include <algorithm>

#include "../apps_local/home/HomeScreen.h"  // homeui::Icon / homeui::drawIcon
#include "components/UITheme.h"

namespace navbar {
namespace fui = freeink::ui;

// Action id used only by the four nav tabs. Above every page's own action
// range (UiListActivity uses 1..7, shelfui uses 1..5, Home uses SELECT=1), so a
// tab tap can never be confused with a row / page action.
constexpr fui::ActionId ACTION = 40;

// Tab order matches Home's default four visible tabs and the painter below:
//   Home (Games slot) / Library (Recent slot) / Apps / Settings.
enum Tab : int16_t { TabHome = 0, TabLibrary = 1, TabApps = 2, TabSettings = 3, TabCount = 4 };

constexpr int COVER_CELL_INSET = 6;  // shared with CoverGridHomeUi::coverGeometry

// v14: FIXED geometric constants for the bar. Do NOT derive these from the
// shared ThemeTokens. spaceSm is recomputed as lineHeight/6 from whichever
// target last called refreshSharedUiThemeTokens() (header paint, cover prep,
// ...), so it drifts between renders -- which made the icons hop vertically
// when switching pages and again after Library covers finished loading. The
// bar is a fixed piece of screen furniture: pin it to the safe-area bottom.
constexpr int kBarBottomGap = 4;  // was theme.spaceSm (default 4), now constant

// Bar height from the active theme; BaseMetrics::coverGridTabBarHeight = 72.
// Read through UITheme so a themed override cannot desync us from Home.
inline int barHeight() { return UITheme::getInstance().getMetrics().coverGridTabBarHeight; }

// Pixels a page must reserve at the bottom so its last row / pager / footer
// clears the bar: bar height + the small gap above it + breathing room.
// Theme-independent (content margins only, not bar pixels).
inline int bottomReserve() { return barHeight() + 8; }

// The exact bar rectangle Home uses in its Framed layout. Any page drawing the
// bar MUST use this so the icons land on the same rows/columns.
// v14: `theme` is kept only for signature compatibility -- the rectangle no
// longer reads any token from it (see kBarBottomGap). This keeps the four
// pages byte-identical AND pixel-stable across cover-load / header repaints.
inline fui::Rect barRect(GfxRenderer& renderer, const fui::ThemeTokens& /*theme*/) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto safe = UITheme::getInstance().getScreenSafeArea(renderer, true);
  const int hInset = std::max(0, int(metrics.headerSidePadding) - COVER_CELL_INSET - safe.x);
  // coverGeometry(): out.tabs starts at the bottom of the safe area, less the
  // small gap and the tab bar height; the Framed branch then narrows it by 12
  // on each side relative to body (body.x == safe.x + hInset).
  const int tabsY = safe.y + safe.height - kBarBottomGap - metrics.coverGridTabBarHeight;
  return fui::makeRect(static_cast<int16_t>(safe.x + hInset + 12), static_cast<int16_t>(tabsY),
                       static_cast<int16_t>(safe.width - hInset * 2 - 24),
                       static_cast<int16_t>(metrics.coverGridTabBarHeight));
}

// The four pure v8nav glyphs, in the same order Home's homemenu::at() maps
// the default 0x003a visible set (Games/Recent/Apps/Settings) to icons:
//   Games -> Home, Recent -> Library, Apps -> Apps, Settings -> Settings.
inline homeui::Icon iconForTab(int index) {
  switch (index) {
    case TabHome:
      return homeui::Icon::Home;
    case TabLibrary:
      return homeui::Icon::Library;
    case TabApps:
      return homeui::Icon::Apps;
    case TabSettings:
      return homeui::Icon::Settings;
    default:
      return homeui::Icon::Home;
  }
}

// Plain C function pointer painter (the SDK's TabIconPainter signature), so it
// can be shared verbatim by every page. Draws through homeui::drawIcon -- the
// exact call Home uses -- so the glyph bytes are identical.
inline bool iconPainter(fui::DrawTarget& target, fui::Rect iconRect, const fui::TabItem& tab, uint8_t, void*) {
  homeui::drawIcon(target, iconRect, iconForTab(tab.value), false);
  return true;
}

// Draw the four-icon bar into `frame` and register its hit areas.
// `selected` is one of Tab*; it puts the black underline on that slot.
// Passing -1 draws no underline (used while a sub-page owns the screen).
template <typename FrameT>
void draw(FrameT& frame, GfxRenderer& renderer, const fui::ThemeTokens& theme, int selected) {
  const fui::Rect rect = barRect(renderer, theme);

  fui::TabItem items[TabCount];
  for (int i = 0; i < TabCount; ++i) {
    items[i] = fui::tabItem(i, i == selected);
    items[i].label = "";
  }

  fui::TabBarProps props;
  props.tabs = items;
  props.count = TabCount;
  props.layout = fui::TabBarLayout::SpaceBetween;
  props.action = ACTION;
  props.inputMask = fui::InputTouch;
  props.iconSize = 40;
  props.iconPainter = &iconPainter;
  props.tabStyles.explicitlySet = true;
  props.tabStyles.normal.background = fui::Paint::solid(fui::Color::White);
  props.tabStyles.normal.foreground = fui::Paint::solid(fui::Color::Black);
  props.tabStyles.selected = props.tabStyles.normal;
  props.tabStyles.focused = props.tabStyles.normal;
  props.tabStyles.active = props.tabStyles.normal;
  props.tabStyles.disabled = props.tabStyles.normal;
  props.selectedUnderline = 4;
  props.selectedUnderlinePaint = fui::Paint::solid(fui::Color::Black);
  props.tabInset = fui::Insets{4, 4, 4, 4};
  props.contentInset = fui::Insets{0, 0, 0, 0};
  props.text.maxLines = 1;
  props.distributedSlotWidth = 0;

  fui::tabBar(frame, rect, props);
}

}  // namespace navbar
