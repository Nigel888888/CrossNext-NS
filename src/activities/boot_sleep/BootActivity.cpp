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
  // NSReaderOS v25 boot wallpaper: portrait artwork, pre-rotated into the
  // native 800x480 framebuffer so it appears upright when the device is held
  // in portrait (the same portrait mapping saveFrameBufferAsPBM uses:
  // S[Uy][Ux] = fb[479-Ux][Uy]). The bitmap carries the "NSReader" wordmark
  // and the reading child and fills the screen, so no extra text is drawn.
  renderer.drawImage(BootWallpaper800x480, 0, 0,
                     std::min<int>(BootWallpaper800x480_WIDTH, pageWidth),
                     std::min<int>(BootWallpaper800x480_HEIGHT, pageHeight));
  renderer.displayBuffer();
}
