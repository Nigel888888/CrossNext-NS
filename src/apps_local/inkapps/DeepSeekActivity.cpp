#include "DeepSeekActivity.h"

#include <ArduinoJson.h>
#include <SecureHttpClient.h>
#include <WiFi.h>

#include <I18n.h>
#include <Logging.h>

#include <cstdio>
#include <cstring>
#include <ctime>
#include <strings.h>

#include "Memory.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "util/PluginHttp.h"
#include "util/TaskWatchdog.h"

#include "../Shelf.h"
#include "InkAppUi.h"

namespace {

constexpr const char* kKeyPath = "/inkapps_deepseek_key.txt";
constexpr const char* kCachePath = "/inkapps_deepseek_cache.json";
constexpr const char* kBalanceUrl = "https://api.deepseek.com/user/balance";
constexpr size_t kMaxResponse = 8 * 1024;
constexpr unsigned long kNetworkTimeoutMs = 45000;
constexpr unsigned long kMessageMs = 3600;

const char* t(const char* s) { return s; }

void timestamp(char* out, size_t n) {
  const time_t now = std::time(nullptr);
  struct tm local {};
  if (now > 0 && localtime_r(&now, &local))
    std::snprintf(out, n, "%04d-%02d-%02d %02d:%02d", local.tm_year + 1900, local.tm_mon + 1,
                  local.tm_mday, local.tm_hour, local.tm_min);
  else
    out[0] = '\0';
}

double toNum(JsonVariantConst v) {
  if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    if (!s) return 0.0;
    std::string copy;
    for (const char* p = s; *p; ++p) if (*p != ',') copy.push_back(*p);
    return std::strtod(copy.c_str(), nullptr);
  }
  return v.as<double>();
}

}  // namespace

DeepSeekActivity::DeepSeekActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("DeepSeek", renderer, mappedInput) {}

DeepSeekActivity::~DeepSeekActivity() = default;

freeink::SecureHttpClient* DeepSeekActivity::httpClient() {
  if (!session_) session_ = makeUniqueNoThrow<freeink::SecureHttpClient>();
  return session_.get();
}

bool DeepSeekActivity::networkShouldAbort(unsigned long started) const {
  resetTaskWatchdogIfSubscribed();
  return millis() - started >= kNetworkTimeoutMs;
}

void DeepSeekActivity::loadConfig() {
  apiKey_.clear();
  std::string key;
  if (Storage.readFileToString("DEEPSEEK", kKeyPath, 512, key)) {
    while (!key.empty() && (key.back() == '\n' || key.back() == '\r' || key.back() == ' ')) key.pop_back();
    apiKey_ = key;
  }
}

void DeepSeekActivity::saveKey(const std::string& key) {
  apiKey_ = key;
  if (!Storage.exists("/.crosspoint")) Storage.mkdir("/.crosspoint");
  Storage.writeFile(kKeyPath, String(key.c_str()));
}

void DeepSeekActivity::loadCache() {
  std::string json;
  if (!Storage.readFileToString("DEEPSEEK", kCachePath, 4096, json)) return;
  JsonDocument doc;
  if (deserializeJson(doc, json.c_str())) return;
  snapshot_.valid = true;
  snapshot_.available = doc["available"] | true;
  std::snprintf(snapshot_.currency, sizeof(snapshot_.currency), "%s", (doc["currency"] | "CNY"));
  snapshot_.total = toNum(doc["total"]);
  snapshot_.granted = toNum(doc["granted"]);
  snapshot_.topped = toNum(doc["topped"]);
  std::snprintf(snapshot_.updated, sizeof(snapshot_.updated), "%s", (doc["updated"] | ""));
}

void DeepSeekActivity::saveCache() const {
  JsonDocument doc;
  doc["available"] = snapshot_.available;
  doc["currency"] = snapshot_.currency;
  doc["total"] = snapshot_.total;
  doc["granted"] = snapshot_.granted;
  doc["topped"] = snapshot_.topped;
  doc["updated"] = snapshot_.updated;
  String out;
  serializeJson(doc, out);
  Storage.writeFile(kCachePath, out);
}

