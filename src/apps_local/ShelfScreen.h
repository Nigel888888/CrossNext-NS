#pragma once
#include <I18n.h>
#include <Icon.h>

#include "ui/ToyboxScreen.h"

class GfxRenderer;

namespace shelfui {
namespace fui = freeink::ui;
enum : fui::ActionId {
  ActionOpen = 1,
  ActionGoToPage = 3,
  ActionChoose = 4,
  ActionToggleShown = 5,
};
// v14: top-level Apps page is a 3x4 icon grid (12 per page).
constexpr int kGridColumns = 3;
constexpr int kGridRows = 4;
constexpr int kGridPerPage = kGridColumns * kGridRows;
extern const UiLabel kDoneChip;
struct Paging {
  int rowsPerPage;
  int pageCount;
};
struct MenuModel {
  const freeink::Icon* const* icons = nullptr;
  const char* title = "";
  const freeink::Icon* mark = nullptr;
  const bool* checks = nullptr;
  // A single page; actionValue remains the absolute row in the current mode.
  const fui::ListItem* items = nullptr;
  int count = 0;
  int selected = 0;
  int page = 0;
  int pageCount = 1;
  bool outputInverted = false;
  bool useFullSizeIcons = false;
  GfxRenderer* renderer = nullptr;
  // v9 top-level Apps page is icon-only: keep the original body geometry but
  // skip the full-width header band, title, back arrow and settings chip;
  // only the shared battery/clock strip is drawn.
  bool hideHeader = false;
};
Paging pagingFor(const fui::DeviceContext& device, int count);
// v14: 3x4 grid paging for the top-level Apps page.
Paging gridPagingFor(int count);
void buildGridMenu(toybox::Screen& screen, const MenuModel& model);
fui::Rect listBand(const fui::DeviceContext& device, bool hasPages);
int pageFor(int selected, int rowsPerPage);
int pageCountFor(int itemCount, int rowsPerPage);
int rowForPage(int page, int rowsPerPage);
int resumeRowFor(int rememberedRow, int itemCount);
int pageStep(int page, int pageCount, int delta);
int pageStepClamped(int page, int pageCount, int delta);
void buildMenu(toybox::Screen& screen, const MenuModel& model);
}  // namespace shelfui
