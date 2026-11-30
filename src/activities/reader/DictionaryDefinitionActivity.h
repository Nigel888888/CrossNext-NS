#pragma once

#include <Epub/Page.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "apps_local/words/DictionaryScreen.h"
#include "apps_local/words/VocabularyStorage.h"
#include "components/UiAppHost.h"
#include "util/ButtonNavigator.h"
#include "util/Dictionary.h"

namespace freeink {
class SecureHttpClient;
}

// Paged viewer for one dictionary definition. HTML definitions are laid out
// through the EPUB chapter parser into styled Pages; anything else (plain
// text, or HTML too damaged to parse) is word-wrapped once on entry and each
// page renders spans of the original string, so no per-line copies are held.
class DictionaryDefinitionActivity final : public Activity, protected UiAppHost {
 public:
  // Defined out-of-line in the .cpp: the class holds a unique_ptr<SecureHttpClient>,
  // so both ctor and dtor need the forward-declared type to be complete at their
  // point of instantiation (same pattern as PluginCatalogActivity).
  explicit DictionaryDefinitionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string headword,
                                        std::string definition, bool htmlDefinition = false,
                                        vocabulary::CaptureNotice captureNotice = {},
                                        std::string sentence = {}, bool aiResultCard = false,
                                        bool autoAiExplain = false);
  ~DictionaryDefinitionActivity() override;

  void enableLookup(Dictionary& dictionary, const std::string& query);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override {
    finish();
    return true;
  }
  bool handleReaderTextSettingsGesture() override { return handleHomeGesture(); }
  void offerVocabulary(std::unique_ptr<vocabulary::Context>, const char* dictionary, const char* language);
  void showOverPage(std::unique_ptr<Page>, int font, int x, int y, freeink::ui::Rect word);

 private:
  // --- DeepSeek AI explain (NSReaderOS port) ---
  void startAiExplain();
  void performAiExplain();
  void ensureWifiThenAi();
  void ensureAiSession();
  void expireAiMessage();
  void showAiResult(const std::string& text);
  void saveAsQuote();
  int bodyFontId() const;
  enum class AiPhase : uint8_t { Idle, Requested, Requesting };
  AiPhase aiPhase = AiPhase::Idle;
  const char* aiMessage = nullptr;
  unsigned long aiMessageUntil = 0;
  std::unique_ptr<freeink::SecureHttpClient> aiSession_;
  // One wrapped display line: a byte span of `definition`. Wrapping keeps
  // lines under the screen width, so uint16_t length is ample.
  struct Line {
    uint32_t start;
    uint16_t len;
  };

  // Usable body-text area between the header and the button hints.
  struct BodyArea {
    int x;
    int y;
    int width;
    int height;
  };

  BodyArea bodyArea() const;
  dictionaryui::Layout screenLayout() const;
  bool layoutHtmlPages();
  void wrapText();
  int measureSpan(int fontId, const char* text, size_t len) const;
  void drawBody(int fontId, int x, int startY) const;
  void turnPage(int delta);

  void prepareDefinition();
  std::string wordAt(int x, int y) const;
  void navigateDefinition();
  void goBack();
  void showLookupMessage(StrId message);

  static constexpr size_t MAX_LOOKUP_DEPTH = 16;
  static constexpr size_t MAX_QUERY_BYTES = 192;
  struct HistoryEntry {
    char query[MAX_QUERY_BYTES]{};
    int page = 0;
  };
  // Keep queries, not definition payloads or laid-out pages, while the parent owns the dictionary.
  std::array<HistoryEntry, MAX_LOOKUP_DEPTH> history;
  size_t historyDepth = 0;
  Dictionary* lookupDictionary = nullptr;
  char currentQuery[MAX_QUERY_BYTES]{};
  enum class Navigation : uint8_t { None, Lookup, Back };
  Navigation navigation = Navigation::None;
  std::string pendingWord;
  StrId lookupMessage = StrId::STR_DICT_NOT_FOUND;
  unsigned long lookupMessageAt = 0;
  bool lookupMessageVisible = false;

  std::string headword;
  // Not const: onEnter() normalizes embedded NULs (StarDict multi-type
  // separators) to newlines so C-string APIs see the whole text.
  std::string definition;
  std::unique_ptr<Page> readingPage;
  int readingFont = 0, readingX = 0, readingY = 0;
  GfxRenderer::Orientation readingOrientation{};
  freeink::ui::Rect selectedWord{};
  bool htmlDefinition;
  // Styled path: reader-identical Pages laid out from the HTML definition.
  // Empty means the plain-text span path below is active.
  std::vector<std::unique_ptr<Page>> pages;
  std::vector<Line> lines;
  int currentPage = 0;
  int totalPages = 1;
  int linesPerPage = 1;
  int definitionFontId = 0;
  ButtonNavigator buttonNavigator;
  vocabulary::CaptureNotice captureNotice;
  std::unique_ptr<vocabulary::Context> source;
  char dictionaryName[32]{}, sourceLanguage[32]{};
  bool savePending = false;
  unsigned long noticeAt = 0;
  bool noticeBrief = false, undoPending = false, undone = false;
  dictionaryui::Work chrome;
  static void noticeScreen(UiScreen&, void*);

  // Context sentence captured from the reader (used as the AI cache key and
  // prompt context). Set for AI result cards so they can save into Quotes.
  std::string sourceSentence;
  bool aiResultCard = false;
  bool autoAiExplain = false;  // selected sentence: explain it as soon as the card opens
  bool savedAsQuote = false;   // v18: one AI result card saves at most one quote
};
