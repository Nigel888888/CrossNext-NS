#include "ClippingsManager.h"

#include <HalClock.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Utf8.h>
#include <common/FsApiConstants.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace {
constexpr const char* WEEKDAY_NAMES[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
constexpr const char* MONTH_NAMES[] = {"January", "February", "March",     "April",   "May",      "June",
                                       "July",    "August",   "September", "October", "November", "December"};

bool formatKindleAddedOn(char* buf, const size_t bufSize) {
  if (!buf || bufSize == 0) return false;
  struct tm local;
  if (!halClock.localTime(local) || local.tm_year < 100 || local.tm_year > 199) return false;

  int hour12 = local.tm_hour % 12;
  if (hour12 == 0) hour12 = 12;

  const int weekdayIndex = (local.tm_wday + 6) % 7;
  snprintf(buf, bufSize, "Added on %s, %s %u, %u, %02d:%02d %s", WEEKDAY_NAMES[weekdayIndex], MONTH_NAMES[local.tm_mon],
           static_cast<unsigned>(local.tm_mday), static_cast<unsigned>(local.tm_year + 1900), hour12, local.tm_min,
           local.tm_hour >= 12 ? "PM" : "AM");
  return true;
}
}  // namespace

bool ClippingsManager::saveClipping(const std::string& bookTitle, const std::string& author,
                                    const std::string& chapterTitle, const int pageNumber,
                                    const std::string& selectedText) {
  HalFile file = Storage.open(CLIPPINGS_PATH, O_RDWR | O_CREAT | O_AT_END);
  if (!file) {
    LOG_ERR("CLIP", "Failed to open %s for append", CLIPPINGS_PATH);
    return false;
  }
  const size_t originalSize = file.fileSize();

  std::string location = "- Your Highlight on Page " + std::to_string(pageNumber);
  if (!chapterTitle.empty()) {
    location += " | " + chapterTitle;
  }
  char addedOn[80];
  if (formatKindleAddedOn(addedOn, sizeof(addedOn))) {
    location += " | ";
    location += addedOn;
  }
  location += "\n";

  static constexpr size_t MAX_TEXT_BYTES = 2000;
  const size_t rawTextLen = std::min(selectedText.size(), MAX_TEXT_BYTES);
  const size_t textLen = static_cast<size_t>(utf8SafeTruncateBuffer(selectedText.data(), rawTextLen));
  static constexpr char separator[] = "\n==========\n";

  std::string buffer;
  buffer.reserve(bookTitle.size() + author.size() + location.size() + textLen + sizeof(separator) + 8);
  buffer += bookTitle;
  buffer += " (";
  buffer += author;
  buffer += ")\n";
  buffer += location;
  buffer += '\n';
  buffer.append(selectedText.c_str(), textLen);
  buffer += separator;

  const bool ok = file.write(buffer.data(), buffer.size()) == buffer.size();
  const bool rolledBack = ok || file.truncate(originalSize);
  file.flush();

  if (!ok) {
    if (!rolledBack) LOG_ERR("CLIP", "Failed to roll back partial write to %s", CLIPPINGS_PATH);
    LOG_ERR("CLIP", "Failed to write clipping to %s", CLIPPINGS_PATH);
    return false;
  }

  return true;
}

bool ClippingsManager::hasClippingEndingWith(const std::string& text) {
  // Ignore trailing spaces/CR: the same sentence copied from different paths
  // can differ only in trailing whitespace, which used to create duplicates.
  const auto trimEnd = [](const std::string& value) {
    size_t n = value.size();
    while (n && static_cast<unsigned char>(value[n - 1]) <= ' ') --n;
    return value.substr(0, n);
  };
  const std::string needle = trimEnd(text);
  if (needle.empty()) return false;
  HalFile file = Storage.open(CLIPPINGS_PATH, O_RDONLY);
  if (!file) return false;
  // Each saved clipping body ends with the selected sentence; compare whole
  // lines so a sentence only quoted inside an explanation is not a false hit.
  // Longest supported line matches ClippingsManager's own text cap.
  static constexpr size_t MAX_LINE = 2048;
  std::string line;
  line.reserve(512);
  bool found = false;
  uint8_t chunk[512]{};
  for (;;) {
    const int bytes = file.read(chunk, sizeof(chunk));
    if (bytes <= 0) break;
    for (int i = 0; i < bytes; ++i) {
      const char c = static_cast<char>(chunk[i]);
      if (c == '\n') {
        if (trimEnd(line) == needle) {
          found = true;
          break;
        }
        line.clear();
      } else if (c != '\r') {
        if (line.size() < MAX_LINE) line.push_back(c);
        else line.clear();
      }
    }
    if (found) break;
  }
  file.close();
  return found;
}
