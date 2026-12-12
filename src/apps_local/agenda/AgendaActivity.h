#pragma once

#include <I18n.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../activities/Activity.h"
#include "AgendaStore.h"
#include "components/themes/BaseTheme.h"  // Rect
#include "util/TickTickStore.h"

// Forward-declared: reused TLS session for the bidirectional task API.
namespace freeink {
class SecureHttpClient;
}

// TickTick / Dida365 agenda. The ICS side is read-only and backed by a
// user-supplied subscription URL; the Tasks tab uses the TickTick Open API so
// a task checked off on the device is written back. Both credentials live
// ONLY in local config files on the device, never in source, logs or the repo.
//
//   Today    : events whose local day == today
//   This week: events in the Monday..Sunday week containing today
//   All      : every cached event, oldest first
//   Tasks    : incomplete TickTick tasks, check twice to complete
//   Detail   : one event's full text (no tabs / bar)
//
// Networking lives in loop() with a Phase state machine so the render task can
// paint the busy state and the loop task can feed its watchdog; draws happen in
// render() under RenderLock.
class AgendaActivity final : public Activity {
 public:
  AgendaActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~AgendaActivity() override;

  static std::unique_ptr<Activity> create(GfxRenderer& r, MappedInputManager& i);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class View : uint8_t { Today, Week, All, Tasks, Detail };
  // v43: no LoadPending. Entry re-reads only the tiny URL/token files so the
  // labels stay correct; large caches and the network are touched only by an
  // explicit sync action, so startup cannot block on them.
  enum class Phase : uint8_t { Idle, FetchRequested, Fetching, FetchTasks, Completing };

  struct Row {
    std::string title;
    std::string subtitle;
    std::string date;
    int eventIndex = -1;  // index into `events`
  };

  void loadConfig();
  void rebuildRows();
  void rebuildTaskRows();
  void drawHeaderAndTabs();
  void drawTabs();
  void drawBottomBar();
  void drawEventList();
  void drawTaskList();
  void drawDetail();
  void drawMessage();

  int listTop() const;
  int visibleRows() const;
  int listFirstIndex() const;
  void clampScroll();
  void ensureCursorVisible();
  void drawCardRow(const Rect& r, const Row& row, bool selected);
  void drawActionButton(const Rect& r, const char* label, bool primary);

  void selectTab(View target);
  void openDetail(int index);
  void rememberCursor();
  void saveState();
  void loadState();
  void showMessage(const std::string& text);

  void refresh();
  void beginFetch();
  bool networkShouldAbort(unsigned long started) const;
  void setSubscription();

  // ---- bidirectional task API ----
  void refreshTasks();
  void setToken();
  void completeSelectedTask();
  freeink::SecureHttpClient* taskSession();
  bool hasToken = false;
  std::string taskToken;  // in-memory only, loaded from local SD config
  std::vector<TickTickStore::Task> tasks;
  int tasksSelected = 0, tasksScroll = 0;
  std::string pendingCompletePid, pendingCompleteId;
  std::unique_ptr<freeink::SecureHttpClient> taskSession_;

  View view = View::Today;
  Phase phase = Phase::Idle;
  unsigned long phaseStarted = 0;  // hard deadline for whatever network phase is active
  int selected = 0;
  int scrollTop = 0;
  int todaySelected = 0, todayScroll = 0;
  int weekSelected = 0, weekScroll = 0;
  int allSelected = 0, allScroll = 0;
  int armedIndex = -1;

  bool hasSubscription = false;
  bool suppressBackRelease = false;  // v20b: ignore the Back that committed the URL
  unsigned long suppressBackAt = 0;
  std::string subscriptionUrl;  // in-memory only, never logged or serialized to source
  uint32_t todayOrdinal = 0;

  std::vector<AgendaStore::Event> events;
  std::vector<Row> rows;

  int detailIndex = -1;
  std::vector<std::string> detailLines;
  int detailLine = 0;
  int detailPageLines = 1;

  Rect tabRects[4]{};
  Rect refreshButton{0, 0, 0, 0};
  Rect configButton{0, 0, 0, 0};
  Rect backButton{0, 0, 0, 0};
  Rect listBounds{0, 0, 0, 0};
  int rowHeight = 0;
  int rowGap = 0;

  std::string message;
  unsigned long messageUntil = 0;
};
