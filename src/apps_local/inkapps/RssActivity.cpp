#include "RssActivity.h"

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
#include "InkAppUi.h"

namespace {

constexpr const char* kSourcesPath = "/inkapps_rss_sources.json";
constexpr const char* kCachePath = "/inkapps_rss_cache.json";
constexpr size_t kMaxResponse = 256 * 1024;
constexpr size_t kMaxArticles = 60;
constexpr unsigned long kNetworkTimeoutMs = 45000;
constexpr unsigned long kMessageMs = 3600;

const char* kDefaultSourcesJson =
    "{\"sources\":["
    "{\"name\":\"爱范儿\",\"url\":\"https://www.ifanr.com/feed\"},"
    "{\"name\":\"少数派\",\"url\":\"https://sspai.com/feed\"},"
    "{\"name\":\"中新网\",\"url\":\"https://www.chinanews.com.cn/rss/importnews.xml\"}"
    "]}";

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string xmlDecode(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '&') {
      const size_t semi = in.find(';', i);
      if (semi != std::string::npos && semi - i <= 8) {
        const std::string e = in.substr(i + 1, semi - i - 1);
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else if (!e.empty() && e[0] == '#') {
          const char* p = e.c_str() + 1;
          const int base = (e.size() > 1 && (e[1] == 'x' || e[1] == 'X')) ? 16 : 10;
          const long cp = std::strtol(base == 16 ? p + 1 : p, nullptr, base);
          if (cp > 0 && cp < 0x110000) {
            if (cp < 0x80) out += static_cast<char>(cp);
            else if (cp < 0x800) {
              out += static_cast<char>(0xC0 | (cp >> 6));
              out += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
              out += static_cast<char>(0xE0 | (cp >> 12));
              out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
              out += static_cast<char>(0x80 | (cp & 0x3F));
            }
          }
        } else { out += '&'; }
        i = semi;
        continue;
      }
    }
    out += in[i];
  }
  return out;
}

const char* localName(const XML_Char* name) {
  const char* colon = std::strrchr(name, ':');
  return colon ? colon + 1 : name;
}

struct FeedSink {
  std::vector<RssActivity::Article>* articles = nullptr;
  std::string itemName;      // "item" or "entry"
  std::string curTitle, curLink, curSummary;
  std::string capture;       // element name currently capturing text
  bool inItem = false;
  int itemDepth = -1;
  int depth = 0;
};

void startElem(void* ud, const XML_Char* name, const XML_Char** atts) {
  (void)atts;
  auto* s = static_cast<FeedSink*>(ud);
  const char* ln = localName(name);
  ++s->depth;
  if (!s->inItem && std::strcmp(ln, s->itemName.c_str()) == 0) {
    s->inItem = true;
    s->itemDepth = s->depth;
    s->curTitle.clear(); s->curLink.clear(); s->curSummary.clear();
    return;
  }
  if (s->inItem) {
    if (std::strcmp(ln, "title") == 0) s->capture = "title";
    else if (std::strcmp(ln, "link") == 0) s->capture = "link";
    else if (std::strcmp(ln, "description") == 0 || std::strcmp(ln, "summary") == 0 ||
             std::strcmp(ln, "content") == 0) s->capture = "summary";
    // Atom <link href="..."> has no text; take the href attribute.
    if (std::strcmp(ln, "link") == 0) {
      for (int i = 0; atts[i]; i += 2) {
        if (std::strcmp(atts[i], "href") == 0 && s->curLink.empty()) s->curLink = atts[i + 1];
      }
    }
  }
}

void textElem(void* ud, const XML_Char* s, int len) {
  auto* sink = static_cast<FeedSink*>(ud);
  if (sink->inItem && !sink->capture.empty()) {
    sink->capture.append(reinterpret_cast<const char*>(s), static_cast<size_t>(len));
  }
}

