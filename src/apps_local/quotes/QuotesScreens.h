#pragma once
#include "../ui/PagedText.h"
#include "../ui/ToyboxScreen.h"
namespace quotesui {
namespace fui = freeink::ui;
// Dedicated font slot for the inline AI explanation box. It is bound to the
// built-in CJK face by QuotesActivity::render() so Chinese answers render
// complete regardless of the quote body's user-selected font. Slot 4 is free
// in the detail view (its chrome uses 0/1/2/3/5).
inline constexpr fui::FontId kAiExplainFont = 4;
enum : fui::ActionId {
  Tab = 1,
  Sort,
  Open,
  Favorite,
  Page,
  TextPage,
  QuotePage,
  TextSettings,
  PickFont,
  PickSize,
  SetAlignment,
  SaveTextSettings,
  Options,
  ConfirmRemove,
  Cancel,
  Back,
  BookTab,
  AiExplain,
  AiExplainPage,
  Delete,
  Manage,
  ToggleSelect,
  SelectAll,
  DeleteSelected,
  ExitManage
};
struct Row {
  char title[192]{}, author[128]{}, preview[320]{};
  int index = 0, page = 0, count = 0;
  bool selected = false;
};
struct ListModel {
  const Row* rows = nullptr;
  int visible = 0, total = 0, books = 0, favorites = 0, tab = 0, page = 0, pages = 1;
  bool inBook = false, oldest = false, bookFavoritesOnly = false, manage = false;
  const char* title = "";
  const char* author = "";
  int bookTotal = 0, bookFavorites = 0;
};
inline constexpr int kMaxRows = 6;
struct TextSettingsModel {
  const char* font = "";
  uint8_t pointSize = 14, alignment = 0;
  bool saveFailed = false;
};
void textSettings(toybox::Screen&, const TextSettingsModel&);
int capacity(const fui::DeviceContext&, bool books = false);
const char* savedDateFormat();
void list(toybox::Screen&, const ListModel&);
struct DetailModel {
  const char* title = "";
  const char* author = "";
  const char* body = "";
  const char* saved = "";
  const char* dateFormat = nullptr;
  int page = 0, bodyPage = 0, quoteIndex = 0, quoteCount = 1;
  pagedtext::Alignment alignment = pagedtext::Alignment::Left;
  bool favorite = false;
  bool aiEnabled = false;  // show the "AI" chip in the detail header
  // Inline AI explanation rendered in a framed box beneath the sentence. Empty
  // aiText means no cached answer exists -> no box is drawn.
  const char* aiText = "";
  int aiPage = 0;
  int* aiPages = nullptr;  // out: total pages of the inline explanation
};
// Returns the number of body pages. aiWork is optional; when supplied and
// m.aiText is non-empty the framed explanation box is drawn from it.
int detail(toybox::Screen&, const DetailModel&, pagedtext::Work&, pagedtext::Work* aiWork = nullptr);
void message(toybox::Screen&, const char*, bool confirm = false);
}  // namespace quotesui
