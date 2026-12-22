#include "AudioActivity.h"

#include <ArduinoJson.h>
#include <SecureHttpClient.h>
#include <WiFi.h>
#include <expat.h>

#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "Memory.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "util/PluginHttp.h"
#include "util/TaskWatchdog.h"

#include "../Shelf.h"
#include "../inkapps/InkAppUi.h"

namespace {

constexpr const char* kSourcesPath = "/inkapps_audio_podcasts.json";
constexpr const char* kCachePath = "/inkapps_audio_episodes.json";
constexpr size_t kMaxResponse = 256 * 1024;
constexpr size_t kMaxEpisodes = 60;
constexpr unsigned long kNetworkTimeoutMs = 45000;
constexpr unsigned long kMessageMs = 3600;

const char* kDefaultSourcesJson =
    "{\"sources\":["
    "{\"name\":\" Forbes Economics\",\"url\":\"https://www.forbes.com/economics/feed/\"},"
    "{\"name\":\"VOA Learning\",\"url\":\"https://learningenglish.voanews.com/api/zqp_omeiv\"}"
    "]}";

// File extensions we show in the Music view.
bool isAudioFile(const std::string& name) {
  static const char* kExt[] = {".mp3", ".m4a", ".aac", ".flac", ".wav", ".ogg", ".opus", ".wma"};
  std::string lower = name;
  for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  for (const char* ext : kExt) {
    if (lower.size() >= std::strlen(ext) && lower.compare(lower.size() - std::strlen(ext), std::strlen(ext), ext) == 0)
      return true;
  }
  return false;
}

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string xmlDecode(const std::string& in) {
  std::string out;
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] != '&') { out += in[i]; continue; }
    size_t semi = in.find(';', i);
    if (semi == std::string::npos || semi - i > 12) { out += in[i]; continue; }
    const std::string e = in.substr(i + 1, semi - i - 1);
    if (e == "amp") out += '&';
    else if (e == "lt") out += '<';
    else if (e == "gt") out += '>';
    else if (e == "quot") out += '"';
    else if (e == "apos") out += '\'';
    else if (!e.empty() && e[0] == '#') {
      int base = 10;
      const char* p = e.c_str() + 1;
      if (p[0] == 'x' || p[0] == 'X') { base = 16; ++p; }
      const long cp = std::strtol(p, nullptr, base);
      if (cp > 0 && cp < 0x110000) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) {
          out += static_cast<char>(0xC0 | (cp >> 6));
          out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
          out += static_cast<char>(0xE0 | (cp >> 12));
          out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
          out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
          out += static_cast<char>(0xF0 | (cp >> 18));
          out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
          out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
          out += static_cast<char>(0x80 | (cp & 0x3F));
        }
      }
    } else { out += in[i]; continue; }
    i = semi;
  }
  return out;
}

const char* localName(const XML_Char* name) {
  const char* colon = std::strrchr(name, ':');
  return colon ? colon + 1 : name;
}

struct FeedSink {
  std::vector<AudioActivity::Episode>* episodes = nullptr;
  std::string itemName = "item";
  int depth = 0;
  int itemDepth = 0;
  bool inItem = false;
  std::string curTitle, curEnclosure, curSummary, capture;
};

void startElem(void* ud, const XML_Char* name, const XML_Char** atts) {
  auto* s = static_cast<FeedSink*>(ud);
  const char* ln = localName(name);
  if (!s->inItem && std::strcmp(ln, s->itemName.c_str()) == 0) {
    s->inItem = true;
    s->itemDepth = s->depth;
    s->curTitle.clear(); s->curEnclosure.clear(); s->curSummary.clear();
  }
  if (s->inItem) {
    if (std::strcmp(ln, "title") == 0) s->capture = "title";
    else if (std::strcmp(ln, "description") == 0 || std::strcmp(ln, "summary") == 0 ||
             std::strcmp(ln, "content") == 0) s->capture = "summary";
    if (std::strcmp(ln, "enclosure") == 0) {
      for (int i = 0; atts[i]; i += 2) {
        if (std::strcmp(atts[i], "url") == 0) s->curEnclosure = atts[i + 1];
      }
    }
    // Atom: <link href="..." rel="enclosure">
    if (std::strcmp(ln, "link") == 0) {
      bool isEnclosure = false;
      for (int i = 0; atts[i]; i += 2) {
        if (std::strcmp(atts[i], "rel") == 0 && std::strcmp(atts[i + 1], "enclosure") == 0) isEnclosure = true;
        if (std::strcmp(atts[i], "href") == 0 && isEnclosure) s->curEnclosure = atts[i + 1];
      }
    }
  }
  ++s->depth;
}