void DeepSeekActivity::showMessage(const char* text) {
  message_ = text;
  messageUntil_ = millis() + kMessageMs;
}

bool DeepSeekActivity::wifiConnected() const {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

void DeepSeekActivity::ensureWifiThenFetch() {
  if (wifiConnected()) {
    phase_ = Phase::Requested;
    requestUpdate();
    return;
  }
  showMessage(t("请先连接 Wi-Fi"));
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, true);
  if (!wifi) return;
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    const auto* wifiResult = std::get_if<WifiResult>(&result.data);
    const bool connected = !result.isCancelled && wifiResult && wifiResult->connected;
    resumeAfterWifi_ = connected;
  });
}

void DeepSeekActivity::promptKey() {
  startActivityForResultWith<KeyboardEntryActivity>(
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        const auto* entry = std::get_if<KeyboardResult>(&result.data);
        if (!entry) return;
        std::string key = entry->text;
        while (!key.empty() && (key.back() == ' ' || key.back() == '\n' || key.back() == '\r')) key.pop_back();
        if (key.empty()) {
          showMessage(t("API Key 不能为空"));
          return;
        }
        saveKey(key);
        showMessage(t("已保存 API Key"));
      },
      t("DeepSeek API Key"), apiKey_, 128);
}

void DeepSeekActivity::fetchBalance() {
  if (apiKey_.empty()) {
    showMessage(t("请先设置 API Key"));
    return;
  }
  auto* client = httpClient();
  if (!client) {
    showMessage(t("内存不足"));
    return;
  }
  pluginhttp::Headers headers;
  headers.emplace_back("Authorization", "Bearer " + apiKey_);
  headers.emplace_back("Accept", "application/json");
  String body;
  const unsigned long started = millis();
  const auto keepAlive = [this, started]() { return networkShouldAbort(started); };
  const int status = pluginhttp::request(client, kBalanceUrl, "GET", "", headers, body, kMaxResponse, nullptr,
                                         keepAlive);
  resetTaskWatchdogIfSubscribed();
  LOG_INF("DSEEK", "balance status=%d bytes=%u", status, static_cast<unsigned>(body.length()));
  if (status != 200) {
    showMessage(status == 401 ? t("API Key 无效") : t("更新失败，显示上次快照"));
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, body.c_str())) {
    showMessage(t("解析失败"));
    return;
  }
  JsonArray infos = doc["balance_infos"].as<JsonArray>();
  if (infos.isNull() || infos.size() == 0) {
    showMessage(t("返回数据异常"));
    return;
  }
  JsonObject pick = infos[0].as<JsonObject>();
  for (JsonVariant v : infos) {
    JsonObject o = v.as<JsonObject>();
    const char* cur = o["currency"] | "";
    if (strcasecmp(cur, "CNY") == 0 || strcasecmp(cur, "RMB") == 0) { pick = o; break; }
  }
  snapshot_.valid = true;
  snapshot_.available = doc["is_available"] | true;
  std::snprintf(snapshot_.currency, sizeof(snapshot_.currency), "%s", (pick["currency"] | "CNY"));
  snapshot_.total = toNum(pick["total_balance"]);
  snapshot_.granted = toNum(pick["granted_balance"]);
  snapshot_.topped = toNum(pick["topped_up_balance"]);
  timestamp(snapshot_.updated, sizeof(snapshot_.updated));
  saveCache();
  showMessage(t("余额已更新"));
}

void DeepSeekActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  loadConfig();
  loadCache();
  selected_ = 0;
  message_ = nullptr;
  messageUntil_ = 0;
  resumeAfterWifi_ = false;
  phase_ = Phase::Idle;
  requestUpdate();
}

