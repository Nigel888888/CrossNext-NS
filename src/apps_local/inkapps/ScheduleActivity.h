#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

// Course schedule (课表). Reads a tab/comma separated timetable from the SD
// card, falling back to a built-in sample. Format per line:
//   星期  起始节 [结束节 起始周 结束周] 课名 教室 教师
// It shows a weekly grid (columns = days, rows = periods) and a per-day list,
// with previous/next-week navigation and "back to this week". All local; no
// network. Mirrors the InkApp 3378 course-schedule core.
class ScheduleActivity final : public Activity {
 public:
  ScheduleActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Schedule", renderer, mappedInput) {}
  static std::unique_ptr<Activity> create(GfxRenderer& r, MappedInputManager& i) {
    return makeUniqueNoThrow<ScheduleActivity>(r, i);
  }
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct Course {
    int day = 1;       // 1..7 (Mon..Sun)
    int p1 = 1;        // first period
    int p2 = 1;        // last period
    int fromWeek = 1;  // inclusive
    int toWeek = 30;   // inclusive
    std::string name;
    std::string room;
    std::string teacher;
  };

  enum class View : uint8_t { Week, Day };

  std::vector<Course> courses_;
  View view_ = View::Week;
  int todayDay_ = 1;    // 1..7
  int week_ = 1;        // displayed week number
  int thisWeek_ = 1;    // current week number
  int selectedDay_ = 1; // highlighted day in week view / shown day in day view
  int termMonday_ = -1; // days since epoch of term's first Monday, -1 if none
  std::string source_;  // "sample" or a file name
  const char* message_ = nullptr;
  unsigned long messageUntil_ = 0;

  void load();
  void computeWeek();
  void showMessage(const char* msg);
  void shiftWeek(int delta);
  bool activeInWeek(const Course& c) const;
  int coursesOnDay(int day, int* outIndices, int max) const;
};