void textElem(void* ud, const XML_Char* text, int len) {
  auto* s = static_cast<FeedSink*>(ud);
  if (s->inItem && !s->capture.empty()) {
    const std::string chunk(text, static_cast<size_t>(len));
    if (s->capture == "title") s->curTitle += chunk;
    else if (s->capture == "summary") s->curSummary += chunk;
  }
}

void endElem(void* ud, const XML_Char* name) {
  auto* s = static_cast<FeedSink*>(ud);
  const char* ln = localName(name);
  --s->depth;
  if (s->inItem && !s->capture.empty() && std::strcmp(ln, s->capture.c_str()) == 0) s->capture.clear();
  if (s->inItem && s->depth == s->itemDepth && std::strcmp(ln, s->itemName.c_str()) == 0) {
    AudioActivity::Episode e;
    e.title = xmlDecode(trim(s->curTitle));
    e.enclosure = trim(s->curEnclosure);
    std::string summary = xmlDecode(trim(s->curSummary));
    std::string clean;
    bool inTag = false;
    for (size_t i = 0; i < summary.size(); ++i) {
      if (summary[i] == '<') { inTag = true; continue; }
      if (summary[i] == '>') { inTag = false; continue; }
      if (!inTag) clean += summary[i];
    }
    e.summary = trim(clean);
    if (!e.title.empty()) s->episodes->push_back(e);
    s->inItem = false;
  }
}

bool parseFeed(const std::string& body, std::vector<AudioActivity::Episode>& out) {
  XML_Parser parser = XML_ParserCreate(nullptr);
  if (!parser) return false;
  FeedSink sink;
  sink.episodes = &out;
  XML_SetUserData(parser, &sink);
  XML_SetElementHandler(parser, startElem, endElem);
  XML_SetCharacterDataHandler(parser, textElem);
  XML_Parse(parser, body.data(), static_cast<int>(body.size()), 1);
  if (out.empty()) {
    XML_ParserFree(parser);
    parser = XML_ParserCreate(nullptr);
    if (!parser) return false;
    sink = FeedSink();
    sink.episodes = &out;
    sink.itemName = "entry";
    XML_SetUserData(parser, &sink);
    XML_SetElementHandler(parser, startElem, endElem);
    XML_SetCharacterDataHandler(parser, textElem);
    XML_Parse(parser, body.data(), static_cast<int>(body.size()), 1);
  }
  XML_ParserFree(parser);
  return !out.empty();
}

}  // namespace

AudioActivity::AudioActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Audio", renderer, mappedInput) {}

AudioActivity::~AudioActivity() = default;

freeink::SecureHttpClient* AudioActivity::httpClient() {
  if (!session_) session_ = makeUniqueNoThrow<freeink::SecureHttpClient>();
  return session_.get();
}

bool AudioActivity::networkShouldAbort(unsigned long started) const {
  resetTaskWatchdogIfSubscribed();
  return millis() - started >= kNetworkTimeoutMs;
}

void AudioActivity::loadSources() {
  sources_.clear();
  std::string json;
  if (!Storage.readFileToString("AUDIO", kSourcesPath, 16 * 1024, json)) json = kDefaultSourcesJson;
  JsonDocument doc;
  if (deserializeJson(doc, json.c_str())) json = kDefaultSourcesJson;
  JsonArray arr = doc["sources"].as<JsonArray>();
  if (arr.isNull()) {
    deserializeJson(doc, kDefaultSourcesJson);
    arr = doc["sources"].as<JsonArray>();
  }
  for (JsonVariant v : arr) {
    JsonObject o = v.as<JsonObject>();
    const char* name = o["name"] | "";
    const char* url = o["url"] | "";
    if (name[0] && url[0]) sources_.push_back({name, url});
  }
  sourceIndex_ = std::max(0, std::min(sourceIndex_, static_cast<int>(sources_.size()) - 1));
}

void AudioActivity::saveSources() const {
  JsonDocument doc;
  JsonArray arr = doc["sources"].to<JsonArray>();
  for (const auto& s : sources_) {
    JsonObject o = arr.add<JsonObject>();
    o["name"] = s.name;
    o["url"] = s.url;
  }
  String out;
  serializeJson(doc, out);
  Storage.writeFile(kSourcesPath, out);
}

