#include "DisplayPort.h"

namespace {
constexpr int16_t CHROME_INSET = 24;
constexpr int16_t FOOTER_HEIGHT = 38;
#if !defined(CUBE_BOY_LCD2)
// Battery pill, centered in the header. "100%" at text size 2 is 48 px wide.
constexpr int16_t kPillW = 56;
constexpr int16_t kPillH = 22;
constexpr uint8_t kPillTextSize = 2;
constexpr int16_t kPillX = (LCD_WIDTH - kPillW) / 2;
// Minimum space between the pill and the header text.
constexpr int16_t kPillGap = 8;
#endif
// Chrome fills follow the active theme (see UiTheme.h).
#define HEADER_BG theme::kPanelAlt
#define FOOTER_RULE theme::kPanelAlt
}

namespace {
// Bridge coordinates are UI canvas coordinates. The driver takes panel
// coordinates, offset by UI_ORIGIN_X/UI_ORIGIN_Y. Drawing outside the canvas
// is dropped, so it never reaches the panel border.

// Maps a canvas point to the panel. Returns false outside the canvas.
bool pointToPanel(int16_t& x, int16_t& y) {
  if (x < 0 || y < 0 || x >= LCD_WIDTH || y >= LCD_HEIGHT) return false;
  x += UI_ORIGIN_X;
  y += UI_ORIGIN_Y;
  return true;
}

// Clips a canvas rectangle to the canvas and maps it to the panel. Returns
// false if nothing is left.
bool rectToPanel(int16_t& x, int16_t& y, int16_t& w, int16_t& h) {
  if (w < 0) { x += w + 1; w = -w; }
  if (h < 0) { y += h + 1; h = -h; }
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > LCD_WIDTH) w = LCD_WIDTH - x;
  if (y + h > LCD_HEIGHT) h = LCD_HEIGHT - y;
  if (w <= 0 || h <= 0) return false;
  x += UI_ORIGIN_X;
  y += UI_ORIGIN_Y;
  return true;
}

bool vLineToPanel(int16_t& x, int16_t& y, int16_t& h) {
  int16_t w = 1;
  return rectToPanel(x, y, w, h);
}

bool hLineToPanel(int16_t& x, int16_t& y, int16_t& w) {
  int16_t h = 1;
  return rectToPanel(x, y, w, h);
}
}

void ArduinoGfxBridge::attachCanvas(Arduino_Canvas* canvas, Arduino_TFT* panel) {
  _driver = canvas;
  _panel = panel;
  _framebuffer = canvas->getFramebuffer();
  _fbWidth = canvas->width();
  _fbHeight = canvas->height();
}

// Grows the dirty rectangle by a panel rectangle, clipped to the framebuffer.
void ArduinoGfxBridge::markDirty(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (!_panel) return;
  int16_t x1 = min<int16_t>(x + w - 1, _fbWidth - 1);
  int16_t y1 = min<int16_t>(y + h - 1, _fbHeight - 1);
  x = max<int16_t>(x, 0);
  y = max<int16_t>(y, 0);
  if (x1 < x || y1 < y) return;
  if (_dirtyX1 < _dirtyX0) {
    _dirtyX0 = x;
    _dirtyY0 = y;
    _dirtyX1 = x1;
    _dirtyY1 = y1;
    return;
  }
  _dirtyX0 = min(_dirtyX0, x);
  _dirtyY0 = min(_dirtyY0, y);
  _dirtyX1 = max(_dirtyX1, x1);
  _dirtyY1 = max(_dirtyY1, y1);
}

// Sends the dirty rectangle once no write transaction is open.
void ArduinoGfxBridge::flushIfIdle() {
  if (!_panel || _writeDepth > 0 || _dirtyX1 < _dirtyX0) return;
  // The CO5300 takes only windows with an even start and an even size.
  const int16_t x0 = _dirtyX0 & ~1;
  const int16_t y0 = _dirtyY0 & ~1;
  const int16_t w = min<int16_t>(_dirtyX1 | 1, _fbWidth - 1) - x0 + 1;
  const int16_t h = min<int16_t>(_dirtyY1 | 1, _fbHeight - 1) - y0 + 1;
  _dirtyX1 = _dirtyX0 - 1;

  uint16_t* row = _framebuffer + static_cast<size_t>(y0) * _fbWidth + x0;
  _panel->startWrite();
  _panel->setAddrWindow(x0, y0, w, h);
  if (w == _fbWidth) {
    _panel->writePixels(row, static_cast<uint32_t>(w) * h);
  } else {
    for (int16_t i = 0; i < h; ++i, row += _fbWidth) _panel->writePixels(row, w);
  }
  _panel->endWrite();
}

