#include "QuotesActivity.h"

#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SecureHttpClient.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../ReaderFontSizes.h"
#include "../../SdCardFontSystem.h"
#include "../Shelf.h"
#include "../ui/PixelMenuTheme.h"
#include "../ui/ReadingToolsUi.h"
#include "../ui/ToyboxFonts.h"
#include "QuoteFontSizes.h"
#include "QuotesStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/SideButtonNavigation.h"
#include "fontIds.h"
#include "util/AiCredentials.h"
#include "util/AiExplainCache.h"
#include "util/AiExplainClient.h"
#include "util/TaskWatchdog.h"
namespace fui = freeink::ui;

namespace {
constexpr unsigned long AI_REQUEST_DEADLINE_MS = 60000;
constexpr unsigned long AI_MESSAGE_MS = 4000;
}

namespace {
constexpr const char* builtinFontNames[] = {"Noto Serif", "Noto Sans", "Instrument Serif"};
constexpr StrId builtinFontLabels[] = {StrId::STR_NOTO_SERIF, StrId::STR_NOTO_SANS, StrId::STR_RT_INSTRUMENT_SERIF};
static_assert(std::size(builtinFontNames) == quotes::kBuiltinFamilies &&
              std::size(builtinFontLabels) == quotes::kBuiltinFamilies);

const char* fontLabel(uint8_t family, const char* installed) {
  return *installed ? installed : I18N.get(builtinFontLabels[family]);
}

bool isBuiltinName(const std::string& name) {
  return std::any_of(std::begin(builtinFontNames), std::end(builtinFontNames),
                     [&](const char* builtin) { return name == builtin; });
}

std::vector<uint8_t> quotePointSizes(uint8_t family, const char* installed) {
  const auto& registry = sdFontSystem.registry();
  const char* name = *installed ? installed : builtinFontNames[family];
  const auto* info = registry.findFamily(name);
  auto points = !info          ? std::vector<uint8_t>{}
                : info->vector ? readerFontPointSizes(&registry, name)
                               : info->availableSizes();
  if (!*installed || points.empty()) {
    points.reserve(points.size() + std::size(quotes::kBuiltinPoints[family]));
    for (const uint8_t pt : quotes::kBuiltinPoints[family]) {
      if (!pt) continue;
      const auto at = std::lower_bound(points.begin(), points.end(), pt);
      if (at == points.end() || *at != pt) points.insert(at, pt);
    }
  }
  return points;
}
}  // namespace

int QuotesActivity::listCapacity(const fui::DeviceContext& device) const {
  return quotesui::capacity(device, tab == 1 && !selectedBook);
}