void AudioActivity::cacheEpisodes() const {
  JsonDocument doc;
  doc["source"] = sourceIndex_;
  JsonArray arr = doc["episodes"].to<JsonArray>();
  for (const auto& e : episodes_) {
    JsonObject o = arr.add<JsonObject>();
    o["title"] = e.title;
    o["enclosure"] = e.enclosure;
    o["summary"] = e.summary;
  }
  String out;
  serializeJson(doc, out);
  Storage.writeFile(kCachePath, out);
}

void AudioActivity::loadCachedEpisodes() {
  episodes_.clear();
  std::string json;
  if (!Storage.readFileToString("AUDIO", kCachePath, 64 * 1024, json)) return;
  JsonDocument doc;
  if (deserializeJson(doc, json.c_str())) return;
  sourceIndex_ = doc["source"] | 0;
  JsonArray arr = doc["episodes"].as<JsonArray>();
  if (arr.isNull()) return;
  for (JsonVariant v : arr) {
    JsonObject o = v.as<JsonObject>();
    Episode e;
    e.title = o["title"] | "";
    e.enclosure = o["enclosure"] | "";
    e.summary = o["summary"] | "";
    if (!e.title.empty()) episodes_.push_back(e);
  }
}

void AudioActivity::scanMusic() {
  musicFiles_.clear();
  for (const char* dir : {"/music", "/audiobooks"}) {
    auto files = Storage.listFiles(dir, 400);
    for (const auto& f : files) {
      const std::string name(f.c_str());
      if (!isAudioFile(name)) continue;
      musicFiles_.push_back(std::string(dir) + "/" + name);
      if (musicFiles_.size() >= kMaxEpisodes) break;
    }
    if (musicFiles_.size() >= kMaxEpisodes) break;
  }
}

void AudioActivity::showMessage(const char* msg) {
  message_ = msg;
  messageUntil_ = millis() + kMessageMs;
}

bool AudioActivity::wifiConnected() const {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

void AudioActivity::ensureWifiThenFetch() {
  if (wifiConnected()) { phase_ = Phase::Requested; requestUpdate(); return; }
  showMessage("请先连接 Wi-Fi");
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, true);
  if (!wifi) return;
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    const auto* wifiResult = std::get_if<WifiResult>(&result.data);
    resumeAfterWifi_ = !result.isCancelled && wifiResult && wifiResult->connected;
  });
}

void AudioActivity::promptAddSource() {
  startActivityForResultWith<KeyboardEntryActivity>(
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        const auto* entry = std::get_if<KeyboardResult>(&result.data);
        if (!entry) return;
        const std::string url = trim(entry->text);
        if (url.find("http://") != 0 && url.find("https://") != 0) { showMessage("网址需以 http(s):// 开头"); return; }
        if (sources_.size() >= 20) { showMessage("订阅已满"); return; }
        sources_.push_back({"自定义播客", url});
        saveSources();
        sourceIndex_ = static_cast<int>(sources_.size()) - 1;
        episodes_.clear();
        showMessage("已添加播客订阅");
      },
      "输入播客 RSS 网址", "", 256);
}

void AudioActivity::switchSource(int delta) {
  const int n = static_cast<int>(sources_.size());
  if (n <= 0) return;
  sourceIndex_ = (sourceIndex_ + delta + n) % n;
  episodes_.clear();
  loadCachedEpisodes();
  scroll_ = 0;
  detail_ = false;
  showMessage("已切换播客");
  requestUpdate();
}

void AudioActivity::switchView(View v) {
  if (view_ == v) return;
  { RenderLock lock(*this); view_ = v; detail_ = false; scroll_ = 0; requestUpdate(); }
}

void AudioActivity::fetch() {
  if (sources_.empty()) { showMessage("没有订阅"); return; }
  auto* client = httpClient();
  if (!client) { showMessage("内存不足"); return; }
  const Source& src = sources_[sourceIndex_];
  String body;
  const unsigned long started = millis();
  const auto keepAlive = [this, started]() { return networkShouldAbort(started); };
  const int status = pluginhttp::request(client, src.url, "GET", "", {}, body, kMaxResponse, nullptr, keepAlive);
  resetTaskWatchdogIfSubscribed();
  LOG_INF("AUDIO", "fetch %s status=%d bytes=%u", src.name.c_str(), status, static_cast<unsigned>(body.length()));
  if (status != 200) { showMessage("抓取失败，显示缓存"); return; }
  std::vector<Episode> parsed;
  if (!parseFeed(body.c_str() ? std::string(body.c_str()) : std::string(), parsed) || parsed.empty()) {
    showMessage("解析失败或没有节目");
    return;
  }
  episodes_ = parsed;
  scroll_ = 0;
  cacheEpisodes();
  showMessage("已更新");
  requestUpdate();
}

void AudioActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  loadSources();
  loadCachedEpisodes();
  scanMusic();
  selected_ = 0;
  scroll_ = 0;
  view_ = View::Music;
  detail_ = false;
  message_ = nullptr;
  messageUntil_ = 0;
  resumeAfterWifi_ = false;
  phase_ = Phase::Idle;
  requestUpdate();
}

int AudioActivity::visibleRows() const {
  const size_t total = (view_ == View::Music) ? musicFiles_.size() : episodes_.size();
  return std::max(0, std::min(5, static_cast<int>(total) - scroll_));
}

void AudioActivity::loop() {
  if (resumeAfterWifi_) {
    resumeAfterWifi_ = false;
    if (wifiConnected()) { phase_ = Phase::Requested; requestUpdate(); }
  }
  if (phase_ == Phase::Requested) { phase_ = Phase::Fetching; requestUpdate(); return; }
  if (phase_ == Phase::Fetching) { fetch(); phase_ = Phase::Idle; requestUpdate(); return; }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    RenderLock lock(*this);
    if (detail_) { detail_ = false; requestUpdate(); return; }
    shelf::leave(renderer, mappedInput);
    return;
  }

  const inkui::Layout layout = inkui::layoutFor(renderer, 4);
  int tx, ty;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const int touched = inkui::buttonFromPoint(layout, tx, ty);
    if (touched >= 0) {
      { RenderLock lock(*this); selected_ = touched; }
      if (view_ == View::Music) {
        if (touched == 0) switchView(View::Podcast);
        else if (touched == 1) { RenderLock lock(*this); scanMusic(); requestUpdate(); }
        else if (touched == 2) { RenderLock lock(*this); if (scroll_ > 0) --scroll_; requestUpdate(); }
        else { RenderLock lock(*this); if (scroll_ + 5 < (int)musicFiles_.size()) ++scroll_; requestUpdate(); }
      } else {
        if (touched == 0) switchView(View::Music);
        else if (touched == 1) ensureWifiThenFetch();
        else if (touched == 2) switchSource(-1);
        else switchSource(1);
      }
      return;
    }
    if (!detail_ && ty >= layout.card.y && ty < layout.card.y + layout.card.height) {
      const size_t total = (view_ == View::Music) ? musicFiles_.size() : episodes_.size();
      const int rowH = layout.card.height / 5;
      const int row = (ty - layout.card.y) / rowH;
      const int idx = scroll_ + row;
      if (row >= 0 && row < 5 && idx < static_cast<int>(total)) {
        { RenderLock lock(*this); selected_ = row; detail_ = true; requestUpdate(); }
      }
      return;
    }
  }

  if (detail_) return;
  int next = selected_;
  if (mappedInput.wasReleased(MappedInputManager::Button::ScreenLeft)) next = 0;
  else if (mappedInput.wasReleased(MappedInputManager::Button::ScreenRight)) next = 1;
  else if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    const size_t total = (view_ == View::Music) ? musicFiles_.size() : episodes_.size();
    if (scroll_ + 5 < static_cast<int>(total)) { RenderLock lock(*this); ++scroll_; requestUpdate(); }
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    if (scroll_ > 0) { RenderLock lock(*this); --scroll_; requestUpdate(); }
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (view_ == View::Music) switchView(View::Podcast);
    else ensureWifiThenFetch();
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::NavNext)) { promptAddSource(); return; }
  if (next != selected_) { RenderLock lock(*this); selected_ = next; requestUpdate(); }
}

