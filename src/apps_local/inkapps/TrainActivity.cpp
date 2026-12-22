#include "TrainActivity.h"

#include <ArduinoJson.h>
#include <SecureHttpClient.h>
#include <WiFi.h>

#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "Memory.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "util/PluginHttp.h"
#include "util/TaskWatchdog.h"

#include "../Shelf.h"
#include "InkAppUi.h"

namespace {

constexpr const char* kTrainPath = "/inkapps_train_code.txt";
constexpr const char* kDatePath = "/inkapps_train_date.txt";
constexpr size_t kMaxResponse = 64 * 1024;
constexpr unsigned long kNetworkTimeoutMs = 45000;
constexpr unsigned long kMessageMs = 3600;

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string upper(const std::string& s) {
  std::string o = s;
  for (char& c : o) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return o;
}

const char* pickStr(JsonObject o, const char* const* keys, int count) {
  for (int i = 0; i < count; ++i) {
    const char* v = o[keys[i]] | "";
    if (v[0]) return v;
  }
  return "";
}

}  // namespace

TrainActivity::TrainActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Train", renderer, mappedInput) {}

TrainActivity::~TrainActivity() = default;

freeink::SecureHttpClient* TrainActivity::httpClient() {
  if (!session_) session_ = makeUniqueNoThrow<freeink::SecureHttpClient>();
  return session_.get();
}

bool TrainActivity::networkShouldAbort(unsigned long started) const {
  resetTaskWatchdogIfSubscribed();
  return millis() - started >= kNetworkTimeoutMs;
}

void TrainActivity::loadConfig() {
  trainCode_.clear();
  date_.clear();
  std::string v;
  if (Storage.readFileToString("TRAIN", kTrainPath, 64, v)) {
    v = trim(v);
    trainCode_ = upper(v);
  }
  if (Storage.readFileToString("TRAIN", kDatePath, 64, v)) {
    v = trim(v);
    if (v.size() == 8) date_ = v;
  }
  if (trainCode_.empty()) trainCode_ = "G101";
  if (date_.empty()) {
    char buf[16];
    buildDate(buf, sizeof(buf));
    date_ = buf;
  }
}

void TrainActivity::saveConfig() const {
  if (!Storage.exists("/.crosspoint")) Storage.mkdir("/.crosspoint");
  Storage.writeFile(kTrainPath, String(trainCode_.c_str()));
  Storage.writeFile(kDatePath, String(date_.c_str()));
}

void TrainActivity::buildDate(char* out, size_t n) const {
  if (!out || n == 0) return;
  const time_t now = std::time(nullptr);
  struct tm local {};
  if (now > 0 && localtime_r(&now, &local))
    std::snprintf(out, n, "%04d%02d%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
  else
    std::snprintf(out, n, "20260101");
}

void TrainActivity::showMessage(const char* msg) {
  message_ = msg;
  messageUntil_ = millis() + kMessageMs;
}

bool TrainActivity::wifiConnected() const {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

void TrainActivity::ensureWifiThenQuery() {
  if (wifiConnected()) { phase_ = Phase::Requested; requestUpdate(); return; }
  showMessage("请先连接 Wi-Fi");
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, true);
  if (!wifi) return;
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    const auto* wifiResult = std::get_if<WifiResult>(&result.data);
    resumeAfterWifi_ = !result.isCancelled && wifiResult && wifiResult->connected;
  });
}

void TrainActivity::promptTrain() {
  startActivityForResultWith<KeyboardEntryActivity>(
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        const auto* entry = std::get_if<KeyboardResult>(&result.data);
        if (!entry) return;
        std::string code = upper(trim(entry->text));
        if (code.empty()) { showMessage("车次不能为空"); return; }
        trainCode_ = code;
        saveConfig();
      },
      "车次号（如 G101）", trainCode_, 12);
}