std::unique_ptr<Activity> QuotesActivity::create(GfxRenderer& r, MappedInputManager& i) {
  auto app = makeUniqueNoThrow<QuotesActivity>(r, i);
  if (!app) LOG_ERR("QUOTES", "OOM: %u bytes", unsigned(sizeof(QuotesActivity)));
  return app;
}
QuotesActivity::QuotesActivity(GfxRenderer& r, MappedInputManager& i) : Activity("Quotes", r, i) {}
QuotesActivity::~QuotesActivity() { aiSession_.reset(); }
void QuotesActivity::onEnter() {
  Activity::onEnter();
  navigation.begin(mappedInput.isPressed(MappedInputManager::Button::NavNext) ||
                   mappedInput.isPressed(MappedInputManager::Button::NavPrevious));
  toybox::ensureFonts(renderer);
  savedDateFormat = quotesui::savedDateFormat();
  // v18: reset the per-scan dedup state so every visit re-evaluates the whole
  // clippings file identically.
  seenBodyCount = 0;
  scanBodyHash = quotes::kHashStart;
  if (Storage.exists("/My Clippings.txt")) {
    scanning = Storage.openFileForRead("QUOTES", "/My Clippings.txt", source);
    failed = !scanning;
    if (scanning) {
      const auto size = source.fileSize64();
      if (size > UINT32_MAX) {
        scanning = false;
        failed = true;
      } else {
        scanLength = uint32_t(size);
      }
    }
  }
  requestUpdate();
}
void QuotesActivity::onExit() {
  if (temporaryFont) sdFontSystem.ensureLoaded(renderer);
  source.close();
  Activity::onExit();
}
void QuotesActivity::fail() {
  LOG_ERR("QUOTES", "Quote file or state unavailable");
  failed = true;
  view = View::Notice;
  interactionsReady = false;
  requestUpdate();
}
bool QuotesActivity::readQuote(int slot) {
  if (slot < 0 || slot >= count || !source.seekSet(entries[slot].start)) return false;
  const auto want = std::min(size_t(entries[slot].end - entries[slot].start), sizeof(record) - 1);
  if (source.read(record, want) != int(want)) return false;
  record[want] = 0;
  quotes::parse(record, quote);
  quoteGlyphsReady = false;
  paragraph.pages = 0;
  return true;
}
void QuotesActivity::loadInlineExplain() {
  // Keyed by the sentence, so the answer saved earlier from the dictionary card
  // or the AI page is reused here with no network request.
  inlineExplain[0] = 0;
  hasInlineExplain = false;
  inlinePage = 0;
  inlinePages = 1;
  inlineWork = pagedtext::Work{};
  if (!quote.body || !*quote.body) return;
  std::string cached;
  bool found = AiExplainCache::get(quote.body, cached) && !cached.empty();
  if (!found) {
    // v18: older AI-result cards wrote the answer into the clipping body and
    // appended the source sentence as its last line. The cache is keyed by
    // that sentence, so retry with the final line before giving up. Without
    // this the inline answer (including the Chinese translation) is blank
    // forever for every quote saved from the reader.
    const char* lastLine = quote.body;
    for (const char* p = quote.body; *p; ++p)
      if (*p == '\n' && p[1]) lastLine = p + 1;
    if (lastLine != quote.body && *lastLine)
      found = AiExplainCache::get(lastLine, cached) && !cached.empty();
  }
  if (!found) return;
  std::snprintf(inlineExplain, sizeof(inlineExplain), "%s", cached.c_str());
  hasInlineExplain = true;
  quoteGlyphsReady = false;  // re-prime the face for the answer's Chinese glyphs
}
void QuotesActivity::turnInline(int step) {
  if (!hasInlineExplain || inlinePages <= 1) return;
  const int next = std::clamp(inlinePage + step, 0, inlinePages - 1);
  if (next == inlinePage) return;
  inlinePage = next;
  interactionsReady = false;
  requestUpdate();
}
void QuotesActivity::recordQuote() {
  const uint32_t start = nextStart;
  const uint32_t end = scanOffset;
  uint64_t key = scanHash;
  for (int n = 0; n < 4; ++n) key = quotes::hashByte(key, uint8_t(start >> (n * 8)));
  const uint64_t bodyHash = scanBodyHash;
  // v18: collapse the duplicate sentences left by earlier firmware, which
  // saved the full AI answer (with a different "Added on" timestamp) every
  // time. Hash only the body lines, not the timestamped header, so identical
  // sentences compare equal regardless of when they were written.
  bool duplicate = false;
  for (int n = 0; n < seenBodyCount; ++n)
    if (seenBodies[n] == bodyHash) {
      duplicate = true;
      break;
    }
  if (!duplicate && seenBodyCount < kDedupWindow) seenBodies[seenBodyCount++] = bodyHash;
  // Reset every per-record accumulator before any early return.
  scanBodyHash = quotes::kHashStart;
  scanHeaderBytes = scanHeaderLines = 0;
  nextStart = end;
  scanHash = quotes::kHashStart;
  if (duplicate) return;
  const int slot = count < quotes::kMax ? (oldest + count++) % quotes::kMax : oldest;
  if (count == quotes::kMax && entries[slot].end) oldest = (oldest + 1) % quotes::kMax;
  auto& entry = entries[slot];
  entry = {};
  entry.start = start;
  entry.end = end;
  entry.key = key;
  record[scanHeaderBytes] = 0;
  quotes::parse(record, quote, true);
  entry.book = quotes::hashByte(quotes::hash(quote.title), 0);
  for (const char* p = quote.author; *p; ++p) entry.book = quotes::hashByte(entry.book, uint8_t(*p));
  entry.page = std::clamp(quote.page, 0, 65535);
}
void QuotesActivity::rebuild() {
  visibleCount = bookCount = favoriteCount = total = bookTotal = bookFavorites = 0;
  const bool grouping = tab == 1 && !selectedBook;
  for (int rank = 0; rank < count; ++rank) {
    const int slot = (oldest + count - 1 - rank) % quotes::kMax;
    const auto& e = entries[slot];
    if (e.flags & quotes::kHidden) continue;
    const bool favorite = e.flags & quotes::kFavorite;
    ++total;
    if (favorite) ++favoriteCount;
    if (grouping) {
      int n = 0;
      while (n < bookCount && entries[groups[n]].book != e.book) ++n;
      if (n == bookCount) groups[bookCount++] = slot;
    }
    if (selectedBook) {
      if (e.book != selectedBook) continue;
      ++bookTotal;
      if (favorite) ++bookFavorites;
      if (!bookFavoritesOnly || favorite) visible[visibleCount++] = slot;
    } else if (tab == 0 || (tab == 2 && favorite)) {
      visible[visibleCount++] = slot;
    }
  }
  if (grouping) {
    visibleCount = bookCount;
    std::copy(groups, groups + bookCount, visible);
  }
  if (oldFirst) {
    if (selectedBook)
      std::sort(visible, visible + visibleCount,
                [&](uint16_t a, uint16_t b) { return entries[a].page < entries[b].page; });
    else
      std::reverse(visible, visible + visibleCount);
  }
  selection = std::clamp(selection, 0, std::max(0, visibleCount - 1));
}
void QuotesActivity::refresh(bool rebuildIndex, bool repaint) {
  if (rebuildIndex) rebuild();
  cachedCapacity = listCapacity(toybox::makeTarget(renderer).deviceContext());
  if (!visibleCount && (view == View::Detail || view == View::Confirm || view == View::AiExplain)) view = View::List;
  if (view == View::Detail || view == View::Confirm || view == View::AiExplain) {
    if (visibleCount && !readQuote(visible[selection])) fail();
    if (view == View::Detail) loadInlineExplain();
    return;
  }
  const int cap = cachedCapacity;
  const int pages = std::max(1, (visibleCount + cap - 1) / cap);
  listPage = std::clamp(listPage, 0, pages - 1);
  rowCount = 0;
  for (int n = listPage * cap; n < std::min(visibleCount, (listPage + 1) * cap); ++n) {
    const int slot = visible[n];
    auto& r = rows[rowCount++];
    r = {};
    if (!readQuote(slot)) {
      fail();
      return;
    }
    readingui::copyText(r.title, sizeof(r.title), quote.title);
    readingui::copyText(r.author, sizeof(r.author), quote.author);
    readingui::copyText(r.preview, sizeof(r.preview), quote.body);
    r.index = n;
    r.page = quote.page;
    if (tab == 1 && !selectedBook) {
      for (int k = 0; k < count; ++k)
        if (!(entries[k].flags & quotes::kHidden) && entries[k].book == entries[slot].book) ++r.count;
    }
  }
  interactionsReady = false;
  if (repaint) requestUpdate();
}
void QuotesActivity::favorite() {
  if (selection < 0 || selection >= visibleCount || !stateWritable) {
    fail();
    return;
  }
  auto& flags = entries[visible[selection]].flags;
  flags ^= quotes::kFavorite;
  if (!quotes::saveFlags(entries, count)) {
    flags ^= quotes::kFavorite;
    fail();
    return;
  }
  // A quote removed from Favorites falls out of that list. Return to the
  // filtered list instead of switching the text beneath the reader.
  const bool marked = flags & quotes::kFavorite;
  if (!marked && (tab == 2 || (selectedBook && bookFavoritesOnly))) {
    view = View::List;
    listPage = selection / std::max(1, cachedCapacity);
    refresh();
  } else {
    const int change = marked ? 1 : -1;
    favoriteCount += change;
    if (selectedBook) bookFavorites += change;
  }
  interactionsReady = false;
  requestUpdate();
}
void QuotesActivity::turnText(int step) {
  if (view != View::Detail && view != View::AiExplain) return;
  const int next = std::clamp(bodyPage + step, 0, bodyPages - 1);
  if (next == bodyPage) return;
  bodyPage = next;
  interactionsReady = false;
  requestUpdate();
}
void QuotesActivity::turnQuote(int step) {
  if (view != View::Detail || !visibleCount) return;
  const int next = std::clamp(selection + step, 0, visibleCount - 1);
  if (next == selection) return;
  selection = next;
  bodyPage = 0;
  refresh(false);
  interactionsReady = false;
  requestUpdate();
}
void QuotesActivity::turn(int step) {
  if (view == View::AiExplain) {
    turnText(step);
    return;
  }
  if (view == View::Detail) {
    if (hasInlineExplain && inlinePages > 1)
      turnInline(step);
    else if (bodyPages > 1)
      turnText(step);
    else
      turnQuote(step);
    return;
  }
  if (view != View::List) return;
  const int cap = std::max(1, cachedCapacity);
  const int pages = std::max(1, (visibleCount + cap - 1) / cap);
  const int next = std::clamp(listPage + step, 0, pages - 1);
  if (next == listPage) return;
  listPage = next;
  refresh(false);
}
void QuotesActivity::back() {
  if (view == View::Notice) {
    shelf::leave(renderer, mappedInput);
    return;
  }
  if (view == View::Confirm || view == View::TextSettings || view == View::AiExplain) {
    const bool fromAi = view == View::AiExplain;
    if (fromAi)
      view = View::Detail;
    else
      view = view == View::TextSettings ? textSettingsOrigin : View::Detail;
    if (fromAi) loadInlineExplain();  // pick up an answer just generated on the AI page
    navigation.clear();
    interactionsReady = false;
    requestUpdate();
    return;
  }
  if (view == View::Detail) {
    view = View::List;
    listPage = selection / listCapacity(toybox::makeTarget(renderer).deviceContext());
    refresh(false);
    return;
  }
  if (selectedBook) {
    selectedBook = 0;
    bookFavoritesOnly = false;
    oldFirst = false;
    listPage = 0;
    refresh();
    return;
  }
  shelf::leave(renderer, mappedInput);
}

