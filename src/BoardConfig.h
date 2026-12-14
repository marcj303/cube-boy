#pragma once

#include <Arduino.h>

constexpr uint32_t SERIAL_BAUD = 115200;

#if defined(CUBE_BOY_LCD2)

constexpr uint16_t LCD_WIDTH = 240;
constexpr uint16_t LCD_HEIGHT = 320;
constexpr int16_t UI_ORIGIN_X = 0;
constexpr int16_t UI_ORIGIN_Y = 0;
constexpr uint8_t LCD_ROTATION = 0;
constexpr uint8_t DISPLAY_TEXT_SIZE = 1;
constexpr int32_t LCD_SPI_HZ = 40000000;
constexpr uint8_t LCD_SPI_HOST = HSPI;

// Waveshare ESP32-S3-Touch-LCD-2: ST7789T3, 4-wire SPI.
constexpr int PIN_LCD_SCLK = 39;
constexpr int PIN_LCD_MOSI = 38;
constexpr int PIN_LCD_MISO = 40;
constexpr int PIN_LCD_DC = 42;
constexpr int PIN_LCD_CS = 45;
constexpr int PIN_LCD_RST = -1;
constexpr int PIN_LCD_BL = 1;

// Waveshare's CST816D uses the single-point CST816x register interface.
constexpr int PIN_TOUCH_SDA = 48;
constexpr int PIN_TOUCH_SCL = 47;
constexpr int PIN_TOUCH_RST = -1;
constexpr int PIN_TOUCH_INT = -1;
constexpr uint8_t TOUCH_I2C_ADDRESS = 0x15;

// The onboard TF socket is SPI, not SD_MMC.
constexpr int PIN_SD_CLK = 39;
constexpr int PIN_SD_CMD = 38;
constexpr int PIN_SD_D0 = 40;
constexpr int PIN_SD_CS = 41;

constexpr int PIN_BOOT_BUTTON = 0;
constexpr bool BOOT_BUTTON_ACTIVE_LOW = true;
constexpr bool BOARD_HAS_AUDIO = false;
constexpr bool BOARD_HAS_AMOLED_EXPANDER = false;

#else

constexpr uint16_t LCD_WIDTH = 368;
constexpr uint16_t LCD_HEIGHT = 448;
// Panel position of the LCD_WIDTH x LCD_HEIGHT UI canvas.
constexpr int16_t UI_ORIGIN_X = 0;
constexpr int16_t UI_ORIGIN_Y = 0;
constexpr uint8_t LCD_ROTATION = 0;
constexpr uint8_t DISPLAY_TEXT_SIZE = 3;

constexpr int PIN_LCD_SDIO0 = 4;
constexpr int PIN_LCD_SDIO1 = 5;
constexpr int PIN_LCD_SDIO2 = 6;
constexpr int PIN_LCD_SDIO3 = 7;
constexpr int PIN_LCD_SCLK = 11;
constexpr int PIN_LCD_CS = 12;
constexpr int PIN_LCD_RST = -1;

constexpr int PIN_TOUCH_SDA = 15;
constexpr int PIN_TOUCH_SCL = 14;
constexpr int PIN_TOUCH_RST = -1;
constexpr int PIN_TOUCH_INT = 21;

constexpr int PIN_SD_CLK = 2;
constexpr int PIN_SD_CMD = 1;
constexpr int PIN_SD_D0 = 3;
constexpr int PIN_SD_CS = -1;

constexpr int PIN_BOOT_BUTTON = 0;
constexpr bool BOOT_BUTTON_ACTIVE_LOW = true;
constexpr bool BOARD_HAS_AUDIO = true;
constexpr bool BOARD_HAS_AMOLED_EXPANDER = true;

constexpr uint8_t AMOLED_EXPANDER_I2C_ADDR = 0x20;
constexpr uint8_t AMOLED_BRIGHTNESS = 220;
// SH8601 QSPI clock. The library default is 40 MHz; 80 MHz halves the frame
// wire time and survived a soak test on this panel. Drop back to 40000000 at
// the first sign of artifacts or lockups.
constexpr int32_t AMOLED_QSPI_HZ = 80000000;

#endif

constexpr const char* APP_DIR = "/rpg-cube/apps";
constexpr const char* APP_MANIFEST = "/rpg-cube/apps/apps.json";
constexpr const char* PREF_NS = "wamoledos";
constexpr uint8_t MAX_APPS = 32;
constexpr size_t FLASH_CHUNK = 16384;
constexpr size_t FLASH_SECTOR_SIZE = 4096;
constexpr size_t FLASH_ERASE_CHUNK = 65536;
constexpr uint8_t ESP_APP_IMAGE_MAGIC = 0xE9;

// UI colors are runtime theme globals (see UiTheme.h) aliased under the old
// names so call sites read the live palette; theme::applyTheme() restyles.
#include "UiTheme.h"
#define COLOR_BG theme::kBg
#define COLOR_PANEL theme::kPanel
#define COLOR_PANEL_2 theme::kPanelAlt
#define COLOR_TEXT theme::kText
#define COLOR_DIM theme::kTextDim
#define COLOR_ACCENT theme::kAccent
#define COLOR_GOOD theme::kGood
#define COLOR_WARN theme::kWarn
#define COLOR_BAD theme::kBad