void ArduinoGfxBridge::drawPixel(int16_t x, int16_t y, uint16_t color) {
  if (_driver && pointToPanel(x, y)) {
    _driver->drawPixel(x, y, color);
    markDirty(x, y, 1, 1);
    flushIfIdle();
  }
}

void ArduinoGfxBridge::startWrite() {
  ++_writeDepth;
  if (_driver) _driver->startWrite();
}

void ArduinoGfxBridge::writePixel(int16_t x, int16_t y, uint16_t color) {
  if (_driver && pointToPanel(x, y)) {
    _driver->writePixel(x, y, color);
    markDirty(x, y, 1, 1);
  }
}

void ArduinoGfxBridge::writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h,
                                     uint16_t color) {
  if (_driver && rectToPanel(x, y, w, h)) {
    _driver->writeFillRect(x, y, w, h, color);
    markDirty(x, y, w, h);
  }
}

void ArduinoGfxBridge::writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  if (_driver && vLineToPanel(x, y, h)) {
    _driver->writeFastVLine(x, y, h, color);
    markDirty(x, y, 1, h);
  }
}

void ArduinoGfxBridge::writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (_driver && hLineToPanel(x, y, w)) {
    _driver->writeFastHLine(x, y, w, color);
    markDirty(x, y, w, 1);
  }
}

// Diagonal lines are not clipped to the canvas.
void ArduinoGfxBridge::writeLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                                 uint16_t color) {
  if (_driver) {
    x0 += UI_ORIGIN_X;
    y0 += UI_ORIGIN_Y;
    x1 += UI_ORIGIN_X;
    y1 += UI_ORIGIN_Y;
    _driver->writeLine(x0, y0, x1, y1, color);
    markDirty(min(x0, x1), min(y0, y1), abs(x1 - x0) + 1, abs(y1 - y0) + 1);
  }
}

void ArduinoGfxBridge::endWrite() {
  if (_driver) _driver->endWrite();
  if (_writeDepth > 0) --_writeDepth;
  flushIfIdle();
}

void ArduinoGfxBridge::setRotation(uint8_t rotation) {
  Adafruit_GFX::setRotation(rotation);
  if (_driver) _driver->setRotation(rotation);
}

void ArduinoGfxBridge::invertDisplay(bool inverted) {
  if (_driver) _driver->invertDisplay(inverted);
}

// Fills the whole panel, so any border around the UI canvas takes the color.
void ArduinoGfxBridge::fillScreen(uint16_t color) {
  if (_driver) {
    _driver->fillScreen(color);
    markDirty(0, 0, _fbWidth, _fbHeight);
    flushIfIdle();
  }
}

void ArduinoGfxBridge::fillRect(int16_t x, int16_t y, int16_t w, int16_t h,
                                uint16_t color) {
  if (_driver && rectToPanel(x, y, w, h)) {
    _driver->fillRect(x, y, w, h, color);
    markDirty(x, y, w, h);
    flushIfIdle();
  }
}

void ArduinoGfxBridge::drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  if (_driver && vLineToPanel(x, y, h)) {
    _driver->drawFastVLine(x, y, h, color);
    markDirty(x, y, 1, h);
    flushIfIdle();
  }
}

void ArduinoGfxBridge::drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (_driver && hLineToPanel(x, y, w)) {
    _driver->drawFastHLine(x, y, w, color);
    markDirty(x, y, w, 1);
    flushIfIdle();
  }
}

bool DisplayPort::begin() {
  Wire.begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL);
  Wire.setClock(400000);
