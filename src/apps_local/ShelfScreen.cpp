#include "ShelfScreen.h"

#include <FreeInkUIIcon.h>
#include <I18n.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../../lib/GfxRenderer/ChromeRegion.h"
#include <GfxRenderer.h>
#include "components/NavBar.h"
#include "components/UITheme.h"
#include "ui/BackButton.h"
#include "ui/ExtraIcons.h"
#include "ui/PageIndicator.h"
#include "ui/PixelMenu.h"
#include "ui/ToyboxIcons.h"

namespace shelfui {
const UiLabel kDoneChip = trLabel(STR_UI_DONE_E782E7);
constexpr int kPagerHeight = 64;
constexpr int kPagerReserve = kPagerHeight + 16;

// v12: Apps pagination uses a row of small rings; the current page is filled
// solid black, the others are hollow. No numeric counter.
void drawPageDots(fui::DrawTarget& target, fui::Rect band, int page, int pages) {
  const auto ink = fui::Paint::solid(fui::Color::Black);
  const int count = std::max(1, std::min(pages, 14));
  const int radius = 4;
  const int step = std::min(22, std::max(12, band.width / (count + 2)));
  const int cy = band.y + band.height / 2;
  const int x0 = band.x + (band.width - step * (count - 1)) / 2;
  for (int n = 0; n < count; ++n) {
    const int cx = x0 + n * step;
    for (int dy = -radius; dy <= radius; ++dy) {
      const int half = int(std::sqrt(float(radius * radius - dy * dy)));
      if (n == page - 1) {
        target.fill(fui::makeRect(int16_t(cx - half), int16_t(cy + dy), int16_t(half * 2 + 1), 1), ink);
      } else {
        if (half <= 1)
          target.fill(fui::makeRect(int16_t(cx - 1), int16_t(cy + dy), 3, 1), ink);
        else {
          target.fill(fui::makeRect(int16_t(cx - half), int16_t(cy + dy), 2, 1), ink);
          target.fill(fui::makeRect(int16_t(cx + half - 1), int16_t(cy + dy), 2, 1), ink);
        }
      }
    }
  }
}
int rowHeight() {
  if (!chrome::lightHeader) return pixelui::kRowHeight;
  return 74;
}
int pagerReserve() { return chrome::lightHeader ? 60 : kPagerReserve; }
// v13: the Apps folder is a top-level page with the shared bottom nav bar.
// The bar reserve applies whether or not the list paginates, so the last row
// and the page dots both clear it.
int navReserve() { return navbar::bottomReserve(); }

fui::Rect listBand(const fui::DeviceContext& device, bool hasPages) {
  return pixelui::geometry(device, (hasPages ? pagerReserve() : 0) + navReserve()).body;
}
Paging pagingFor(const fui::DeviceContext& device, int count) {
  const int whole = std::min(9, std::max(1, int(listBand(device, false).height) / rowHeight()));
  if (count <= whole) return {whole, 1};
  const int paged = std::min(9, std::max(1, int(listBand(device, true).height) / rowHeight()));
  return {paged, pageCountFor(count, paged)};
}

int pageFor(const int selected, const int rowsPerPage) {
  if (rowsPerPage <= 0 || selected <= 0) return 0;
  return selected / rowsPerPage;
}

int pageCountFor(const int itemCount, const int rowsPerPage) {
  if (rowsPerPage <= 0 || itemCount <= 0) return 1;
  return (itemCount + rowsPerPage - 1) / rowsPerPage;
}

// v14: fixed 3x4 grid paging for the top-level Apps page.
Paging gridPagingFor(const int count) { return {kGridPerPage, pageCountFor(count, kGridPerPage)}; }

int rowForPage(const int page, const int rowsPerPage) {
  if (rowsPerPage <= 0 || page <= 0) return 0;
  return page * rowsPerPage;
}

int resumeRowFor(const int rememberedRow, const int itemCount) {
  if (itemCount <= 0 || rememberedRow <= 0) return 0;
  return rememberedRow >= itemCount ? itemCount - 1 : rememberedRow;
}

int pageStep(const int page, const int pageCount, const int delta) {
  if (pageCount <= 1) return 0;
  // Modulo of a negative left operand is negative in C++, so the step is
  // normalised into 0..pageCount-1 before it is added.
  const int step = ((delta % pageCount) + pageCount) % pageCount;
  const int from = page < 0 ? 0 : page % pageCount;
  return (from + step) % pageCount;
}

int pageStepClamped(const int page, const int pageCount, const int delta) {
  if (pageCount <= 1) return 0;
  const int from = page < 0 ? 0 : (page >= pageCount ? pageCount - 1 : page);
  const int to = from + delta;
  if (to < 0) return 0;
  return to >= pageCount ? pageCount - 1 : to;
}

namespace {
constexpr int kFullSizeIcon = 40;
constexpr int kVisibilityIconRightMargin = 14;

struct Rows {
  const MenuModel& model;
  char label[96]{};
  static void provide(void* context, uint16_t index, fui::ListItem& item) {
    auto& self = *static_cast<Rows*>(context);
    item = self.model.items[index];
    if (self.model.icons && self.model.icons[index]) item.icon = fui::bitmapFromIcon(*self.model.icons[index]);
    item.toggle = self.model.checks != nullptr;
    if (item.toggle) {
      item.icon = fui::bitmapFromIcon(self.model.checks[index] ? extra_checked_32 : extra_unchecked_32);
      item.toggle = false;
      // Reserve the value slot for the app icon drawn at the right edge.
      if (self.model.useFullSizeIcons) item.value = "";
    }
    pixelui::copyNatural(self.label, sizeof(self.label), item.label);
    item.label = self.label;
  }
};
}  // namespace

// v14: top-level Apps page as a 3x4 icon grid -- big picture, small label,
// thin gray dividers. Layout and hits are drawn directly through DrawTarget so
// it stays independent of the SDK list machinery; each cell routes ActionOpen
// with the same absolute row value the list used, so ShelfFolderActivity's
// open/hide logic needs no changes.
void buildGridMenu(toybox::Screen& screen, const MenuModel& model) {
  const auto device = screen.device();
  const auto geometry = pixelui::geometry(device);
  const auto& metrics = UITheme::getInstance().getMetrics();

  // Keep the shared battery/clock strip, no title/back/full-width black band.
  if (model.renderer)
    GUI.drawHeader(*model.renderer,
                   Rect{0, metrics.topPadding, model.renderer->getScreenWidth(), metrics.batteryBarHeight}, nullptr);
  chrome::recordPaintedHeader(0, false);
  backui::publish(false, geometry.back);

  const bool hasPages = model.pageCount > 1;
  // Reserve the shared nav bar plus a slim 44px band for the page dots; every
  // remaining pixel goes to the 3x4 grid so the icons stay large.
  pixelui::begin(screen, navReserve() + (hasPages ? 44 : 0));
  const auto body = screen.body();

  const auto gridPaint = fui::Paint::dither(fui::Color::LightGray);
  const auto ink = fui::Paint::solid(fui::Color::Black);

  // Page dots band sits just below the grid, above the shared nav bar.
  if (hasPages) {
    const auto dots = fui::makeRect(body.x, body.bottom(), body.width, 44);
    drawPageDots(screen.target(), fui::makeRect(dots.x + 44, dots.y, dots.width - 88, dots.height), model.page + 1,
                 model.pageCount);
    for (int direction : {-1, 1}) {
      const auto arrow = fui::makeRect(direction < 0 ? dots.x : dots.right() - 44, dots.y, 44, dots.height);
      const bool enabled = model.page + direction >= 0 && model.page + direction < model.pageCount;
      const int cx = arrow.x + arrow.width / 2, cy = arrow.y + arrow.height / 2;
      const auto paint = enabled ? ink : gridPaint;
      screen.target().line({int16_t(cx - direction * 4), int16_t(cy - 7)}, {int16_t(cx + direction * 4), int16_t(cy)},
                           2, paint);
      screen.target().line({int16_t(cx + direction * 4), int16_t(cy)}, {int16_t(cx - direction * 4), int16_t(cy + 7)},
                           2, paint);
      if (enabled) screen.frame().hit(arrow, ActionGoToPage, model.page + direction, fui::InputTouch);
    }
  }

  const fui::Rect cells = body;
  const int cellW = cells.width / kGridColumns;
  const int cellH = cells.height / kGridRows;

  // Thin gray grid lines (inner only), so cells read as one calm matrix.
  for (int c = 1; c < kGridColumns; ++c)
    screen.target().fill(fui::makeRect(int16_t(cells.x + c * cellW), cells.y, 1, cells.height), gridPaint);
  for (int r = 1; r < kGridRows; ++r)
    screen.target().fill(fui::makeRect(cells.x, int16_t(cells.y + r * cellH), cells.width, 1), gridPaint);

  for (int i = 0; i < model.count && i < kGridPerPage; ++i) {
    const int col = i % kGridColumns, row = i / kGridColumns;
    const auto cell = fui::makeRect(int16_t(cells.x + col * cellW), int16_t(cells.y + row * cellH),
                                    int16_t(cellW), int16_t(cellH));
    // Big icon above, small label below; both centred in the cell.
    const int labelH = 16;
    const int iconBox = std::max(1, std::min(cellW, cellH - labelH - 6));
    const int iconX = cell.x + (cell.width - iconBox) / 2;
    const int iconY = cell.y + (cell.height - labelH - iconBox) / 2;
    if (model.icons && model.icons[i])
      screen.target().bitmap(fui::makeRect(int16_t(iconX), int16_t(iconY), int16_t(iconBox), int16_t(iconBox)),
                             fui::bitmapFromIcon(*model.icons[i]), fui::BitmapMode::Contain, ink);
    fui::TextStyle label;
    label.font = pixelui::kSmall;
    label.maxLines = 1;
    label.align = fui::TextAlign::Center;
    label.color = fui::Color::Black;
    screen.target().text(fui::makeRect(cell.x, int16_t(cell.bottom() - labelH - 2), cell.width, labelH),
                         model.items[i].label, label);
    // Hit covers the whole cell; value is the absolute row (items[i].actionValue).
    screen.frame().hit(cell, ActionOpen, model.items[i].actionValue, fui::InputTouch);
  }
}

void buildMenu(toybox::Screen& screen, const MenuModel& model) {
  const bool choosing = model.checks != nullptr;
  const auto device = screen.device();
  const auto geometry = pixelui::geometry(device);
  char counter[32]{};
  if (model.hideHeader) {
    // Top-level Apps tab: keep the shared battery/clock strip, but no title,
    // back arrow or full-width black band.
    const auto& metrics = UITheme::getInstance().getMetrics();
    if (model.renderer)
      GUI.drawHeader(*model.renderer,
                     Rect{0, metrics.topPadding, model.renderer->getScreenWidth(), metrics.batteryBarHeight},
                     nullptr);
    // v12: don't let the white status strip get inverted into a black band.
    chrome::recordPaintedHeader(0, false);
    backui::publish(false, geometry.back);
  } else {
    pixelui::Header heading;
    heading.title = model.title;
    heading.back = device.hasTouch;
    if (model.pageCount > 1) {
      std::snprintf(counter, sizeof(counter), "%d/%d", model.page + 1, model.pageCount);
      heading.rightLabel = counter;
    }
    if (choosing) heading.trailingLabel = kDoneChip;
    if (!choosing) heading.mark = fui::bitmapFromIcon(icon_go_settings_32);
    pixelui::headerWithSelectedColor(screen.target(), device, heading, model.outputInverted);
    backui::publish(heading.back, geometry.back);
    fui::ButtonProps headerHit;
    headerHit.styles.explicitlySet = true;
    headerHit.action = ActionChoose;
    headerHit.minTouchSize = 0;
    auto headerTarget = geometry.header;
    if (heading.back) {
      headerTarget.x = static_cast<int16_t>(geometry.back.right() + 4);
      headerTarget.width = static_cast<int16_t>(device.width - headerTarget.x);
    }
    screen.button(headerHit, headerTarget);
  }

  pixelui::begin(screen, (model.pageCount > 1 ? pagerReserve() : 0) + navReserve());
  if (model.pageCount > 1) {
    // v13: the pager band sits on a body that clears the shared bottom bar.
    const auto body = pixelui::geometry(device, navReserve()).body;
    const int rowsBottom = body.y + std::min(9, int(screen.body().height) / rowHeight()) * pixelui::kRowHeight;
    if (chrome::lightHeader) {
      const auto band = fui::makeRect(body.x, body.bottom() - 48, body.width, 48);
      const auto ink = fui::Paint::solid(fui::Color::Black);
      screen.target().fill(fui::makeRect(band.x, band.y, band.width, 1), fui::Paint::dither(fui::Color::DarkGray));
      // v12: dots instead of the numeric "1/3" counter.
      drawPageDots(screen.target(), fui::makeRect(band.x + 44, band.y, band.width - 88, band.height),
                   model.page + 1, model.pageCount);
      for (int direction : {-1, 1}) {
        const auto arrow = fui::makeRect(direction < 0 ? band.x : band.right() - 48, band.y, 48, 48);
        const bool enabled = model.page + direction >= 0 && model.page + direction < model.pageCount;
        const int cx = arrow.x + 24, cy = arrow.y + 24;
        const auto paint = enabled ? ink : fui::Paint::dither(fui::Color::LightGray);
        screen.target().line({int16_t(cx - direction * 4), int16_t(cy - 7)}, {int16_t(cx + direction * 4), int16_t(cy)},
                             2, paint);
        screen.target().line({int16_t(cx + direction * 4), int16_t(cy)}, {int16_t(cx - direction * 4), int16_t(cy + 7)},
                             2, paint);
        if (enabled) screen.frame().hit(arrow, ActionGoToPage, model.page + direction, fui::InputTouch);
      }
    } else {
      const auto bar = pageui::afterContent(body, rowsBottom, kPagerHeight);
      // v12: dots instead of numbers; keep the left/right page hits.
      const auto ink = fui::Paint::solid(fui::Color::Black);
      drawPageDots(screen.target(), fui::makeRect(bar.x + 44, bar.y, bar.width - 88, bar.height),
                   model.page + 1, model.pageCount);
      for (int direction : {-1, 1}) {
        const auto arrow = fui::makeRect(direction < 0 ? bar.x : bar.right() - 44, bar.y, 44, bar.height);
        const int enabled = model.page + direction >= 0 && model.page + direction < model.pageCount;
        const int cx = arrow.x + arrow.width / 2, cy = arrow.y + arrow.height / 2, d = 8;
        if (enabled) {
          screen.target().line({int16_t(cx - direction * 4), int16_t(cy - d)}, {int16_t(cx + direction * 4), int16_t(cy)},
                               2, ink);
          screen.target().line({int16_t(cx + direction * 4), int16_t(cy)}, {int16_t(cx - direction * 4), int16_t(cy + d)},
                               2, ink);
          screen.frame().hit(arrow, ActionGoToPage, model.page + direction, fui::InputTouch);
        }
      }
    }
  }
  if (model.count <= 0) {
    const auto body = screen.body();
    fui::ButtonProps empty;
    empty.styles.explicitlySet = true;
    empty.action = ActionChoose;
    empty.minTouchSize = 0;
    screen.button(empty, body);
    pixelui::text(screen.target(), fui::makeRect(body.x, body.y + body.height / 2 - 60, body.width, 50),
                  tr(STR_UI_NOTHING_HERE_98776D));
    fui::TextStyle hint;
    hint.font = pixelui::kSmall;
    hint.align = fui::TextAlign::Center;
    hint.maxLines = 3;
    screen.target().text(fui::makeRect(body.x, body.y + body.height / 2, body.width, 96),
                         tr(STR_UI_TAP_TO_CHOOSE_WHAT_THIS_FOLDER_40CD3E), hint);
    return;
  }
  Rows source{model, {}};
  fui::ListProps props;
  pixelui::styleList(props);
  props.rowProvider = &Rows::provide;
  props.rowProviderCtx = &source;
  props.count = static_cast<uint16_t>(model.count);
  props.topIndex = 0;
  props.selectedIndex = static_cast<int16_t>(model.selected < 0 ? -1 : std::min(model.count - 1, model.selected));
  props.action = choosing ? ActionToggleShown : ActionOpen;
  props.labelText.maxLines = 1;
  props.labelText.bold = false;
  props.toggleCheckbox = true;
  props.toggleWidth = props.toggleHeight = 32;
  props.scrollIndicator = false;
  if (choosing && model.useFullSizeIcons) props.valueInset = kFullSizeIcon;
  if (chrome::lightHeader) {
    props.rowHeight = rowHeight();
    props.rowPaddingY = 8;
    props.iconSize = model.useFullSizeIcons && !choosing ? kFullSizeIcon : 30;
    props.labelText.font = 1;
    props.labelText.maxLines = 1;
    props.rowStyles.normal.borderWidth = 0;
    props.rowStyles.normal.background = fui::Paint::solid(fui::Color::White);
    props.rowStyles.normal.foreground = fui::Paint::solid(fui::Color::Black);
    props.rowStyles.selected = props.rowStyles.focused = props.rowStyles.active = props.rowStyles.normal;
    props.separatorPaint = fui::Paint::dither(fui::Color::DarkGray);
    props.selectionMarker = fui::SelectionMarker::Underline;
    props.markerThickness = 1;
    fui::list(screen.frame(), screen.body(), props);
  } else {
    // Shelf rows contain one label and one fixed-size icon. Measure their
    // shared height once; the SDK still owns drawing and interaction.
    props = screen.resolveListProps(props);
    fui::ListItem sample;
    Rows::provide(&source, 0, sample);
    const auto rowHeight =
        fui::measureListRow(screen.target(), screen.frame().assets(), screen.body().width, props, sample).height;
    fui::list(screen.frame(), screen.body(), props);
    const auto body = screen.body();
    const int rows = std::min(model.count, int(body.height) / std::max(1, int(rowHeight)));
    if (rows)
      screen.target().stroke(fui::makeRect(body.x, body.y, body.width, rows * rowHeight),
                             fui::Paint::solid(fui::Color::Black), pixelui::kBorder);
  }
  if (choosing && model.icons) {
    const auto body = screen.body();
    const int size = model.useFullSizeIcons ? kFullSizeIcon : 32;
    for (int n = 0; n < model.count; ++n)
      if (model.icons[n]) {
        const bool selected = n == props.selectedIndex;
        screen.target().bitmap(
            fui::makeRect(body.right() - kVisibilityIconRightMargin - size,
                          body.y + n * rowHeight() + (rowHeight() - size) / 2, size, size),
            fui::bitmapFromIcon(*model.icons[n]), fui::BitmapMode::Contain,
            fui::Paint::solid(selected && !chrome::lightHeader ? fui::Color::White : fui::Color::Black));
      }
  }
}
}  // namespace shelfui
