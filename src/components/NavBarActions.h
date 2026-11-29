#pragma once

class GfxRenderer;
class MappedInputManager;

namespace navbar {
// Route a nav-tab action (event value = one of navbar::Tab*) to the matching
// top-level page. Defined in NavBarActions.cpp so the drawing-only NavBar.h
// stays dependency-light and can be included from any render path.
void activate(int tab, GfxRenderer& renderer, MappedInputManager& input);
}  // namespace navbar
