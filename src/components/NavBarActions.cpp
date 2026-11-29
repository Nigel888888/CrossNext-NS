#include "NavBarActions.h"

#include <GfxRenderer.h>

#include "../activities/ActivityManager.h"
#include "../apps_local/Shelf.h"
#include "MappedInputManager.h"
#include "NavBar.h"

namespace navbar {
void activate(int tab, GfxRenderer& renderer, MappedInputManager& input) {
  switch (tab) {
    case TabHome:
      // Explicit GAMES (the repurposed Home tab slot) so the underline lands
      // on Home, not on the tab inferred from the page we just left. No clean
      // refresh: the shared bar is byte-identical across pages, so a FAST
      // diff leaves it untouched and only the content area is driven.
      activityManager.goHome(HomeMenuItem::GAMES, false);
      break;
    case TabLibrary:
      activityManager.goToLibrary();
      break;
    case TabApps:
      shelf::openFolder(0, renderer, input);
      break;
    case TabSettings:
      activityManager.goToSettings();
      break;
    default:
      break;
  }
}
}  // namespace navbar