#if defined(CUBE_BOY_LCD2)
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_LCD_BL, OUTPUT);
  digitalWrite(PIN_LCD_BL, HIGH);
  _bus = new Arduino_ESP32SPI(PIN_LCD_DC, PIN_LCD_CS, PIN_LCD_SCLK,
                              PIN_LCD_MOSI, PIN_LCD_MISO, LCD_SPI_HOST, true);
  _lcd = new Arduino_ST7789(_bus, PIN_LCD_RST, LCD_ROTATION, true,
                            LCD_WIDTH, LCD_HEIGHT);
  if (!_lcd->begin(LCD_SPI_HZ)) {
    Serial.println("[display] ST7789T3 init failed");
    return false;
  }
  _lcd->fillScreen(COLOR_BG);
  _gfx.attach(_lcd);
#else
  // Fast-mode I2C: every AMOLED bus peer supports 400 kHz, and touch polling
  // during gameplay is otherwise a blocking tax at the 100 kHz default.
  if (BOARD_HAS_AMOLED_EXPANDER) {
    if (!_expander.begin(AMOLED_EXPANDER_I2C_ADDR, &Wire)) {
      Serial.println("[display] XCA9554 not found; trying AMOLED init anyway");
    } else {
      for (uint8_t pin = 0; pin < 3; pin++) {
        _expander.pinMode(pin, OUTPUT);
        _expander.digitalWrite(pin, LOW);
      }
      _expander.pinMode(7, OUTPUT);
      _expander.digitalWrite(7, HIGH);
      delay(20);
      for (uint8_t pin = 0; pin < 3; pin++) {
        _expander.digitalWrite(pin, HIGH);
      }
    }
  }

  _bus = new Arduino_ESP32QSPI(PIN_LCD_CS, PIN_LCD_SCLK, PIN_LCD_SDIO0,
                               PIN_LCD_SDIO1, PIN_LCD_SDIO2, PIN_LCD_SDIO3);
#if defined(CUBE_BOY_AMOLED206)
  _amoled = new Arduino_CO5300(_bus, PIN_LCD_RST, LCD_ROTATION, PANEL_WIDTH,
                               PANEL_HEIGHT, AMOLED_COL_OFFSET, 0, 0, 0);
#else
  _amoled = new Arduino_SH8601(_bus, PIN_LCD_RST, LCD_ROTATION, PANEL_WIDTH, PANEL_HEIGHT);
#endif
  if (!_amoled->begin(AMOLED_QSPI_HZ)) {
    Serial.printf("[display] %s init failed\n", AMOLED_PANEL_NAME);
    return false;
  }

  _amoled->setBrightness(AMOLED_BRIGHTNESS);
  _amoled->fillScreen(COLOR_BG);
#if defined(CUBE_BOY_AMOLED206)
  static_assert(LCD_ROTATION == 0, "framebuffer flush assumes rotation 0");
  _canvas = new Arduino_Canvas(PANEL_WIDTH, PANEL_HEIGHT, _amoled);
  if (_canvas->begin(GFX_SKIP_OUTPUT_BEGIN)) {
    _canvas->fillScreen(COLOR_BG);
    _gfx.attachCanvas(_canvas, _amoled);
  } else {
    Serial.println("[display] framebuffer allocation failed");
    _gfx.attach(_amoled);
  }
#else
  _gfx.attach(_amoled);
#endif
#endif
  _gfx.setRotation(LCD_ROTATION);
  _gfx.setTextWrap(false);
  _gfx.setTextSize(DISPLAY_TEXT_SIZE);
  _gfx.setTextColor(COLOR_TEXT, COLOR_BG);
  _ready = true;
  return true;
}

Adafruit_GFX& DisplayPort::gfx() {
  return _gfx;
}

void DisplayPort::clear(uint16_t color) {
  if (_ready) _gfx.fillScreen(color);
}

