#pragma once
#include <cstdint>
namespace quickui {
enum class Shortcut : uint8_t {
  Dark, Refresh, Rotate, Light, Wifi, Lock, Sleep, Off, Restart, Warm, Bluetooth,
  Sync,  // v27: reading-progress sync (all books) from the quick-settings panel
  Count
};
inline constexpr int kSlots = 4;
}  // namespace quickui
