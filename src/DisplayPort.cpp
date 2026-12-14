#include "DisplayPort.h"

namespace {
constexpr int16_t CHROME_INSET = 24;
constexpr int16_t HEADER_HEIGHT = 44;
constexpr int16_t FOOTER_HEIGHT = 38;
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

void ArduinoGfxBridge::drawPixel(int16_t x, int16_t y, uint16_t color) {
  if (_driver && pointToPanel(x, y)) _driver->drawPixel(x, y, color);
}

void ArduinoGfxBridge::startWrite() {
  if (_driver) _driver->startWrite();
}

void ArduinoGfxBridge::writePixel(int16_t x, int16_t y, uint16_t color) {
  if (_driver && pointToPanel(x, y)) _driver->writePixel(x, y, color);
}

void ArduinoGfxBridge::writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h,
                                     uint16_t color) {
  if (_driver && rectToPanel(x, y, w, h)) _driver->writeFillRect(x, y, w, h, color);
}

void ArduinoGfxBridge::writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  if (_driver && vLineToPanel(x, y, h)) _driver->writeFastVLine(x, y, h, color);
}

void ArduinoGfxBridge::writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (_driver && hLineToPanel(x, y, w)) _driver->writeFastHLine(x, y, w, color);
}

// Diagonal lines are not clipped to the canvas.
void ArduinoGfxBridge::writeLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                                 uint16_t color) {
  if (_driver) {
    _driver->writeLine(x0 + UI_ORIGIN_X, y0 + UI_ORIGIN_Y, x1 + UI_ORIGIN_X,
                       y1 + UI_ORIGIN_Y, color);
  }
}

void ArduinoGfxBridge::endWrite() {
  if (_driver) _driver->endWrite();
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
  if (_driver) _driver->fillScreen(color);
}

void ArduinoGfxBridge::fillRect(int16_t x, int16_t y, int16_t w, int16_t h,
                                uint16_t color) {
  if (_driver && rectToPanel(x, y, w, h)) _driver->fillRect(x, y, w, h, color);
}

void ArduinoGfxBridge::drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  if (_driver && vLineToPanel(x, y, h)) _driver->drawFastVLine(x, y, h, color);
}

void ArduinoGfxBridge::drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (_driver && hLineToPanel(x, y, w)) _driver->drawFastHLine(x, y, w, color);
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
  _gfx.attach(_amoled);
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
    _gfx.setCursor(max(static_cast<int>(inset),
                       static_cast<int>(width()) - static_cast<int>(tw) - inset),
                   14);
#endif
    _gfx.print(right);
  }
}

void DisplayPort::footer(const char* left, const char* right) {
  if (!_ready) return;
  const int16_t top = height() - FOOTER_HEIGHT;
  _gfx.fillRect(0, top, width(), FOOTER_HEIGHT, COLOR_PANEL);
  _gfx.drawFastHLine(0, top - 1, width(), FOOTER_RULE);
#if defined(CUBE_BOY_LCD2)
  constexpr int16_t inset = 8;
  _gfx.setTextSize(1);
#else
  constexpr int16_t inset = CHROME_INSET;
  _gfx.setTextSize(DISPLAY_TEXT_SIZE);
#endif
  _gfx.setTextColor(COLOR_DIM, COLOR_PANEL);
  _gfx.setCursor(inset, height() - 24);
  _gfx.print(left);
  if (right && right[0]) {
    int16_t x1 = 0;
    int16_t y1 = 0;
    uint16_t tw = 0;
    uint16_t th = 0;
    _gfx.getTextBounds(right, 0, 0, &x1, &y1, &tw, &th);
    _gfx.setCursor(max(static_cast<int>(inset),
                       static_cast<int>(width()) - static_cast<int>(tw) - inset),
                   height() - 24);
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