void endElem(void* ud, const XML_Char* name) {
  auto* s = static_cast<FeedSink*>(ud);
  const char* ln = localName(name);
  if (s->inItem && !s->capture.empty() && std::strcmp(ln, s->capture.c_str()) == 0) {
    if (s->capture == "title") s->curTitle = s->capture;
    else if (s->capture == "link") { if (s->curLink.empty()) s->curLink = s->capture; }
    else if (s->capture == "summary") s->curSummary = s->capture;
    s->capture.clear();
  }
  if (s->inItem && s->depth == s->itemDepth && std::strcmp(ln, s->itemName.c_str()) == 0) {
    RssActivity::Article a;
    a.title = xmlDecode(trim(s->curTitle));
    a.link = xmlDecode(trim(s->curLink));
    std::string summary = xmlDecode(trim(s->curSummary));
    // Strip simple tags from HTML descriptions.
    std::string clean;
    bool inTag = false;
    for (char c : summary) {
      if (c == '<') inTag = true;
      else if (c == '>') inTag = false;
      else if (!inTag) clean += c;
    }
    a.summary = trim(clean);
    if (!a.title.empty() && s->articles->size() < kMaxArticles) s->articles->push_back(a);
    s->inItem = false;
    s->itemDepth = -1;
  }
  --s->depth;
}

bool parseFeed(const std::string& body, std::vector<RssActivity::Article>& out) {
  XML_Parser parser = XML_ParserCreate(nullptr);
  if (!parser) return false;
  FeedSink sink;
  sink.articles = &out;
  XML_SetUserData(parser, &sink);
  XML_SetElementHandler(parser, startElem, endElem);
  XML_SetCharacterDataHandler(parser, textElem);
  // RSS <item>; fall back to Atom <entry> if nothing parsed.
  sink.itemName = "item";
  XML_Parse(parser, body.data(), static_cast<int>(body.size()), 1);
  if (out.empty()) {
    XML_ParserFree(parser);
    parser = XML_ParserCreate(nullptr);
    if (!parser) return false;
    sink = FeedSink{};
    sink.articles = &out;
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

RssActivity::RssActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("WhiteRss", renderer, mappedInput) {}

RssActivity::~RssActivity() = default;

freeink::SecureHttpClient* RssActivity::httpClient() {
  if (!session_) session_ = makeUniqueNoThrow<freeink::SecureHttpClient>();
  return session_.get();
}

bool RssActivity::networkShouldAbort(unsigned long started) const {
  resetTaskWatchdogIfSubscribed();
  return millis() - started >= kNetworkTimeoutMs;
}

void RssActivity::loadSources() {
  sources_.clear();
  std::string json;
  if (!Storage.readFileToString("RSS", kSourcesPath, 16 * 1024, json)) json = kDefaultSourcesJson;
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
  if (sources_.empty()) sources_.push_back({"爱范儿", "https://www.ifanr.com/feed"});
  sourceIndex_ = std::max(0, std::min(sourceIndex_, static_cast<int>(sources_.size()) - 1));
}

void RssActivity::saveSources() const {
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

void RssActivity::cacheArticles() const {
  JsonDocument doc;
  doc["source"] = sourceIndex_;
  JsonArray arr = doc["articles"].to<JsonArray>();
  for (const auto& a : articles_) {
    JsonObject o = arr.add<JsonObject>();
    o["title"] = a.title;
    o["link"] = a.link;
    o["summary"] = a.summary;
  }
  String out;
  serializeJson(doc, out);
  Storage.writeFile(kCachePath, out);
}

void RssActivity::loadCachedArticles() {
  articles_.clear();
  std::string json;
  if (!Storage.readFileToString("RSS", kCachePath, 64 * 1024, json)) return;
  JsonDocument doc;
  if (deserializeJson(doc, json.c_str())) return;
  sourceIndex_ = doc["source"] | 0;
  JsonArray arr = doc["articles"].as<JsonArray>();
  if (arr.isNull()) return;
  for (JsonVariant v : arr) {
    JsonObject o = v.as<JsonObject>();
    Article a;
    a.title = o["title"] | "";
    a.link = o["link"] | "";
    a.summary = o["summary"] | "";
    if (!a.title.empty()) articles_.push_back(a);
  }
}

void RssActivity::showMessage(const char* msg) {
  message_ = msg;
  messageUntil_ = millis() + kMessageMs;
}

bool RssActivity::wifiConnected() const {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

void RssActivity::ensureWifiThenFetch() {
  if (wifiConnected()) { phase_ = Phase::Requested; requestUpdate(); return; }
  showMessage("请先连接 Wi-Fi");
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, true);
  if (!wifi) return;
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    const auto* wifiResult = std::get_if<WifiResult>(&result.data);
    resumeAfterWifi_ = !result.isCancelled && wifiResult && wifiResult->connected;
  });
}

void RssActivity::promptAddSource() {
  startActivityForResultWith<KeyboardEntryActivity>(
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        const auto* entry = std::get_if<KeyboardResult>(&result.data);
        if (!entry) return;
        const std::string url = trim(entry->text);
        if (url.find("http://") != 0 && url.find("https://") != 0) { showMessage("网址需以 http(s):// 开头"); return; }
        if (sources_.size() >= 20) { showMessage("订阅源已满"); return; }
        sources_.push_back({"自定义源", url});
        saveSources();
        sourceIndex_ = static_cast<int>(sources_.size()) - 1;
        showMessage("已添加订阅源");
      },
      "输入 RSS 网址", "", 256);
}