void DeepSeekActivity::loop() {
  if (resumeAfterWifi_) {
    resumeAfterWifi_ = false;
    if (wifiConnected()) { phase_ = Phase::Requested; requestUpdate(); }
  }
  if (phase_ == Phase::Requested) { phase_ = Phase::Fetching; requestUpdate(); return; }
  if (phase_ == Phase::Fetching) {
    fetchBalance();
    phase_ = Phase::Idle;
    requestUpdate();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    shelf::leave(renderer, mappedInput);
    return;
  }
  const inkui::Layout layout = inkui::layoutFor(renderer, 2);
  int tx, ty;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const int touched = inkui::buttonFromPoint(layout, tx, ty);
    if (touched >= 0) {
      { RenderLock lock(*this); selected_ = touched; }
      if (touched == 0) ensureWifiThenFetch(); else promptKey();
      return;
    }
  }
  int next = selected_;
  if (mappedInput.wasReleased(MappedInputManager::Button::ScreenLeft)) next = 0;
  else if (mappedInput.wasReleased(MappedInputManager::Button::ScreenRight)) next = 1;
  else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (selected_ == 0) ensureWifiThenFetch(); else promptKey();
    return;
  }
  if (next != selected_) {
    RenderLock lock(*this);
    selected_ = next;
    requestUpdate();
  }
}

void DeepSeekActivity::render(RenderLock&&) {
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();
  const inkui::Layout layout = inkui::layoutFor(renderer, 2);
  GUI.drawHeader(renderer, layout.header, t("DeepSeek 用量"));
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int radius = std::min(metrics.popupCornerRadius, std::min(layout.card.width, layout.card.height) / 2);
  renderer.drawRoundedRect(layout.card.x, layout.card.y, layout.card.width, layout.card.height, 1, radius, true);

  const int big = UI_12_FONT_ID;
  const int small = UI_10_FONT_ID;
  const int bigLine = renderer.getLineHeight(big);
  const int smallLine = renderer.getLineHeight(small);
  const int pad = std::max(16, metrics.contentSidePadding / 2);
  const int innerW = layout.card.width - 2 * pad;
  int y = layout.card.y + pad;

  if (phase_ != Phase::Idle) {
    inkui::drawCenteredFitted(renderer, big, layout.card.x + layout.card.width / 2, y + bigLine, innerW,
                              t("正在更新余额…"));
  } else if (!snapshot_.valid) {
    inkui::drawCenteredFitted(renderer, big, layout.card.x + layout.card.width / 2, y + bigLine, innerW,
                              t("尚无数据，点“刷新余额”获取"));
  } else {
    char total[48];
    std::snprintf(total, sizeof(total), "%s %.2f", snapshot_.currency, snapshot_.total);
    inkui::drawCenteredFitted(renderer, big, layout.card.x + layout.card.width / 2, y, innerW, total, true,
                              EpdFontFamily::BOLD);
    y += bigLine + 12;

    renderer.fillRect(layout.card.x + pad, y, innerW, 1, true);
    y += 10;
    char line[96];
    std::snprintf(line, sizeof(line), "%s   %.2f", t("赠送余额"), snapshot_.granted);
    renderer.drawText(small, layout.card.x + pad, y, line, true);
    y += smallLine + 6;
    std::snprintf(line, sizeof(line), "%s   %.2f", t("充值余额"), snapshot_.topped);
    renderer.drawText(small, layout.card.x + pad, y, line, true);
    y += smallLine + 6;
    renderer.drawText(small, layout.card.x + pad, y, snapshot_.available ? t("账户状态：正常") : t("账户状态：不可用"), true);
    y += smallLine + 10;
    if (snapshot_.updated[0]) {
      char observed[80];
      std::snprintf(observed, sizeof(observed), "%s %s", t("更新于"), snapshot_.updated);
      renderer.drawText(small, layout.card.x + pad, y, observed, true);
    }
  }

  if (message_ && millis() < messageUntil_) {
    inkui::drawCenteredFitted(renderer, small, layout.card.x + layout.card.width / 2,
                              layout.card.y + layout.card.height - pad - smallLine, innerW, message_);
  }

  inkui::drawButton(renderer, layout.buttons[0], t("刷新余额"), selected_ == 0, radius);
  inkui::drawButton(renderer, layout.buttons[1], t("设置 Key"), selected_ == 1, radius);
  const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT),
                                                       tr(STR_DIR_RIGHT), "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