void TrainActivity::promptDate() {
  startActivityForResultWith<KeyboardEntryActivity>(
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        const auto* entry = std::get_if<KeyboardResult>(&result.data);
        if (!entry) return;
        std::string d = trim(entry->text);
        if (d.size() != 8) { showMessage("日期格式：YYYYMMDD"); return; }
        for (char c : d) if (!std::isdigit(static_cast<unsigned char>(c))) { showMessage("日期格式：YYYYMMDD"); return; }
        date_ = d;
        saveConfig();
      },
      "日期 YYYYMMDD", date_, 8);
}

void TrainActivity::query() {
  if (trainCode_.empty()) { showMessage("请先输入车次号"); return; }
  auto* client = httpClient();
  if (!client) { showMessage("内存不足"); return; }
  const std::string url = std::string("https://search.12306.cn/search/v1/train/search?keyword=") +
                          pluginhttp::urlEncodeQuery(trainCode_) + "&date=" + date_;
  String body;
  const unsigned long started = millis();
  const auto keepAlive = [this, started]() { return networkShouldAbort(started); };
  const int status = pluginhttp::request(client, url, "GET", "", {}, body, kMaxResponse, nullptr, keepAlive);
  resetTaskWatchdogIfSubscribed();
  LOG_INF("TRAIN", "search status=%d bytes=%u", status, static_cast<unsigned>(body.length()));
  if (status != 200) { showMessage("查询失败，请检查网络"); return; }

  JsonDocument doc;
  if (deserializeJson(doc, body.c_str())) { showMessage("返回数据异常"); return; }
  JsonArray items = doc["data"].as<JsonArray>();
  if (items.isNull()) items = doc.as<JsonArray>();
  if (items.isNull() || items.size() == 0) { showMessage("没有查到车次"); return; }

  rows_.clear();
  const char* codeKeys[] = {"station_train_code", "train_code", "trainCode", "code", "train_no", "trainNo"};
  const char* fromKeys[] = {"from_station_name", "from_station", "start_station_name", "startStation", "from"};
  const char* toKeys[] = {"to_station_name", "to_station", "end_station_name", "endStation", "to", "destination"};
  const char* durKeys[] = {"lishi", "duration", "use_time"};
  for (JsonVariant v : items) {
    JsonObject o = v.as<JsonObject>();
    if (o.isNull()) continue;
    Row r;
    r.code = pickStr(o, codeKeys, 6);
    r.from = pickStr(o, fromKeys, 5);
    r.to = pickStr(o, toKeys, 6);
    r.duration = pickStr(o, durKeys, 3);
    const char* dep = o["start_time"] | o["startTime"] | o["depart_time"] | o["departure_time"] | o["from_time"] | "";
    const char* arr = o["arrive_time"] | o["arriveTime"] | o["arrival_time"] | o["end_time"] | o["to_time"] | "";
    r.depart = dep;
    r.arrive = arr;
    if (r.code.empty()) continue;
    rows_.push_back(r);
    if (rows_.size() >= 40) break;
  }
  if (rows_.empty()) showMessage("没有可显示的车次");
  else { scroll_ = 0; showMessage("查询完成"); }
  requestUpdate();
}

void TrainActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  loadConfig();
  selected_ = 0;
  scroll_ = 0;
  message_ = nullptr;
  messageUntil_ = 0;
  resumeAfterWifi_ = false;
  phase_ = Phase::Idle;
  requestUpdate();
}

int TrainActivity::visibleRows() const {
  const int cap = 8;
  return std::max(0, std::min(cap, static_cast<int>(rows_.size()) - scroll_));
}

