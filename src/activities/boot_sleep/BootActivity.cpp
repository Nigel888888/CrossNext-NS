#include "BootActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>

#include "apps_local/ui/ToyboxFonts.h"
#include "fontIds.h"
#include "images/BootWallpaper.h"

void BootActivity::onEnter() {
  Activity::onEnter();

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  // NSReaderOS boot wallpaper: 800x480 1-bit image, center-fit to the panel.
  // The image already carries the "NSReader" wordmark and covers the full
  // screen, so no separate logo/branding text is drawn on top.
  renderer.drawImage(BootWallpaper800x480, 0, 0,
                     std::min<int>(BootWallpaper800x480_WIDTH, pageWidth),
                     std::min<int>(BootWallpaper800x480_HEIGHT, pageHeight));
  renderer.displayBuffer();
}