void QuotesActivity::updateQuoteFont() {
  const auto family = SETTINGS.quoteTextFamily;
  auto pt = SETTINGS.quoteTextPointSize;
  sdFontSystem.refreshIfDirty();
  const char* installed = SETTINGS.quoteSdFontFamily;
  if (*installed && !sdFontSystem.registry().findFamily(installed)) installed = "";
  const auto& builtin = quotes::kBuiltinPoints[family];
  const int builtinCount = builtin[2] ? 3 : 2;
  const auto builtInSize = [&] { return std::binary_search(builtin, builtin + builtinCount, pt); };
  if (*installed || !builtInSize()) pt = snapToNearestPointSize(quotePointSizes(family, installed), pt);
  if (*installed || !builtInSize()) {
    const char* name = *installed ? installed : builtinFontNames[family];
    quoteFontId = sdFontSystem.loadTemporaryFont(renderer, name, pt, /* requireBundledDefaults */ false);
    temporaryFont = true;
    if (quoteFontId) return;
    pt = snapToNearestPointSize(builtin, builtinCount, pt);
  }
  if (temporaryFont) {
    sdFontSystem.ensureLoaded(renderer);
    temporaryFont = false;
  }
  const bool small = pt <= builtin[0];
  switch (static_cast<quotes::FontFamily>(family)) {
    case quotes::FontFamily::NotoSerif:
      quoteFontId = small ? toybox::kReadingSmallFontId : toybox::kReadingFontId;
      break;
    case quotes::FontFamily::NotoSans:
      quoteFontId = toybox::sansReadingFont(renderer, small);
      break;
    case quotes::FontFamily::InstrumentSerif:
      quoteFontId = small              ? toybox::kSerifSmallFontId
                    : pt >= builtin[2] ? toybox::kSerifTitleFontId
                                       : toybox::kSerifTileFontId;
      break;
  }
}