void AudioActivity::render(RenderLock&&) {
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();
  const inkui::Layout layout = inkui::layoutFor(renderer, 4);
  const int big = UI_12_FONT_ID;
  const int small = UI_10_FONT_ID;
  const int smallLine = renderer.getLineHeight(small);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int radius = std::min(metrics.popupCornerRadius, 12);
  const Rect& card = layout.card;
  const int pad = 12;

  if (view_ == View::Music) {
    GUI.drawHeader(renderer, layout.header, "AUDIO · 音乐");
    renderer.drawRoundedRect(card.x, card.y, card.width, card.height, 1, radius, true);
    if (detail_ && selected_ < (int)musicFiles_.size()) {
      inkui::drawWrapped(renderer, small, card.x + pad, card.y + 10, card.width - 2 * pad,
                         musicFiles_[selected_].c_str(), 3, smallLine + 4, true);
      int y = card.y + 10 + 3 * (smallLine + 4) + 8;
      renderer.fillRect(card.x + pad, y, card.width - 2 * pad, 1, true);
      y += 10;
      inkui::drawWrapped(renderer, small, card.x + pad, y, card.width - 2 * pad,
                         "本机无音频输出，无法播放。文件可从电脑拷贝至 SD 卡 /music 目录，"
                         "或用支持音频的设备读取。",
                         std::max(1, (card.y + card.height - y - 8) / smallLine), smallLine, true);
    } else if (musicFiles_.empty()) {
      inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, card.y + card.height / 2 - smallLine,
                                card.width - 2 * pad, "/music 中没有音频文件\n放入 mp3/m4a/flac/wav 后点“刷新”");
    } else {
      const int rowH = card.height / 5;
      const int n = visibleRows();
      for (int i = 0; i < n; ++i) {
        const std::string& f = musicFiles_[scroll_ + i];
        const size_t slash = f.find_last_of('/');
        const char* name = slash == std::string::npos ? f.c_str() : f.c_str() + slash + 1;
        const int ry = card.y + i * rowH;
        if (i > 0) renderer.fillRect(card.x + pad, ry, card.width - 2 * pad, 1, true);
        inkui::drawFittedText(renderer, small, card.x + pad, ry + 6, card.width - 2 * pad, name);
      }
    }
    if (message_ && millis() < messageUntil_)
      inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, card.y + card.height - smallLine - 2,
                                card.width - 16, message_);
    inkui::drawButton(renderer, layout.buttons[0], "播客", false, radius);
    inkui::drawButton(renderer, layout.buttons[1], "刷新", selected_ == 1, radius);
    inkui::drawButton(renderer, layout.buttons[2], "上页", false, radius);
    inkui::drawButton(renderer, layout.buttons[3], "下页", selected_ == 3, radius);
    const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), "播客", "", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  // Podcast view
  char head[96];
  std::snprintf(head, sizeof(head), "AUDIO · 播客 · %s", sources_.empty() ? "" : sources_[sourceIndex_].name.c_str());
  GUI.drawHeader(renderer, layout.header, head);
  renderer.drawRoundedRect(card.x, card.y, card.width, card.height, 1, radius, true);
  if (detail_ && selected_ < (int)episodes_.size()) {
    const Episode& e = episodes_[selected_];
    inkui::drawWrapped(renderer, big, card.x + pad, card.y + 8, card.width - 2 * pad, e.title.c_str(), 3,
                       renderer.getLineHeight(big) + 4, true);
    int y = card.y + 8 + 3 * (renderer.getLineHeight(big) + 4) + 6;
    renderer.fillRect(card.x + pad, y, card.width - 2 * pad, 1, true);
    y += 8;
    inkui::drawWrapped(renderer, small, card.x + pad, y, card.width - 2 * pad,
                       e.summary.empty() ? "（无节目简介）" : e.summary.c_str(),
                       std::max(1, (card.y + card.height - y - 8) / smallLine), smallLine, true);
  } else if (phase_ != Phase::Idle) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, card.y + card.height / 2,
                              card.width - 2 * pad, "正在抓取节目…");
  } else if (episodes_.empty()) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, card.y + card.height / 2 - smallLine,
                              card.width - 2 * pad, "点“抓取”获取节目\nNav 键添加播客 RSS 网址");
  } else {
    const int rowH = card.height / 5;
    const int n = visibleRows();
    for (int i = 0; i < n; ++i) {
      const Episode& e = episodes_[scroll_ + i];
      const int ry = card.y + i * rowH;
      if (i > 0) renderer.fillRect(card.x + pad, ry, card.width - 2 * pad, 1, true);
      inkui::drawFittedText(renderer, small, card.x + pad, ry + 6, card.width - 2 * pad, e.title.c_str());
    }
  }
  if (message_ && millis() < messageUntil_)
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, card.y + card.height - smallLine - 2,
                              card.width - 16, message_);
  inkui::drawButton(renderer, layout.buttons[0], "音乐", false, radius);
  inkui::drawButton(renderer, layout.buttons[1], "抓取", selected_ == 1, radius);
  inkui::drawButton(renderer, layout.buttons[2], "上个", selected_ == 2, radius);
  inkui::drawButton(renderer, layout.buttons[3], "下个", selected_ == 3, radius);
  const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), "打开", "", "", "", "添加源");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
