#pragma once
#include <HalStorage.h>

#include "../../CrossPointSettings.h"
#include "../../activities/Activity.h"
#include "../../components/OptionPopup.h"
#include "../ui/SectionNavigation.h"
#include "../ui/ToyboxScreen.h"
#include "ClippingsLine.h"
#include "QuotesCore.h"
#include "QuotesScreens.h"
namespace freeink {
class SecureHttpClient;
}

class QuotesActivity final : public Activity {
 public:
  // Defined out-of-line: holds a unique_ptr<SecureHttpClient> (incomplete here).
  QuotesActivity(GfxRenderer& r, MappedInputManager& i);
  ~QuotesActivity() override;
  static std::unique_ptr<Activity> create(GfxRenderer&, MappedInputManager&);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class View : uint8_t { List, Detail, Confirm, Notice, TextSettings, AiExplain };
  // --- DeepSeek AI explain (NSReaderOS port) ---
  void startAiExplain();
  void performAiExplain();
  void ensureWifiThenAi();
  void ensureAiSession();
  void expireAiMessage();
  enum class AiPhase : uint8_t { Idle, Requested, Requesting };
  AiPhase aiPhase = AiPhase::Idle;
  const char* aiMessage = nullptr;
  unsigned long aiMessageUntil = 0;
  std::unique_ptr<freeink::SecureHttpClient> aiSession_;
  char aiText[8192]{};
  char aiSource[2048]{};  // sentence captured at request start (stable cache key)
  pagedtext::Work aiWork;
  // Cached explanation shown inline beneath the sentence in the Detail view.
  // Loaded per-quote from AiExplainCache so re-visiting a sentence needs no tap.
  char inlineExplain[8192]{};
  pagedtext::Work inlineWork;
  bool hasInlineExplain = false;
  int inlinePage = 0, inlinePages = 1;
  void loadInlineExplain();
  // v19: all AI cache/request keys use the original sentence. Older clipping
  // bodies hold the AI answer with that sentence as the final line, so this
  // normalises both shapes to the same key.
  const char* quoteSourceSentence() const;
  void turnInline(int step);
  void recordQuote();
  bool readQuote(int);
  void clearSelected();
  void setManageMode(bool enabled);
  void rebuild();
  void refresh(bool rebuildIndex = true, bool repaint = true);
  void route(int, int);
  void back();
  void turn(int);
  void turnText(int);
  void turnQuote(int);
  void favorite();
  void saveTextSettings();
  void updateQuoteFont();
  void pickFont();
  void pickSize();
  void fail();
  int listCapacity(const freeink::ui::DeviceContext& device) const;
  quotes::Entry entries[quotes::kMax]{};
  uint16_t visible[quotes::kMax]{};
  uint16_t groups[quotes::kMax]{};
  bool selected[quotes::kMax]{};  // v20: multi-select slots used by manage mode
  bool manageMode = false;
  int count = 0, oldest = 0, visibleCount = 0, bookCount = 0, favoriteCount = 0, total = 0;
  int cachedCapacity = 0;
  int tab = 0, listPage = 0, selection = 0, bodyPage = 0, bodyPages = 1, rowCount = 0;
  uint64_t selectedBook = 0, scanHash = quotes::kHashStart;
  // v19: dedup now hashes only the final sentence line, so an old
  // "AI answer + source sentence" clipping and a clean sentence-only clipping
  // compare equal. Bounded window; duplicates arrive as adjacent clusters.
  static constexpr int kDedupWindow = 128;
  uint64_t seenBodies[kDedupWindow]{};
  int seenBodyCount = 0;
  // Rolling last-line buffer for the current clipping body; `scanKeyLine`
  // retains the previous line once a newline is seen (the separator owns the
  // final newline), so recordQuote() always keys on the sentence, not on
  // "==========" or the timestamped header.
  char scanTail[1024]{};
  uint16_t scanTailLen = 0;
  char scanKeyLine[1024]{};
  uint16_t scanKeyLen = 0;
  uint32_t nextStart = 0, scanOffset = 0, scanLength = 0;
  uint8_t scanBuffer[512]{};
  unsigned scanAt = 0, scanBytes = 0;
  uint16_t scanHeaderBytes = 0;
  uint8_t scanHeaderLines = 0;
  bool scanning = false, failed = false, oldFirst = false, stateWritable = true, bookFavoritesOnly = false;
  View view = View::List;
  View textSettingsOrigin = View::List;
  quotesui::TextSettingsModel textSettings;
  uint8_t settingsFontFamily = 0;
  char settingsSdFont[sizeof(CrossPointSettings::quoteSdFontFamily)]{};
  bool temporaryFont = false, quoteGlyphsReady = false;
  int quoteFontId = 0;
  quotes::ClippingsLine scanLine;
  HalFile source;
  char record[4096]{}, bookTitle[192]{}, bookAuthor[128]{};
  const char* savedDateFormat = nullptr;
  quotes::Quote quote;
  quotesui::Row rows[quotesui::kMaxRows]{};
  int bookTotal = 0, bookFavorites = 0;
  pagedtext::Work paragraph;
  toybox::Interactions interactions;
  OptionPopup options;
  bool interactionsReady = false;
  sectionnav::Input navigation;
  uint32_t surfaceMeaning() const override;
};