void QuotesActivity::pickFont() {
  sdFontSystem.refreshIfDirty();
  const auto& families = sdFontSystem.registry().getFamilies();
  std::vector<std::string> labels;
  labels.reserve(quotes::kBuiltinFamilies + families.size());
  for (const StrId label : builtinFontLabels) labels.emplace_back(I18N.get(label));
  int selected = settingsFontFamily;
  for (const auto& family : families) {
    if (isBuiltinName(family.name)) continue;
    if (family.name == settingsSdFont) selected = static_cast<int>(labels.size());
    labels.push_back(family.name);
  }
  options.show(StrId::STR_FONT, std::move(labels), selected, [this](int choice) {
    if (choice < 0) return;
    if (choice < quotes::kBuiltinFamilies) {
      settingsFontFamily = uint8_t(choice);
      settingsSdFont[0] = 0;
    } else {
      readingui::copyText(settingsSdFont, sizeof(settingsSdFont), options.selectedLabel());
    }
    textSettings.pointSize =
        snapToNearestPointSize(quotePointSizes(settingsFontFamily, settingsSdFont), textSettings.pointSize);
    textSettings.saveFailed = false;
    interactionsReady = false;
  });
}

void QuotesActivity::pickSize() {
  auto points = quotePointSizes(settingsFontFamily, settingsSdFont);
  const uint8_t pt = snapToNearestPointSize(points, textSettings.pointSize);
  std::vector<std::string> labels;
  labels.reserve(points.size());
  int selected = 0;
  for (uint8_t size : points) {
    if (size == pt) selected = static_cast<int>(labels.size());
    char label[40];
    std::snprintf(label, sizeof(label), tr(STR_CARD_POINT_SIZE_FORMAT), unsigned(size));
    labels.emplace_back(label);
  }
  options.show(StrId::STR_SIZE, std::move(labels), selected, [this, points = std::move(points)](int choice) {
    if (choice >= 0 && choice < int(points.size())) {
      textSettings.pointSize = points[choice];
      textSettings.saveFailed = false;
      interactionsReady = false;
    }
  });
}

void QuotesActivity::saveTextSettings() {
  const auto family = SETTINGS.quoteTextFamily;
  const auto pointSize = SETTINGS.quoteTextPointSize;
  const auto alignment = SETTINGS.quoteTextAlignment;
  const bool fontChanged = settingsFontFamily != family || textSettings.pointSize != pointSize ||
                           std::strcmp(settingsSdFont, SETTINGS.quoteSdFontFamily) != 0;
  if (!fontChanged && textSettings.alignment == alignment) {
    back();
    return;
  }
  char previousName[sizeof(settingsSdFont)];
  std::memcpy(previousName, SETTINGS.quoteSdFontFamily, sizeof(previousName));
  SETTINGS.quoteTextFamily = settingsFontFamily;
  SETTINGS.quoteTextPointSize = textSettings.pointSize;
  SETTINGS.quoteTextAlignment = textSettings.alignment;
  std::memcpy(SETTINGS.quoteSdFontFamily, settingsSdFont, sizeof(settingsSdFont));
  if (!SETTINGS.saveToFile()) {
    SETTINGS.quoteTextFamily = family;
    SETTINGS.quoteTextPointSize = pointSize;
    SETTINGS.quoteTextAlignment = alignment;
    std::memcpy(SETTINGS.quoteSdFontFamily, previousName, sizeof(previousName));
    textSettings.saveFailed = true;
    interactionsReady = false;
    requestUpdate();
    LOG_ERR("QUOTES", "Could not save quote text settings");
    return;
  }
  if (fontChanged) {
    quoteFontId = 0;
    quoteGlyphsReady = false;
    paragraph.pages = 0;
  }
  back();
}

