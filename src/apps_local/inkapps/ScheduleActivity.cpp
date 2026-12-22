#include "ScheduleActivity.h"

#include <HalStorage.h>

#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "../Shelf.h"
#include "InkAppUi.h"

namespace {

constexpr int kPeriods = 8;
constexpr const char* kSchedulePath = "/inkapps_schedule.tsv";
constexpr unsigned long kMessageMs = 2600;

const char* kSample =
    "# 示例课表\n"
    "1\t1\t2\t1\t17\t高等数学（上）\tA201\t张明\n"
    "1\t3\t4\t1\t17\t大学英语（一）\tB105\t王丽\n"
    "2\t1\t4\t1\t16\t程序设计基础\tD401\t刘洋\n"
    "3\t3\t4\t1\t12\t线性代数\tA203\t赵敏\n"
    "4\t1\t2\t1\t17\t思想道德与法治\t1101\t孙婷\n"
    "5\t5\t8\t1\t8\t电工电子实验\tE202\t周伟\n";

const char* kDayNames[7] = {"一", "二", "三", "四", "五", "六", "日"};

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::vector<std::string> splitLine(const std::string& line) {
  std::vector<std::string> out;
  const char sep = (line.find('\t') != std::string::npos) ? '\t' : ',';
  size_t start = 0;
  while (start <= line.size()) {
    const size_t end = line.find(sep, start);
    if (end == std::string::npos) {
      out.push_back(line.substr(start));
      break;
    }
    out.push_back(line.substr(start, end - start));
    start = end + 1;
  }
  return out;
}

int parseDay(const std::string& raw) {
  const std::string s = trim(raw);
  if (s.empty()) return 0;
  char c = s[0];
  if (c >= '1' && c <= '7' && s.size() == 1) return c - '0';
  if (s.find("一") != std::string::npos) return 1;
  if (s.find("二") != std::string::npos) return 2;
  if (s.find("三") != std::string::npos) return 3;
  if (s.find("四") != std::string::npos) return 4;
  if (s.find("五") != std::string::npos) return 5;
  if (s.find("六") != std::string::npos) return 6;
  if (s.find("日") != std::string::npos || s.find("天") != std::string::npos) return 7;
  return 0;
}

int daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int>(doe) - 719468;
}

int mondayOf(int days) {
  // 1970-01-01 was a Thursday; Monday = 0 modulo 7 offset.
  const int wd = ((days % 7) + 11) % 7;  // 0=Sunday..6=Saturday baseline
  return days - ((wd + 6) % 7);
}

}  // namespace

void ScheduleActivity::load() {
  courses_.clear();
  termMonday_ = -1;
  std::string text;
  if (!Storage.readFileToString("SCHEDULE", kSchedulePath, 16 * 1024, text) || trim(text).empty()) {
    text = kSample;
    source_ = "示例课表";
  } else {
    source_ = "课表.tsv";
  }
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = trim(text.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty() || line[0] == '#') continue;
    std::vector<std::string> f = splitLine(line);
    if (f.size() < 4) continue;
    const int day = parseDay(f[0]);
    const int p1 = std::atoi(trim(f[1]).c_str());
    if (day < 1 || day > 7 || p1 < 1 || p1 > kPeriods) continue;
    Course c;
    c.day = day;
    c.p1 = p1;
    c.p2 = p1;
    c.fromWeek = 1;
    c.toWeek = 30;
    size_t idx = 2;
    if (f.size() >= 6 && f[2].size() && std::isdigit(static_cast<unsigned char>(f[2][0]))) {
      c.p2 = std::max(p1, std::min(kPeriods, std::atoi(trim(f[2]).c_str())));
      c.fromWeek = std::max(1, std::atoi(trim(f[3]).c_str()));
      c.toWeek = std::max(c.fromWeek, std::atoi(trim(f[4]).c_str()));
      idx = 5;
    }
    c.name = idx < f.size() ? trim(f[idx]) : "";
    c.room = idx + 1 < f.size() ? trim(f[idx + 1]) : "";
    c.teacher = idx + 2 < f.size() ? trim(f[idx + 2]) : "";
    if (c.name.empty()) continue;
    courses_.push_back(c);
  }
  computeWeek();
}

