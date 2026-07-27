#pragma once

#include <Arduino.h>

// Runtime-switchable UI palette, ported from little-cube-os (src/ui/Theme).
// The color names are mutable globals rather than constexpr, so every
// existing COLOR_* call site (aliased in BoardConfig.h) is unchanged while
// applyTheme() can restyle the whole UI; callers redraw after switching.
namespace theme {

// Active palette (RGB565). Written by applyTheme(); read everywhere.
extern uint16_t kBg;       // screen background
extern uint16_t kPanel;    // card / row fill
extern uint16_t kPanelAlt; // secondary fill, header band, dividers
extern uint16_t kText;     // primary text
extern uint16_t kTextDim;  // secondary text
extern uint16_t kAccent;   // brand accent
extern uint16_t kGood;     // ok / connected
extern uint16_t kWarn;     // caution
extern uint16_t kBad;      // error

struct ThemeDef {
  const char* name;
  bool light;
  uint16_t bg;
  uint16_t panel;
  uint16_t panelAlt;
  uint16_t text;
  uint16_t textDim;
  uint16_t accent;
  uint16_t good;
  uint16_t warn;
  uint16_t bad;
};

constexpr uint8_t kThemeCount = 10;
extern const ThemeDef kThemes[kThemeCount];

// Copies kThemes[index] into the active globals (clamps out-of-range to 0).
// Does not touch the screen — the caller redraws.
void applyTheme(uint8_t index);
uint8_t currentTheme();
const char* themeName(uint8_t index);

}  // namespace theme