void QuotesActivity::route(int action, int value) {
  switch (action) {
    case quotesui::Tab:
      if (value < 0 || value > 2 || (value == tab && !selectedBook)) return;
      tab = value;
      selectedBook = 0;
      bookFavoritesOnly = false;
      listPage = 0;
      oldFirst = false;
      refresh();
      break;
    case quotesui::BookTab:
      if (!selectedBook || value < 0 || value > 1 || bool(value) == bookFavoritesOnly) return;
      bookFavoritesOnly = value == 1;
      listPage = 0;
      refresh();
      break;
    case quotesui::Sort:
      oldFirst = !oldFirst;
      listPage = 0;
      refresh();
      break;
    case quotesui::Open:
      if (value < 0 || value >= visibleCount) return;
      if (tab == 1 && !selectedBook) {
        if (!readQuote(visible[value])) {
          fail();
          return;
        }
        selectedBook = entries[visible[value]].book;
        bookFavoritesOnly = false;
        readingui::copyText(bookTitle, sizeof(bookTitle), quote.title);
        readingui::copyText(bookAuthor, sizeof(bookAuthor), quote.author);
        oldFirst = true;
        listPage = 0;
        refresh();
      } else {
        selection = value;
        bodyPage = 0;
        view = View::Detail;
        refresh(false);
      }
      break;
    case quotesui::Favorite:
      if (view == View::Detail) favorite();
      break;
    case quotesui::AiExplain:
      if (view == View::Detail) startAiExplain();
      break;
    case quotesui::Page:
      turn(value);
      break;
    case quotesui::TextPage:
      turnText(value);
      return;
    case quotesui::AiExplainPage:
      if (view == View::Detail) turnInline(value);
      return;
    case quotesui::QuotePage:
      turnQuote(value);
      return;
    case quotesui::TextSettings: {
      if (view != View::List && view != View::Detail) return;
      settingsFontFamily = SETTINGS.quoteTextFamily;
      std::memcpy(settingsSdFont, SETTINGS.quoteSdFontFamily, sizeof(settingsSdFont));
      sdFontSystem.refreshIfDirty();
      if (settingsSdFont[0] && !sdFontSystem.registry().findFamily(settingsSdFont)) settingsSdFont[0] = 0;
      textSettings.pointSize =
          snapToNearestPointSize(quotePointSizes(settingsFontFamily, settingsSdFont), SETTINGS.quoteTextPointSize);
      textSettings.alignment = SETTINGS.quoteTextAlignment;
      textSettings.saveFailed = false;
      textSettingsOrigin = view;
      view = View::TextSettings;
      navigation.clear();
      break;
    }
    case quotesui::PickFont:
      if (view == View::TextSettings) pickFont();
      break;
    case quotesui::PickSize:
      if (view == View::TextSettings) pickSize();
      break;
    case quotesui::SetAlignment:
      if (view != View::TextSettings || value < 0 || value >= pagedtext::kAlignmentCount ||
          value == textSettings.alignment)
        return;
      textSettings.alignment = uint8_t(value);
      break;
    case quotesui::SaveTextSettings:
      if (view != View::TextSettings) return;
      saveTextSettings();
      return;
    case quotesui::Options: {
      if (view != View::Detail) return;
      constexpr StrId actions[] = {StrId::STR_RT_DELETE_QUOTE, StrId::STR_CANCEL};
      options.show(StrId::STR_RT_OPTIONS, actions, 2, 1, [this](int selected) {
        if (selected == 0) view = View::Confirm;
      });
      navigation.clear();
      break;
    }
    case quotesui::ConfirmRemove: {
      if (view != View::Confirm || !visibleCount || !stateWritable) return;
      auto& flags = entries[visible[selection]].flags;
      const auto before = flags;
      flags |= quotes::kHidden;
      if (!quotes::saveFlags(entries, count)) {
        flags = before;
        fail();
        return;
      }
      view = View::List;
      refresh();
      break;
    }
    case quotesui::Cancel:
      if (view == View::Confirm) {
        view = View::Detail;
        refresh();
      } else
        back();
      break;
    case quotesui::Back:
      back();
      return;
  }
  interactionsReady = false;
  requestUpdate();
}
void QuotesActivity::loop() {
  // AI explain: expire transient messages and run one network turn without a
  // render lock so the render task can paint and its watchdog is fed.
  if (aiPhase != AiPhase::Idle) {
    expireAiMessage();
    if (aiPhase == AiPhase::Requested) {
      aiPhase = AiPhase::Requesting;
      requestUpdate();
      return;
    }
    if (aiPhase == AiPhase::Requesting) {
      performAiExplain();
      return;
    }
  }
  if (view != View::TextSettings && !options.isActive() && !navigation.capture(mappedInput, millis()))
    LOG_ERR("QUOTES", "Navigation queue full");
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;
  if (options.isActive()) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      options.dismiss();
      interactionsReady = false;
      requestUpdate();
    } else {
      int x, y;
      const bool touchDown = mappedInput.wasScreenTouchDown(x, y);
      options.handleInput(mappedInput, [this, touchDown] {
        // Keep the panel idle between touch-down and release so the render lock can route the tap.
        if (touchDown && options.isActive()) return;
        interactionsReady = false;
        requestUpdate();
      });
    }
    return;
  }
  if (view == View::TextSettings && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (interactionsReady && surfaceRevealed()) back();
    return;
  }
  if ((view == View::Detail || view == View::TextSettings) && (!interactionsReady || !surfaceRevealed())) return;
  sectionnav::Input::Event command;
  bool navigated = false;
  while (navigation.pop(command, view == View::Detail ? 1 : 32767)) {
    if (command.kind == sectionnav::Input::Kind::Back) {
      navigation.clear();
      back();
      return;
    }
    if (scanning || failed || (view != View::List && view != View::Detail)) continue;
    if (command.kind == sectionnav::Input::Kind::Section) {
      if (view == View::Detail) {
        turnQuote(command.amount);
        return;
      }
      if (selectedBook) {
        if (command.amount % 2) route(quotesui::BookTab, !bookFavoritesOnly);
      } else {
        route(quotesui::Tab, (tab + command.amount % 3 + 3) % 3);
      }
      navigated = true;
    } else if (command.kind == sectionnav::Input::Kind::Step) {
      turn(command.amount);
      if (view == View::Detail) return;
      navigated = true;
    }
  }
  if (navigated) return;
  if (scanning) {
    for (int budget = 0; budget < 4096; ++budget) {
      if (scanAt == scanBytes) {
        if (scanOffset >= scanLength) break;
        const int n = source.read(scanBuffer, std::min(sizeof(scanBuffer), size_t(scanLength - scanOffset)));
        if (n <= 0) {
          scanning = false;
          fail();
          return;
        }
        scanBytes = unsigned(n);
        scanAt = 0;
      }
      const auto c = scanBuffer[scanAt++];
      ++scanOffset;
      scanHash = quotes::hashByte(scanHash, c);
      // v18: hash only the sentence body (after the two timestamped header
      // lines) for dedup; the header's "Added on" time differs per save.
      if (scanHeaderLines >= 2) scanBodyHash = quotes::hashByte(scanBodyHash, c);
      if (scanHeaderLines < 2 && scanHeaderBytes < sizeof(record) - 1) {
        record[scanHeaderBytes++] = char(c);
        if (c == '\n') ++scanHeaderLines;
      }
      if (scanLine.consume(char(c))) recordQuote();
    }
    if (scanOffset >= scanLength) {
      if (scanLine.consume('\n')) recordQuote();
      scanning = false;
      stateWritable = quotes::loadFlags(entries, count) != quotes::Load::Error;
      refresh();
      if (!stateWritable) fail();
    }
    return;
  }
  const int capacity = listCapacity(toybox::makeTarget(renderer).deviceContext());
  if (view == View::List && cachedCapacity != capacity) {
    if (cachedCapacity > 0) listPage = listPage * cachedCapacity / capacity;
    refresh();
    return;
  }
  const auto swipe = mappedInput.wasSwipe();
  const bool prev = mappedInput.wasReleased(MappedInputManager::Button::Up) ||
                    mappedInput.wasReleased(MappedInputManager::Button::Left) ||
                    swipe == MappedInputManager::SwipeDir::Right;
  const bool next = mappedInput.wasReleased(MappedInputManager::Button::Down) ||
                    mappedInput.wasReleased(MappedInputManager::Button::Right) ||
                    swipe == MappedInputManager::SwipeDir::Left;
  if ((view == View::List || view == View::Detail) && (prev || next)) {
    turn(next ? 1 : -1);
    return;
  }
  int x, y;
  if (!interactionsReady || !surfaceRevealed() || !sidebuttons::poll(interactions, mappedInput, x, y)) return;
  fui::InputSnapshot input{};
  input.touchReleased = true;
  input.touchX = x;
  input.touchY = y;
  const auto action = sidebuttons::route(interactions, input, mappedInput, *this);
  route(action.action, action.value);
}
void QuotesActivity::render(RenderLock&&) {
  renderer.clearScreen();
  auto target = toybox::makeTarget(renderer);
  pixelui::bindFonts(target, renderer);
  static_assert(readingui::kReadingFont < fui::GfxRendererTarget::FONT_SLOTS);
  if (view == View::AiExplain && !failed) {
    // AI answers carry Chinese text. NOTOSANS_* IDs are not registered in
    // CrossNext's font map (only Noto Serif is bundled at startup), so bind the
    // same SD-backed face the quote detail view already verified instead.
    if (!quoteFontId) updateQuoteFont();
    if (quoteFontId) {
      renderer.ensureSdCardFontReady(quoteFontId, aiText, 0x01);
      target.setFont(readingui::kReadingFont, quoteFontId);
    }
  } else if (view == View::Detail && visibleCount && !failed) {
    if (!quoteFontId) updateQuoteFont();
    if (!quoteGlyphsReady) {
      renderer.ensureSdCardFontReady(quoteFontId, quote.body, 0x01);
      // The inline AI answer carries Chinese text: prime the chosen face for
      // those glyphs too (missing glyphs fall back to the built-in CJK face).
      if (hasInlineExplain) renderer.ensureSdCardFontReady(quoteFontId, inlineExplain, 0x01);
      quoteGlyphsReady = true;
    }
    target.setFont(readingui::kReadingFont, quoteFontId);
  }
  const int capacity = listCapacity(target.deviceContext());
  if (!scanning && view == View::List && cachedCapacity != capacity) {
    if (cachedCapacity > 0) listPage = listPage * cachedCapacity / capacity;
    refresh(false, false);
  }
  const fui::InputSnapshot noInput{};
  interactionsReady = false;
  toybox::Frame frame(target, target.deviceContext(), noInput, interactions, nullptr, toybox::headerStatus(renderer));
  toybox::Screen s(frame);
  if (scanning)
    quotesui::message(s, tr(STR_READING_LOADING));
  else if (view == View::Notice || failed)
    quotesui::message(s, tr(STR_RT_QUOTE_ERROR));
  else if (view == View::Confirm)
    quotesui::message(s, tr(STR_RT_DELETE_CONFIRM), true);
  else if (view == View::TextSettings) {
    textSettings.font = fontLabel(settingsFontFamily, settingsSdFont);
    quotesui::textSettings(s, textSettings);
  } else if (view == View::Detail && visibleCount) {
    quotesui::DetailModel m;
    m.title = quote.title;
    m.author = quote.author;
    m.body = quote.body;
    m.saved = quote.date;
    m.dateFormat = savedDateFormat;
    m.page = quote.page;
    m.bodyPage = bodyPage;
    m.quoteIndex = selection;
    m.quoteCount = visibleCount;
    m.alignment = static_cast<pagedtext::Alignment>(SETTINGS.quoteTextAlignment);
    m.favorite = entries[visible[selection]].flags & quotes::kFavorite;
    m.aiEnabled = true;  // show the "AI" chip
    m.aiText = hasInlineExplain ? inlineExplain : "";
    m.aiPage = inlinePage;
    m.aiPages = &inlinePages;
    bodyPages = quotesui::detail(s, m, paragraph, &inlineWork);
    if (bodyPage >= bodyPages) {
      bodyPage = bodyPages - 1;
      requestUpdate();
    }
  } else if (view == View::AiExplain) {
    quotesui::DetailModel m;
    m.title = "AI";
    m.author = quote.title;
    m.body = aiText;
    m.dateFormat = savedDateFormat;
    m.bodyPage = bodyPage;
    m.quoteIndex = selection;
    m.quoteCount = visibleCount;
    m.alignment = pagedtext::Alignment::Left;
    m.aiEnabled = false;  // this IS the AI view
    bodyPages = quotesui::detail(s, m, aiWork);
    if (bodyPage >= bodyPages) {
      bodyPage = bodyPages - 1;
      requestUpdate();
    }
    if (aiMessage) {
      // transient status (e.g. request failed) is drawn as a text footer
      pixelui::text(s.target(), freeink::ui::makeRect(s.device().safeRect().x + 8, s.device().safeRect().bottom() - 28,
                                                      s.device().safeRect().width - 16, 24),
                    aiMessage, pixelui::kSmall, fui::Color::Black, fui::TextAlign::Center);
    }
  } else {
    quotesui::ListModel m;
    m.rows = rows;
    m.visible = rowCount;
    m.total = total;
    m.books = bookCount;
    m.favorites = favoriteCount;
    m.tab = tab;
    m.inBook = selectedBook != 0;
    m.oldest = oldFirst;
    m.bookFavoritesOnly = bookFavoritesOnly;
    m.page = listPage;
    m.pages = std::max(1, (visibleCount + capacity - 1) / capacity);
    m.title = bookTitle;
    m.author = bookAuthor;
    m.bookTotal = bookTotal;
    m.bookFavorites = bookFavorites;
    quotesui::list(s, m);
  }
  options.render(renderer);
  interactionsReady = !scanning && !options.isActive();
  toybox::reportOverflow(interactions, "Quotes", &renderer);
  renderer.displayBuffer();
}
uint32_t QuotesActivity::surfaceMeaning() const {
  return (uint32_t(view) << 28) ^ (uint32_t(options.isActive()) << 27) ^ (uint32_t(bookFavoritesOnly) << 26) ^
         (uint32_t(tab) << 24) ^ (uint32_t(oldFirst) << 23) ^ (uint32_t(bodyPage) << 16) ^ (uint32_t(listPage) << 12) ^
         uint32_t(selection) ^ (uint32_t(selectedBook) ^ uint32_t(selectedBook >> 32)) ^
         (uint32_t(inlinePage) * 0x9E3779B9u) ^ (uint32_t(hasInlineExplain) * 0x85EBCA6Bu);
}

