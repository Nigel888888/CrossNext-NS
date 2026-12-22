#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

namespace freeink {
class SecureHttpClient;
}

// White RSS (白页RSS). Fetches RSS/Atom feeds from a small SD-cached source
// list, parses them with a bounded expat SAX parser, and shows an article list
// plus a text reader. No images. Mirrors the core of the InkApp 750 package.
class RssActivity final : public Activity {
 public:
  RssActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~RssActivity() override;
  static std::unique_ptr<Activity> create(GfxRenderer& r, MappedInputManager& i) {
    return makeUniqueNoThrow<RssActivity>(r, i);
  }
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

  struct Article {
    std::string title;
    std::string link;
    std::string summary;
  };

 private:
  struct Source {
    std::string name;
    std::string url;
  };
  enum class View : uint8_t { List, Reader };
  enum class Phase : uint8_t { Idle, Requested, Fetching };

  std::vector<Source> sources_;
  std::vector<Article> articles_;
  int sourceIndex_ = 0;
  int selected_ = 0;
  int scroll_ = 0;
  View view_ = View::List;
  Phase phase_ = Phase::Idle;
  bool resumeAfterWifi_ = false;
  const char* message_ = nullptr;
  unsigned long messageUntil_ = 0;
  std::unique_ptr<freeink::SecureHttpClient> session_;

  void loadSources();
  void saveSources() const;
  void cacheArticles() const;
  void loadCachedArticles();
  void showMessage(const char* msg);
  bool wifiConnected() const;
  void ensureWifiThenFetch();
  void fetch();
  void promptAddSource();
  void switchSource(int delta);
  freeink::SecureHttpClient* httpClient();
  bool networkShouldAbort(unsigned long started) const;
  int visibleRows() const;
};
