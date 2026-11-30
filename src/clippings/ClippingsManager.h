#pragma once

#include <string>

class ClippingsManager {
 public:
  static bool saveClipping(const std::string& bookTitle, const std::string& author, const std::string& chapterTitle,
                           int pageNumber, const std::string& selectedText);
  // v18: true when a saved clipping already ends with `text`. Used before
  // saving an AI answer into Quotes so repeated saves of the same sentence do
  // not pile up duplicate entries in /My Clippings.txt.
  static bool hasClippingEndingWith(const std::string& text);

  static constexpr const char* CLIPPINGS_PATH = "/My Clippings.txt";
};