void RssActivity::switchSource(int delta) {
  const int n = static_cast<int>(sources_.size());
  if (n <= 0) return;
  sourceIndex_ = (sourceIndex_ + delta + n) % n;
  articles_.clear();
  scroll_ = 0;
  view_ = View::List;
  showMessage("已切换订阅源");
  requestUpdate();
}

void RssActivity::fetch() {
  if (sources_.empty()) { showMessage("没有订阅源"); return; }
  auto* client = httpClient();
  if (!client) { showMessage("内存不足"); return; }
  const Source& src = sources_[sourceIndex_];
  String body;
  const unsigned long started = millis();
  const auto keepAlive = [this, started]() { return networkShouldAbort(started); };
  const int status = pluginhttp::request(client, src.url, "GET", "", {}, body, kMaxResponse, nullptr, keepAlive);
  resetTaskWatchdogIfSubscribed();
  LOG_INF("RSS", "fetch %s status=%d bytes=%u", src.name.c_str(), status, static_cast<unsigned>(body.length()));
  if (status != 200) { showMessage("抓取失败，显示缓存"); return; }
  std::vector<Article> parsed;
  if (!parseFeed(body.c_str() ? std::string(body.c_str()) : std::string(), parsed) || parsed.empty()) {
    showMessage("解析失败或没有文章");
    return;
  }
  articles_ = parsed;
  scroll_ = 0;
  cacheArticles();
  showMessage("已更新");
  requestUpdate();
}

void RssActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  loadSources();
  loadCachedArticles();
  selected_ = 0;
  scroll_ = 0;
  view_ = View::List;
  message_ = nullptr;
  messageUntil_ = 0;
  resumeAfterWifi_ = false;
  phase_ = Phase::Idle;
  requestUpdate();
}

int RssActivity::visibleRows() const {
  return std::max(0, std::min(5, static_cast<int>(articles_.size()) - scroll_));
}

void RssActivity::loop() {
  if (resumeAfterWifi_) {
    resumeAfterWifi_ = false;
    if (wifiConnected()) { phase_ = Phase::Requested; requestUpdate(); }
  }
  if (phase_ == Phase::Requested) { phase_ = Phase::Fetching; requestUpdate(); return; }
  if (phase_ == Phase::Fetching) { fetch(); phase_ = Phase::Idle; requestUpdate(); return; }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    RenderLock lock(*this);
    if (view_ == View::Reader) { view_ = View::List; requestUpdate(); return; }
    shelf::leave(renderer, mappedInput);
    return;
  }
  const inkui::Layout layout = inkui::layoutFor(renderer, 3);
  int tx, ty;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const int touched = inkui::buttonFromPoint(layout, tx, ty);
    if (touched >= 0) {
      { RenderLock lock(*this); selected_ = touched; }
      if (view_ == View::List) {
        if (touched == 0) ensureWifiThenFetch();
        else if (touched == 1) switchSource(-1);
        else switchSource(1);
      }
      return;
    }
    if (view_ == View::List && ty >= layout.card.y && ty < layout.card.y + layout.card.height) {
      const int rowH = layout.card.height / 5;
      const int row = (ty - layout.card.y) / rowH;
      const int idx = scroll_ + row;
      if (row >= 0 && row < 5 && idx < static_cast<int>(articles_.size())) {
        { RenderLock lock(*this); selected_ = idx; view_ = View::Reader; requestUpdate(); }
      }
      return;
    }
  }
  if (view_ == View::Reader) return;
  int next = selected_;
  if (mappedInput.wasReleased(MappedInputManager::Button::ScreenLeft)) next = 1;
  else if (mappedInput.wasReleased(MappedInputManager::Button::ScreenRight)) next = 2;
  else if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    if (scroll_ + 5 < static_cast<int>(articles_.size())) { RenderLock lock(*this); ++scroll_; requestUpdate(); }
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    if (scroll_ > 0) { RenderLock lock(*this); --scroll_; requestUpdate(); }
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (selected_ == 0) ensureWifiThenFetch();
    else if (selected_ == 1) switchSource(-1);
    else switchSource(1);
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::NavNext)) { promptAddSource(); return; }
  if (next != selected_) { RenderLock lock(*this); selected_ = next; requestUpdate(); }
}