void DisplayPort::header(const char* title, const char* right) {
  if (!_ready) return;
  _gfx.fillRect(0, 0, width(), HEADER_HEIGHT, HEADER_BG);
#if defined(CUBE_BOY_LCD2)
  constexpr int16_t inset = 8;
#else
  constexpr int16_t inset = CHROME_INSET;
#endif
  _gfx.setTextSize(DISPLAY_TEXT_SIZE);
  _gfx.setTextColor(COLOR_TEXT, HEADER_BG);
  _gfx.setCursor(inset, 14);
  _gfx.print(title);
#if !defined(CUBE_BOY_LCD2)
  const int16_t titleEnd = _gfx.getCursorX();
  int16_t rightX = width();
#endif
  if (right && right[0]) {
    int16_t x1 = 0;
    int16_t y1 = 0;
    uint16_t tw = 0;
    uint16_t th = 0;
    _gfx.getTextBounds(right, 0, 0, &x1, &y1, &tw, &th);
#if defined(CUBE_BOY_LCD2)
    _gfx.setTextSize(1);
    _gfx.getTextBounds(right, 0, 0, &x1, &y1, &tw, &th);
    _gfx.setCursor(max(static_cast<int>(inset),
                       static_cast<int>(width()) - static_cast<int>(tw) - inset),
                   31);
#else
    rightX = max(static_cast<int>(inset),
                 static_cast<int>(width()) - static_cast<int>(tw) - inset);
    _gfx.setCursor(rightX, 14);
#endif
    _gfx.print(right);
  }
#if !defined(CUBE_BOY_LCD2)
  if (titleEnd + kPillGap <= kPillX && rightX >= kPillX + kPillW + kPillGap) {
    showBattery(HEADER_HEIGHT / 2, HEADER_BG);
  } else {
    _batteryShown = false;
  }
#endif
}

void DisplayPort::showBattery(int16_t centerY, uint16_t bg) {
#if !defined(CUBE_BOY_LCD2)
  _batteryShown = true;
  _batteryY = centerY - kPillH / 2;
  _batteryBg = bg;
  drawBattery();
#endif
}

void DisplayPort::setBattery(int pct, bool charging) {
  const int8_t shownPct = pct >= 0 && pct <= 100 ? pct : -1;
  if (_batteryKnown && shownPct == _batteryPct && charging == _batteryCharging) return;
  _batteryKnown = true;
  _batteryPct = shownPct;
  _batteryCharging = charging;
  drawBattery();
}

void DisplayPort::drawBattery() {
#if !defined(CUBE_BOY_LCD2)
  if (!_ready || !_batteryShown) return;
  _gfx.fillRect(kPillX, _batteryY, kPillW, kPillH, _batteryBg);
  if (!_batteryKnown) return;
  uint16_t color = COLOR_GOOD;
  if (_batteryPct < 0) {
    color = COLOR_ACCENT;
  } else if (_batteryPct <= 20) {
    color = COLOR_BAD;
  } else if (_batteryPct <= 45) {
    color = COLOR_WARN;
  }
  char text[6];
  if (_batteryPct < 0) {
    snprintf(text, sizeof(text), "USB");
  } else {
    snprintf(text, sizeof(text), "%d%%", _batteryPct);
  }
  // A hollow pill marks charging. Some themes use one color for accent and good.
  const bool hollow = _batteryCharging || _batteryPct < 0;
  if (hollow) {
    _gfx.drawRoundRect(kPillX, _batteryY, kPillW, kPillH, kPillH / 2, color);
  } else {
    _gfx.fillRoundRect(kPillX, _batteryY, kPillW, kPillH, kPillH / 2, color);
  }
  _gfx.setTextSize(kPillTextSize);
  int16_t textX = 0;
  int16_t textY = 0;
  uint16_t textW = 0;
  uint16_t textH = 0;
  _gfx.getTextBounds(text, 0, 0, &textX, &textY, &textW, &textH);
  _gfx.setTextColor(hollow ? color : COLOR_BG);
  _gfx.setCursor(kPillX + (kPillW - textW) / 2, _batteryY + (kPillH - textH) / 2);
  _gfx.print(text);
#endif
}