void TrainActivity::loop() {
  if (resumeAfterWifi_) {
    resumeAfterWifi_ = false;
    if (wifiConnected()) { phase_ = Phase::Requested; requestUpdate(); }
  }
  if (phase_ == Phase::Requested) { phase_ = Phase::Fetching; requestUpdate(); return; }
  if (phase_ == Phase::Fetching) {
    query();
    phase_ = Phase::Idle;
    requestUpdate();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (selected_ != 0) {
      RenderLock lock(*this);
      selected_ = 0;
      requestUpdate();
      return;
    }
    shelf::leave(renderer, mappedInput);
    return;
  }
  const inkui::Layout layout = inkui::layoutFor(renderer, 3);
  int tx, ty;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const int touched = inkui::buttonFromPoint(layout, tx, ty);
    if (touched >= 0) {
      { RenderLock lock(*this); selected_ = touched; }
      if (touched == 0) ensureWifiThenQuery();
      else if (touched == 1) promptTrain();
      else promptDate();
      return;
    }
  }
  int next = selected_;
  if (mappedInput.wasReleased(MappedInputManager::Button::ScreenLeft)) next = 0;
  else if (mappedInput.wasReleased(MappedInputManager::Button::ScreenRight)) next = 1;
  else if (mappedInput.wasReleased(MappedInputManager::Button::NavNext)) next = 2;
  else if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    if (scroll_ + 8 < static_cast<int>(rows_.size())) { RenderLock lock(*this); ++scroll_; requestUpdate(); }
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    if (scroll_ > 0) { RenderLock lock(*this); --scroll_; requestUpdate(); }
    return;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (selected_ == 0) ensureWifiThenQuery();
    else if (selected_ == 1) promptTrain();
    else promptDate();
    return;
  }
  if (next != selected_) {
    RenderLock lock(*this);
    selected_ = next;
    requestUpdate();
  }
}

void TrainActivity::render(RenderLock&&) {
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();
  const inkui::Layout layout = inkui::layoutFor(renderer, 3);
  GUI.drawHeader(renderer, layout.header, "火车来啦 · 12306");

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int radius = std::min(metrics.popupCornerRadius, 12);
  renderer.drawRoundedRect(layout.card.x, layout.card.y, layout.card.width, layout.card.height, 1, radius, true);
  const int big = UI_12_FONT_ID;
  const int small = UI_10_FONT_ID;
  const int smallLine = renderer.getLineHeight(small);
  const Rect& card = layout.card;
  const int pad = 12;

  char query[96];
  std::snprintf(query, sizeof(query), "%s   %s", trainCode_.c_str(), date_.c_str());
  inkui::drawCenteredFitted(renderer, big, card.x + card.width / 2, card.y + 8, card.width - 2 * pad, query, true,
                            EpdFontFamily::BOLD);
  renderer.fillRect(card.x + pad, card.y + 8 + renderer.getLineHeight(big) + 4, card.width - 2 * pad, 1, true);

  int y = card.y + 8 + renderer.getLineHeight(big) + 14;
  if (phase_ != Phase::Idle) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, y + smallLine, card.width - 2 * pad,
                              "正在查询 12306…");
  } else if (rows_.empty()) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, y + smallLine * 2, card.width - 2 * pad,
                              "输入车次和日期后点“查询”\n数据来源：12306 公开车次搜索");
  } else {
    const int n = visibleRows();
    for (int i = 0; i < n; ++i) {
      const Row& r = rows_[scroll_ + i];
      char line[96];
      std::snprintf(line, sizeof(line), "%s  %s → %s", r.code.c_str(), r.depart.c_str(), r.arrive.c_str());
      renderer.drawText(small, card.x + pad, y, line, true);
      y += smallLine;
      char sub[96];
      std::snprintf(sub, sizeof(sub), "%s — %s  %s", r.from.c_str(), r.to.c_str(), r.duration.c_str());
      inkui::drawFittedText(renderer, small, card.x + pad, y, card.width - 2 * pad, sub);
      y += smallLine + 8;
      if (y > card.y + card.height - smallLine - 8) break;
    }
  }

  if (message_ && millis() < messageUntil_) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2,
                              card.y + card.height - smallLine - 4, card.width - 16, message_);
  }
  inkui::drawButton(renderer, layout.buttons[0], "查询", selected_ == 0, radius);
  inkui::drawButton(renderer, layout.buttons[1], "车次", selected_ == 1, radius);
  inkui::drawButton(renderer, layout.buttons[2], "日期", selected_ == 2, radius);
  const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT),
                                                       tr(STR_DIR_RIGHT), "", "翻页");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