// ---------------------------------------------------------------------------
// DeepSeek AI explain (NSReaderOS port) — whole-sentence explanation
// ---------------------------------------------------------------------------

void QuotesActivity::ensureAiSession() {
  if (!aiSession_) aiSession_ = makeUniqueNoThrow<freeink::SecureHttpClient>();
}

void QuotesActivity::expireAiMessage() {
  if (aiMessage && static_cast<long>(millis() - aiMessageUntil) >= 0) {
    aiMessage = nullptr;
    requestUpdate();
  }
}

void QuotesActivity::startAiExplain() {
  if (aiPhase != AiPhase::Idle || !visibleCount) return;
  const char* sentence = quote.body;
  if (!sentence || !*sentence) return;
  std::snprintf(aiSource, sizeof(aiSource), "%s", sentence);
  if (!AiCredentials::hasKey()) {
    aiMessage = tr(STR_AI_NO_KEY);
    aiMessageUntil = millis() + AI_MESSAGE_MS;
    requestUpdate();
    return;
  }
  // Cache is keyed by the whole sentence; a repeat is free and offline.
  std::string cachedText;
  if (AiExplainCache::get(sentence, cachedText) && !cachedText.empty()) {
    std::snprintf(aiText, sizeof(aiText), "%s", cachedText.c_str());
    aiWork = pagedtext::Work{};  // aiText pointer is stable; force page re-layout
    bodyPage = 0;
    view = View::AiExplain;
    requestUpdate();
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    ensureWifiThenAi();
    return;
  }
  aiPhase = AiPhase::Requested;
  requestUpdate();
}