void DisplayPort::footer(const char* left, const char* right) {
  if (!_ready) return;
  const int16_t top = height() - FOOTER_HEIGHT;
  _gfx.fillRect(0, top, width(), FOOTER_HEIGHT, COLOR_PANEL);
  _gfx.drawFastHLine(0, top - 1, width(), FOOTER_RULE);
#if defined(CUBE_BOY_LCD2)
  constexpr int16_t inset = 8;
  constexpr uint8_t textSize = 1;
#else
  constexpr int16_t inset = CHROME_INSET;
  constexpr uint8_t textSize = DISPLAY_TEXT_SIZE;
#endif
  // The built-in font is 8 px tall per text size step.
  const int16_t textY = top + (FOOTER_HEIGHT - 8 * textSize) / 2;
  _gfx.setTextSize(textSize);
  _gfx.setTextColor(COLOR_DIM, COLOR_PANEL);
  _gfx.setCursor(inset, textY);
  _gfx.print(left);
  if (right && right[0]) {
    int16_t x1 = 0;
    int16_t y1 = 0;
    uint16_t tw = 0;
    uint16_t th = 0;
    _gfx.getTextBounds(right, 0, 0, &x1, &y1, &tw, &th);
    _gfx.setCursor(max(static_cast<int>(inset),
                       static_cast<int>(width()) - static_cast<int>(tw) - inset),
                   textY);
    _gfx.print(right);
  }
}

void DisplayPort::message(const char* title, const char* body, uint16_t color) {
  clear();
  header(title);
  _gfx.setTextSize(DISPLAY_TEXT_SIZE);
  _gfx.setTextColor(color, COLOR_BG);
  int y = 72;
  const char* p = body;
  while (*p && y < static_cast<int>(height()) - 52) {
    char line[34];
    uint8_t len = 0;
    while (*p && *p != '\n' && len < sizeof(line) - 1) {
      line[len++] = *p++;
    }
    if (*p == '\n') p++;
    line[len] = '\0';
    _gfx.setCursor(18, y);
    _gfx.print(line);
    y += 28;
  }
  footer("Tap or BOOT: back");
}

void DisplayPort::setBrightness(uint8_t brightness) {
#if defined(CUBE_BOY_LCD2)
  digitalWrite(PIN_LCD_BL, brightness ? HIGH : LOW);
#else
  if (_amoled) _amoled->setBrightness(brightness);
#endif
}

void DisplayPort::blitRgb565(int16_t x, int16_t y, uint16_t* pixels,
                             uint16_t w, uint16_t h) {
  x += UI_ORIGIN_X;
  y += UI_ORIGIN_Y;
#if defined(CUBE_BOY_LCD2)
  if (!_ready || !_lcd || !pixels || w == 0 || h == 0) return;
  _lcd->draw16bitRGBBitmap(x, y, pixels, w, h);
#else
  if (!_ready || !_amoled || !pixels || w == 0 || h == 0) return;
  _amoled->startWrite();
  _amoled->setAddrWindow(x, y, w, h);
  _amoled->writePixels(pixels, static_cast<uint32_t>(w) * h);
  _amoled->endWrite();
#endif
}

void DisplayPort::beginBlit(int16_t x, int16_t y, uint16_t w, uint16_t h) {
  x += UI_ORIGIN_X;
  y += UI_ORIGIN_Y;
#if defined(CUBE_BOY_LCD2)
  if (!_ready || !_lcd) return;
  _lcd->startWrite();
  _lcd->setAddrWindow(x, y, w, h);
#else
  if (!_ready || !_amoled) return;
  _amoled->startWrite();
  _amoled->setAddrWindow(x, y, w, h);
#endif
}

void DisplayPort::blitBytes(const uint8_t* data, size_t len) {
#if defined(CUBE_BOY_LCD2)
  if (!_ready || !_lcd || !data || len == 0) return;
  _lcd->writeBytes(const_cast<uint8_t*>(data), len);
#else
  if (!_ready || !_bus || !data || len == 0) return;
  _bus->writeBytes(const_cast<uint8_t*>(data), len);
#endif
}

void DisplayPort::endBlit() {
#if defined(CUBE_BOY_LCD2)
  if (_ready && _lcd) _lcd->endWrite();
#else
  if (_ready && _amoled) _amoled->endWrite();
#endif
}
