#pragma once

#include <Adafruit_GFX.h>
#include <Arduino_GFX_Library.h>
#include <Wire.h>

#if !defined(CUBE_BOY_LCD2)
#include <Adafruit_XCA9554.h>
#endif

#include "BoardConfig.h"

class ArduinoGfxBridge : public Adafruit_GFX {
public:
  ArduinoGfxBridge(uint16_t w, uint16_t h) : Adafruit_GFX(w, h) {}
  void attach(Arduino_GFX* driver) { _driver = driver; }
  // Draws into the canvas framebuffer and sends each change to the panel in a
  // window with an even start and an even size. The canvas covers the whole
  // panel with rotation 0.
  void attachCanvas(Arduino_Canvas* canvas, Arduino_TFT* panel);
  void drawPixel(int16_t x, int16_t y, uint16_t color) override;
  void startWrite() override;
  void writePixel(int16_t x, int16_t y, uint16_t color) override;
  void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
  void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) override;
  void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) override;
  void writeLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) override;
  void endWrite() override;
  void setRotation(uint8_t rotation) override;
  void invertDisplay(bool inverted) override;
  void fillScreen(uint16_t color) override;
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
  void drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) override;
  void drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) override;

private:
  void markDirty(int16_t x, int16_t y, int16_t w, int16_t h);
  void flushIfIdle();

  Arduino_GFX* _driver = nullptr;
  Arduino_TFT* _panel = nullptr;  // null when drawing straight to the panel
  uint16_t* _framebuffer = nullptr;
  int16_t _fbWidth = 0;
  int16_t _fbHeight = 0;
  uint8_t _writeDepth = 0;
  // Inclusive panel coordinates. Empty when _dirtyX1 < _dirtyX0.
  int16_t _dirtyX0 = 0;
  int16_t _dirtyY0 = 0;
  int16_t _dirtyX1 = -1;
  int16_t _dirtyY1 = -1;
};

// Height of the bar that DisplayPort::header() draws.
constexpr int16_t HEADER_HEIGHT = 44;

class DisplayPort {
public:
  bool begin();
  Adafruit_GFX& gfx();
  bool available() const { return _ready; }
  uint16_t width() const { return _gfx.width(); }
  uint16_t height() const { return _gfx.height(); }
  void clear(uint16_t color = COLOR_BG);
  void header(const char* title, const char* right = nullptr);
  void footer(const char* left, const char* right = nullptr);
  void message(const char* title, const char* body, uint16_t color = COLOR_TEXT);
  // Stores a battery reading and redraws the pill when the reading changes.
  // pct is 0..100, or -1 on VBUS power with an unknown percent.
  void setBattery(int pct, bool charging);
  // Shows the battery pill centered on the canvas width at row centerY.
  // bg is the color behind the pill. header() calls it for the header.
  void showBattery(int16_t centerY, uint16_t bg);
  void setBrightness(uint8_t brightness);
  // Fast RGB565 rectangle transfer. This bypasses Adafruit_GFX's per-pixel
  // fallback and writes one AMOLED address window per emulator frame.
  void blitRgb565(int16_t x, int16_t y, uint16_t* pixels, uint16_t w, uint16_t h);
  // Raw pre-swapped (big-endian RGB565) streaming into one address window.
  // beginBlit issues RAMWR; each blitBytes burst continues via RAMWRC, DMAing
  // straight from the caller's buffer (must be internal + DMA-capable).
  void beginBlit(int16_t x, int16_t y, uint16_t w, uint16_t h);
  void blitBytes(const uint8_t* data, size_t len);
  void endBlit();

private:
  // Redraws the battery pill at its last position, if the screen shows one.
  void drawBattery();

  Arduino_DataBus* _bus = nullptr;
#if defined(CUBE_BOY_LCD2)
  Arduino_ST7789* _lcd = nullptr;
#else
  Arduino_OLED* _amoled = nullptr;
#endif
#if defined(CUBE_BOY_AMOLED206)
  Arduino_Canvas* _canvas = nullptr;
#endif
  ArduinoGfxBridge _gfx{LCD_WIDTH, LCD_HEIGHT};
#if !defined(CUBE_BOY_LCD2)
  Adafruit_XCA9554 _expander;
#endif
  bool _ready = false;
  bool _batteryKnown = false;  // setBattery() has stored a reading
  int8_t _batteryPct = -1;
  bool _batteryCharging = false;
  bool _batteryShown = false;  // the current screen has room for the pill
  int16_t _batteryY = 0;       // pill top row
  uint16_t _batteryBg = 0;     // color behind the pill
};