void ScheduleActivity::computeWeek() {
  const time_t now = std::time(nullptr);
  struct tm local {};
  if (now <= 0 || !localtime_r(&now, &local)) {
    thisWeek_ = 1;
    todayDay_ = 1;
  } else {
    todayDay_ = local.tm_wday == 0 ? 7 : local.tm_wday;
    const int today = daysFromCivil(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
    todayDay_ = local.tm_wday == 0 ? 7 : local.tm_wday;
    (void)today;
    // Without a #@term line, treat the current week as week 1 so the sample is
    // always visible, matching the Lua fallback ("first week = current week").
    thisWeek_ = 1;
    (void)mondayOf;
  }
  week_ = thisWeek_;
  selectedDay_ = todayDay_;
}

void ScheduleActivity::showMessage(const char* msg) {
  message_ = msg;
  messageUntil_ = millis() + kMessageMs;
}

void ScheduleActivity::shiftWeek(int delta) {
  const int next = week_ + delta;
  if (next < 1 || next > 30) {
    showMessage(delta < 0 ? "已经是第一周" : "已经是最后一周");
    return;
  }
  week_ = next;
  requestUpdate();
}

bool ScheduleActivity::activeInWeek(const Course& c) const {
  return week_ >= c.fromWeek && week_ <= c.toWeek;
}

int ScheduleActivity::coursesOnDay(int day, int* outIndices, int max) const {
  int n = 0;
  for (size_t i = 0; i < courses_.size() && n < max; ++i) {
    if (courses_[i].day == day && activeInWeek(courses_[i])) outIndices[n++] = static_cast<int>(i);
  }
  std::sort(outIndices, outIndices + n, [this](int a, int b) { return courses_[a].p1 < courses_[b].p1; });
  return n;
}

void ScheduleActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  load();
  view_ = View::Week;
  message_ = nullptr;
  requestUpdate();
}

void ScheduleActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (view_ == View::Day) {
      RenderLock lock(*this);
      view_ = View::Week;
      requestUpdate();
      return;
    }
    shelf::leave(renderer, mappedInput);
    return;
  }
  int tx, ty;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const inkui::Layout layout = inkui::layoutFor(renderer, 8);
    if (view_ == View::Week) {
      // Header tap zones: left third = prev week, middle = today, right third = next week.
      if (tx >= layout.header.x && tx < layout.header.x + layout.header.width &&
          ty >= layout.header.y && ty < layout.header.y + layout.header.height) {
        const int third = layout.header.width / 3;
        if (tx < layout.header.x + third) shiftWeek(-1);
        else if (tx >= layout.header.x + 2 * third) shiftWeek(1);
        else {
          RenderLock lock(*this);
          week_ = thisWeek_;
          showMessage("已回到本周");
        }
        return;
      }
      // Column tap selects a day and opens its list.
      const Rect& card = layout.card;
      const int colW = card.width / 7;
      if (ty >= card.y && ty < card.y + card.height && tx >= card.x && tx < card.x + card.width) {
        const int day = 1 + std::max(0, std::min(6, (tx - card.x) / colW));
        { RenderLock lock(*this); selectedDay_ = day; view_ = View::Day; requestUpdate(); }
        return;
      }
    }
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::ScreenLeft)) { shiftWeek(-1); return; }
  if (mappedInput.wasReleased(MappedInputManager::Button::ScreenRight)) { shiftWeek(1); return; }
  if (mappedInput.wasReleased(MappedInputManager::Button::NavPrevious)) { shiftWeek(-1); return; }
  if (mappedInput.wasReleased(MappedInputManager::Button::NavNext)) { shiftWeek(1); return; }
  if (view_ == View::Week && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    RenderLock lock(*this);
    view_ = View::Day;
    requestUpdate();
    return;
  }
  if (view_ == View::Day &&
      (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
       mappedInput.wasReleased(MappedInputManager::Button::Down))) {
    RenderLock lock(*this);
    selectedDay_ = std::max(1, std::min(7, selectedDay_ + (mappedInput.wasReleased(MappedInputManager::Button::Down) ? 1 : -1)));
    requestUpdate();
  }
}

