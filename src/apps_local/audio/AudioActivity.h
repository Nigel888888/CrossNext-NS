#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

namespace freeink {
class SecureHttpClient;
}

// Audio (音乐 / 播客) — one app that fuses two views:
//   * Music: browse audio files on the SD card (/music, /audiobooks).
//   * Podcasts: subscribe to RSS feeds, fetch episode lists, cache on SD.
//
// NOTE ON HARDWARE: the X4 Pro board has no audio output path (BoardConfig
// NO_AUDIO, CONFIG_BT_ENABLED=n) and this device is locked to card-flash OTA,
// so the CrossFade audio stack cannot be installed here. This app therefore
// manages and browses audio *content* but cannot render sound. The UI says so
// plainly rather than pretending to play.
class AudioActivity final : public Activity {
 public:
  AudioActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~AudioActivity() override;
  static std::unique_ptr<Activity> create(GfxRenderer& r, MappedInputManager& i) {
    return makeUniqueNoThrow<AudioActivity>(r, i);
  }
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

  struct Episode {
    std::string title;
    std::string enclosure;  // audio file URL from <enclosure url="...">
    std::string summary;
  };

 private:
  struct Source {
    std::string name;
    std::string url;
  };
  enum class View : uint8_t { Music, Podcast };
  enum class Phase : uint8_t { Idle, Requested, Fetching };

  std::vector<std::string> musicFiles_;
  std::vector<Source> sources_;
  std::vector<Episode> episodes_;
  int sourceIndex_ = 0;
  int selected_ = 0;
  int scroll_ = 0;
  View view_ = View::Music;
  bool detail_ = false;
  Phase phase_ = Phase::Idle;
  bool resumeAfterWifi_ = false;
  const char* message_ = nullptr;
  unsigned long messageUntil_ = 0;
  std::unique_ptr<freeink::SecureHttpClient> session_;

  void loadSources();
  void saveSources() const;
  void cacheEpisodes() const;
  void loadCachedEpisodes();
  void scanMusic();
  void showMessage(const char* msg);
  bool wifiConnected() const;
  void ensureWifiThenFetch();
  void fetch();
  void promptAddSource();
  void switchSource(int delta);
  void switchView(View v);
  freeink::SecureHttpClient* httpClient();
  bool networkShouldAbort(unsigned long started) const;
  int visibleRows() const;
};
