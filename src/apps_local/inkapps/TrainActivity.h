#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

namespace freeink {
class SecureHttpClient;
}

// Train board (火车来啦). Queries the public 12306 train-search endpoint by
// train number and date, parses the result list and shows each train's code,
// departure/arrival times, origin/destination and duration. Mirrors the
// search path of the InkApp 1383 package; no cookies are needed for this
// read-only keyword search.
class TrainActivity final : public Activity {
 public:
  TrainActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~TrainActivity() override;
  static std::unique_ptr<Activity> create(GfxRenderer& r, MappedInputManager& i) {
    return makeUniqueNoThrow<TrainActivity>(r, i);
  }
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct Row {
    std::string code;
    std::string depart;
    std::string arrive;
    std::string from;
    std::string to;
    std::string duration;
  };
  enum class Phase : uint8_t { Idle, Requested, Fetching };

  std::string trainCode_;
  std::string date_;  // YYYYMMDD
  std::vector<Row> rows_;
  Phase phase_ = Phase::Idle;
  bool resumeAfterWifi_ = false;
  int selected_ = 0;   // 0 = Query, 1 = Train no, 2 = Date
  int scroll_ = 0;
  const char* message_ = nullptr;
  unsigned long messageUntil_ = 0;
  std::unique_ptr<freeink::SecureHttpClient> session_;

  void loadConfig();
  void saveConfig() const;
  void showMessage(const char* msg);
  bool wifiConnected() const;
  void ensureWifiThenQuery();
  void query();
  void promptTrain();
  void promptDate();
  void buildDate(char* out, size_t n) const;
  freeink::SecureHttpClient* httpClient();
  bool networkShouldAbort(unsigned long started) const;
  int visibleRows() const;
};
