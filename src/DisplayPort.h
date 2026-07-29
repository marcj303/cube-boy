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
  Arduino_GFX* _driver = nullptr;
};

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
  void setBrightness(uint8_t brightness);
  // Fast RGB565 rectangle transfer. This bypasses Adafruit_GFX's per-pixel
  // fallback and writes one SH8601 address window per emulator frame.
  void blitRgb565(int16_t x, int16_t y, uint16_t* pixels, uint16_t w, uint16_t h);
  // Raw pre-swapped (big-endian RGB565) streaming into one address window.
  // beginBlit issues RAMWR; each blitBytes burst continues via RAMWRC, DMAing
  // straight from the caller's buffer (must be internal + DMA-capable).
  void beginBlit(int16_t x, int16_t y, uint16_t w, uint16_t h);
  void blitBytes(const uint8_t* data, size_t len);
  void endBlit();

private:
  Arduino_DataBus* _bus = nullptr;
#if defined(CUBE_BOY_LCD2)
  Arduino_ST7789* _lcd = nullptr;
#else
  Arduino_SH8601* _amoled = nullptr;
#endif
  ArduinoGfxBridge _gfx{LCD_WIDTH, LCD_HEIGHT};
#if !defined(CUBE_BOY_LCD2)
  Adafruit_XCA9554 _expander;
#endif
  bool _ready = false;
};