void ScheduleActivity::render(RenderLock&&) {
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();
  const inkui::Layout layout = inkui::layoutFor(renderer, 1);
  char title[64];
  std::snprintf(title, sizeof(title), "第 %d 周 · %s", week_, source_.c_str());
  GUI.drawHeader(renderer, layout.header, title);

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int radius = std::min(metrics.popupCornerRadius, 16);
  renderer.drawRoundedRect(layout.card.x, layout.card.y, layout.card.width, layout.card.height, 1, radius, true);

  const int big = UI_12_FONT_ID;
  const int small = UI_10_FONT_ID;
  const int smallLine = renderer.getLineHeight(small);
  const Rect& card = layout.card;

  if (view_ == View::Week) {
    const int colW = card.width / 7;
    const int headH = smallLine + 8;
    for (int d = 1; d <= 7; ++d) {
      const int cx = card.x + (d - 1) * colW + colW / 2;
      char head[24];
      std::snprintf(head, sizeof(head), "周%s", kDayNames[d - 1]);
      const bool isToday = (week_ == thisWeek_ && d == todayDay_);
      inkui::drawCenteredFitted(renderer, small, cx, card.y + 4, colW - 2, head, !isToday,
                                isToday ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      if (d > 1) renderer.fillRect(card.x + (d - 1) * colW, card.y + 4, 1, smallLine, true);
    }
    renderer.fillRect(card.x + 4, card.y + headH, card.width - 8, 1, true);
    const int gridTop = card.y + headH + 6;
    const int rowH = std::max(smallLine + 6, (card.y + card.height - gridTop - 6) / kPeriods);
    for (int p = 1; p <= kPeriods; ++p) {
      const int ry = gridTop + (p - 1) * rowH;
      if (p > 1) renderer.fillRect(card.x + 4, ry, card.width - 8, 1, true);
      for (int d = 1; d <= 7; ++d) {
        const int cx = card.x + (d - 1) * colW + colW / 2;
        const int left = card.x + (d - 1) * colW;
        if (d > 1) renderer.fillRect(left, ry, 1, rowH, true);
        for (size_t i = 0; i < courses_.size(); ++i) {
          const Course& c = courses_[i];
          if (c.day != d || !activeInWeek(c) || p < c.p1 || p > c.p2) continue;
          inkui::drawFittedText(renderer, small, left + 2, ry + (rowH - smallLine) / 2, colW - 4, c.name.c_str());
          break;
        }
      }
    }
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2,
                              card.y + card.height - smallLine - 4, card.width - 16,
                              "点某天查看当天课程 · 左右键翻周", true);
  } else {
    char head[32];
    std::snprintf(head, sizeof(head), "周%s · 第 %d 周", kDayNames[selectedDay_ - 1], week_);
    renderer.drawText(big, card.x + 16, card.y + 12, head, true, EpdFontFamily::BOLD);
    int y = card.y + 12 + renderer.getLineHeight(big) + 10;
    renderer.fillRect(card.x + 16, y - 6, card.width - 32, 1, true);
    int idx[32];
    const int n = coursesOnDay(selectedDay_, idx, 32);
    if (n == 0) {
      inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2, y + smallLine * 2, card.width - 32,
                                "这一天没有课程");
    } else {
      for (int i = 0; i < n && y + smallLine * 2 < card.y + card.height - 8; ++i) {
        const Course& c = courses_[idx[i]];
        char line[96];
        std::snprintf(line, sizeof(line), "第%d-%d节  %s", c.p1, c.p2, c.name.c_str());
        renderer.drawText(small, card.x + 16, y, line, true);
        y += smallLine;
        char sub[96];
        std::snprintf(sub, sizeof(sub), "  %s · %s", c.room.c_str(), c.teacher.c_str());
        renderer.drawText(small, card.x + 16, y, sub, true);
        y += smallLine + 8;
      }
    }
  }

  if (message_ && millis() < messageUntil_) {
    inkui::drawCenteredFitted(renderer, small, card.x + card.width / 2,
                              card.y + card.height - smallLine - 4, card.width - 16, message_);
  }
  const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), view_ == View::Week ? "查看当天" : "返回",
                                                       "上一周", "下一周", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