void QuotesActivity::ensureWifiThenAi() {
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, /*autoConnect=*/true);
  if (!wifi) {
    aiMessage = tr(STR_AI_NO_WIFI);
    aiMessageUntil = millis() + AI_MESSAGE_MS;
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    const auto* wr = std::get_if<WifiResult>(&result.data);
    if (!result.isCancelled && wr && wr->connected)
      aiPhase = AiPhase::Requested;
    else {
      aiMessage = tr(STR_AI_NO_WIFI);
      aiMessageUntil = millis() + AI_MESSAGE_MS;
    }
    requestUpdate();
  });
}

void QuotesActivity::performAiExplain() {
  resetTaskWatchdogIfSubscribed();
  ensureAiSession();
  const unsigned long started = millis();
  const auto keepAlive = [started]() {
    resetTaskWatchdogIfSubscribed();
    return millis() - started >= AI_REQUEST_DEADLINE_MS;
  };
  const char* sentence = aiSource[0] ? aiSource : "";
  AiExplainClient::Result result = AiExplainClient::explainSentence(sentence, aiSession_.get(), keepAlive);
  resetTaskWatchdogIfSubscribed();
  aiPhase = AiPhase::Idle;
  aiSession_.reset();
  LOG_INF("AIC", "quote explain status=%s http=%d ms=%lu", AiExplainClient::Result::label(result.status),
          result.httpStatus, result.elapsedMs);

  if (result.status == AiExplainClient::Result::Status::Ok) {
    AiExplainCache::put(sentence, result.text);
    std::snprintf(aiText, sizeof(aiText), "%s", result.text.c_str());
    aiWork = pagedtext::Work{};  // content changed at a stable buffer address
    bodyPage = 0;
    view = View::AiExplain;
    requestUpdate();
    return;
  }
  if (result.status == AiExplainClient::Result::Status::NoWifi) {
    ensureWifiThenAi();
    return;
  }
  aiMessage = result.status == AiExplainClient::Result::Status::HttpError ? tr(STR_AI_HTTP_ERROR) : tr(STR_AI_FAILED);
  aiMessageUntil = millis() + AI_MESSAGE_MS;
  requestUpdate();
}
