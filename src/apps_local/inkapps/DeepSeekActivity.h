#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "activities/Activity.h"

namespace freeink {
class SecureHttpClient;
}

// DeepSeek account balance monitor. One read-only GET to
// https://api.deepseek.com/user/balance with the user's own API key
// (Authorization: Bearer). No inference request is ever made. The last
// successful snapshot is cached on SD for offline viewing.
//
// Network I/O runs in loop() with a Phase state machine so the render task can
// paint a busy state; no renderer access from loop(). Mirrors WeatherActivity.
class DeepSeekActivity final : public Activity {
 public:
  DeepSeekActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~DeepSeekActivity() override;  // out-of-line: complete SecureHttpClient type
  static std::unique_ptr<Activity> create(GfxRenderer& r, MappedInputManager& i) {
    return makeUniqueNoThrow<DeepSeekActivity>(r, i);
  }
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class Phase : uint8_t { Idle, Requested, Fetching };
  struct Snapshot {
    bool valid = false;
    bool available = true;
    char currency[8] = "CNY";
    double total = 0.0;
    double granted = 0.0;
    double topped = 0.0;
    char updated[24] = {};
  };

  std::string apiKey_;
  Snapshot snapshot_;
  Phase phase_ = Phase::Idle;
  bool resumeAfterWifi_ = false;
  int selected_ = 0;  // 0 = Refresh, 1 = Set API Key
  const char* message_ = nullptr;
  unsigned long messageUntil_ = 0;
  std::unique_ptr<freeink::SecureHttpClient> session_;

  void loadConfig();
  void saveKey(const std::string& key);
  void loadCache();
  void saveCache() const;
  void showMessage(const char* text);
  bool wifiConnected() const;
  void ensureWifiThenFetch();
  void fetchBalance();
  void promptKey();
  freeink::SecureHttpClient* httpClient();
  bool networkShouldAbort(unsigned long started) const;
};