void RssActivity::render(RenderLock&&) {
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();
  const inkui::Layout layout = inkui::layoutFor(renderer, 3);
  const int big = UI_12_FONT_ID;
  const int small = UI_10_FONT_ID;
  const int smallLine = renderer.getLineHeight(small);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int radius = std::min(metrics.popupCornerRadius, 12);
  const Rect& card = layout.card;
  const int pad = 12;

  if (view_ == View::Reader) {
    char head[64];
    std::snprintf(head, sizeof(head), "%s", sources_.empty() ? "" : sources_[sourceIndex_].name.c_str());
    GUI.drawHeader(renderer, layout.header, head);
    renderer.drawRoundedRect(card.x, card.y, card.width, card.height, 1, radius, true);
    const Article& a = articles_[selected_];
    inkui::drawWrapped(renderer, big, card.x + pad, card.y + 10, card.width - 2 * pad, a.title.c_str(), 3,
                       renderer.getLineHeight(big) + 4, true);
    int y = card.y + 10 + 3 * (renderer.getLineHeight(big) + 4) + 6;
    renderer.fillRect(card.x + pad, y, card.width - 2 * pad, 1, true);
    y += 10;
    inkui::drawWrapped(renderer, small, card.x + pad, y, card.width - 2 * pad,
                       a.summary.empty() ? "（这篇文章没有正文摘要）" : a.summary.c_str(),
                       std::max(1, (card.y + card.height - y - 8) / smallLine), smallLine, true);
    const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), "", "", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  char title[96];
  std::snprintf(title, sizeof(title), "白页RSS · %s", sources_.empty() ? "" : sources_[sourceIndex_].name.c_str());
  GUI.drawHeader(renderer, layout.header, title);
  renderer.drawRoundedRect(card.x, card.y, card.width, card.height, 1, radius, true);

  if (phase_ != Phase::Idle) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, card.y + card.height / 2,
                              card.width - 2 * pad, "正在抓取订阅…");
  } else if (articles_.empty()) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, card.y + card.height / 2 - smallLine,
                              card.width - 2 * pad, "点“抓取”获取文章\n点“添加”可输入订阅网址");
  } else {
    const int rowH = card.height / 5;
    const int n = visibleRows();
    for (int i = 0; i < n; ++i) {
      const Article& a = articles_[scroll_ + i];
      const int ry = card.y + i * rowH;
      if (i > 0) renderer.fillRect(card.x + pad, ry, card.width - 2 * pad, 1, true);
      inkui::drawFittedText(renderer, small, card.x + pad, ry + 6, card.width - 2 * pad, a.title.c_str());
    }
  }

  if (message_ && millis() < messageUntil_) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2,
                              card.y + card.height - smallLine - 2, card.width - 16, message_);
  }
  inkui::drawButton(renderer, layout.buttons[0], "抓取", selected_ == 0, radius);
  inkui::drawButton(renderer, layout.buttons[1], "上一个", selected_ == 1, radius);
  inkui::drawButton(renderer, layout.buttons[2], "下一个 / 添加", selected_ == 2, radius);
  const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), "打开", tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT),
                                                       "", "添加源");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
