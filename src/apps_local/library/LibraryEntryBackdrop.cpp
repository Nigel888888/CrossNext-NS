#include "LibraryEntryBackdrop.h"

#include <FreeInkUIIcon.h>

#include "LibraryControls.h"
#include "apps_local/ui/NavigationIcons.h"
#include "apps_local/ui/PageIndicator.h"
#include "components/UITheme.h"

namespace libraryui {
freeink::ui::Rect entryBackdrop(const GfxRenderer& renderer, freeink::ui::DrawTarget& target,
                                const freeink::ui::DeviceContext& device, freeink::ui::Rect body, bool covers,
                                int bookCount, int selected) {
  namespace fui = freeink::ui;
  if (body.width <= 0 || body.height <= 0) return body;
  if (covers) {
    const auto grid = gridLayout(device, body);
    const int first = std::clamp(selected, 0, std::max(0, bookCount - 1)) / grid.capacity() * grid.capacity();
    for (int n = 0; n < std::clamp(bookCount - first, 0, grid.capacity()); ++n) {
      const auto card = grid.card(n);
      GUI.drawCoverPlaceholder(renderer, Rect{card.x, card.y, card.width, card.height});
    }
    if (bookCount >= 0) {
      // v32: the loading shell must use the same pager art as the finished
      // Library grid. The previous numeric pageui::draw here flashed "1 / N"
      // and then changed into dots as soon as the index was ready.
      const auto dotBand = fui::makeRect(grid.pager.x, grid.pager.y + 8, grid.pager.width, 44);
      pageui::drawDots(target, fui::makeRect(dotBand.x + 44, dotBand.y, dotBand.width - 88, dotBand.height),
                       first / grid.capacity() + 1, (bookCount + grid.capacity() - 1) / grid.capacity());
      const auto ink = fui::Paint::solid(fui::Color::Black);
      const auto faint = fui::Paint::dither(fui::Color::LightGray);
      for (int direction : {-1, 1}) {
        const auto arrow = fui::makeRect(direction < 0 ? dotBand.x : dotBand.right() - 44, dotBand.y, 44,
                                         dotBand.height);
        const bool enabled = first + direction * grid.capacity() >= 0 &&
                             first + direction * grid.capacity() < bookCount;
        const auto paint = enabled ? ink : faint;
        const int cx = arrow.x + arrow.width / 2, cy = arrow.y + arrow.height / 2;
        target.line({int16_t(cx - direction * 4), int16_t(cy - 7)}, {int16_t(cx + direction * 4), int16_t(cy)}, 2,
                    paint);
        target.line({int16_t(cx + direction * 4), int16_t(cy)}, {int16_t(cx - direction * 4), int16_t(cy + 7)}, 2,
                    paint);
      }
    }
    return grid.area;
  }
  return body;
}
}  // namespace libraryui
