#include "RomLauncher.h"

#include <SD_MMC.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include "BoardConfig.h"
#include "DisplayPort.h"
#include "GameBoyHost.h"
#include "TouchInput.h"
#include <WaveshareAmoledSensors.h>

namespace {
constexpr const char* kRomDir = "/roms";
constexpr const char* kSaveDir = "/saves";
constexpr uint8_t kMaxRoms = 48;
constexpr int16_t kScreenX = 24;
constexpr int16_t kScreenY = 32;
constexpr int16_t kScreenW = 320;
constexpr int16_t kScreenH = 288;
constexpr int16_t kControlTop = 332;

DisplayPort display;
TouchInput touch;
GameBoyHost gameBoy;
String roms[kMaxRoms];
uint8_t romCount = 0;
uint8_t selected = 0;
bool sdReady = false;
bool playing = false;
bool touchDown = false;
uint32_t nextFrameUs = 0;

bool extensionIs(const String& name, const char* ext) {
  String lower = name;
  lower.toLowerCase();
  return lower.endsWith(ext);
}

void drawButton(int16_t x, int16_t y, int16_t w, int16_t h, const char* label,
                uint16_t color = COLOR_PANEL_2) {
  auto& g = display.gfx();
  g.fillRoundRect(x, y, w, h, 12, color);
  g.drawRoundRect(x, y, w, h, 12, COLOR_DIM);
  g.setTextSize(2);
  g.setTextColor(COLOR_TEXT, color);
  int16_t bx, by; uint16_t bw, bh;
  g.getTextBounds(label, 0, 0, &bx, &by, &bw, &bh);
  g.setCursor(x + (w - bw) / 2, y + (h - bh) / 2 - by);
  g.print(label);
}

bool mountCard() {
  SD_MMC.end();
  pinMode(PIN_SD_CLK, INPUT_PULLUP);
  pinMode(PIN_SD_CMD, INPUT_PULLUP);
  pinMode(PIN_SD_D0, INPUT_PULLUP);
  SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0);
  for (uint32_t hz : {40000000UL, 20000000UL, 10000000UL}) {
    if (SD_MMC.begin("/sdcard", true, false, hz)) {
      sdReady = true;
      Serial.printf("[sd] mounted type=%u size=%llu MB @%luHz\n",
                    SD_MMC.cardType(),
                    static_cast<unsigned long long>(SD_MMC.cardSize() / (1024ULL * 1024ULL)),
                    static_cast<unsigned long>(hz));
      return true;
    }
    SD_MMC.end();
  }
  sdReady = false;
  return false;
}

void scanRoms() {
  romCount = 0;
  selected = 0;
  if (!sdReady && !mountCard()) return;
  if (!SD_MMC.exists(kRomDir)) SD_MMC.mkdir(kRomDir);
  if (!SD_MMC.exists(kSaveDir)) SD_MMC.mkdir(kSaveDir);
  File dir = SD_MMC.open(kRomDir);
  if (!dir || !dir.isDirectory()) return;
  for (File file = dir.openNextFile(); file && romCount < kMaxRoms; file = dir.openNextFile()) {
    if (file.isDirectory()) continue;
    String name = file.name();
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    if (name.startsWith("._")) continue;
    if (extensionIs(name, ".gb") || extensionIs(name, ".gbc")) roms[romCount++] = name;
  }
  dir.close();
  Serial.printf("[rom] found %u GB/GBC ROM(s) in %s\n",
                static_cast<unsigned>(romCount), kRomDir);
}

void drawPicker() {
  display.clear();
  display.header("Puter Boy", sdReady ? "GB / GBC" : "No SD");
  auto& g = display.gfx();
  if (!sdReady) {
    g.setTextSize(2); g.setTextColor(COLOR_WARN, COLOR_BG);
    g.setCursor(24, 92); g.print("Insert a FAT32 microSD card");
    g.setCursor(24, 124); g.print("with ROMs in /roms");
    drawButton(76, 202, 216, 54, "RETRY SD", COLOR_ACCENT);
    display.footer("ROMs are not included", "BOOT: refresh");
    return;
  }
  if (romCount == 0) {
    g.setTextSize(2); g.setTextColor(COLOR_DIM, COLOR_BG);
    g.setCursor(34, 92); g.print("No .gb or .gbc ROMs");
    g.setCursor(34, 124); g.print("Copy legal dumps to /roms");
    drawButton(76, 202, 216, 54, "RESCAN", COLOR_ACCENT);
    display.footer("No ROMs are shipped", "BOOT: refresh");
    return;
  }
  const int16_t top = 58;
  const int16_t rowH = 52;
  const uint8_t first = selected > 5 ? selected - 5 : 0;
  for (uint8_t row = 0; row < 6 && first + row < romCount; ++row) {
    const uint8_t index = first + row;
    const int16_t y = top + row * rowH;
    const uint16_t bg = index == selected ? COLOR_ACCENT : COLOR_PANEL;
    g.fillRoundRect(16, y, 336, 44, 9, bg);
    g.setTextSize(2); g.setTextColor(index == selected ? COLOR_BG : COLOR_TEXT, bg);
    g.setCursor(28, y + 14); g.print(roms[index]);
  }
  display.footer("Tap a ROM to play", "BOOT: refresh");
}

void blitFrame() {
  const uint16_t* source = gameBoy.frame();
  if (!source) return;
  // The old path called Adafruit_GFX::drawRGBBitmap(), whose default
  // implementation dispatches every pixel independently. At 320x288 that
  // turns one GB frame into 92,160 QSPI transactions. Expand in PSRAM, then
  // send the whole 2x image as one SH8601 window transfer.
  static uint16_t* scaled = nullptr;
  if (!scaled) {
    scaled = static_cast<uint16_t*>(heap_caps_malloc(
        static_cast<size_t>(kScreenW) * kScreenH * sizeof(uint16_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!scaled) {
      Serial.println("[video] PSRAM framebuffer allocation failed");
      return;
    }
  }
  for (int16_t sy = 0; sy < GameBoyHost::kHeight; ++sy) {
    const uint16_t* src = source + sy * GameBoyHost::kWidth;
    uint16_t* dst0 = scaled + static_cast<size_t>(sy * 2) * kScreenW;
    uint16_t* dst1 = dst0 + kScreenW;
    for (int16_t sx = 0; sx < GameBoyHost::kWidth; ++sx) {
      const uint16_t pixel = src[sx];
      dst0[sx * 2] = pixel;
      dst0[sx * 2 + 1] = pixel;
      dst1[sx * 2] = pixel;
      dst1[sx * 2 + 1] = pixel;
    }
  }
  display.blitRgb565(kScreenX, kScreenY, scaled, kScreenW, kScreenH);
}

void drawControls() {
  auto& g = display.gfx();
  g.fillRect(0, kControlTop, LCD_WIDTH, LCD_HEIGHT - kControlTop, COLOR_BG);
  drawButton(80, 334, 56, 38, "^");
  drawButton(24, 378, 56, 38, "<");
  drawButton(80, 378, 56, 38, "v");
  drawButton(136, 378, 56, 38, ">");
  drawButton(220, 356, 56, 54, "B", COLOR_WARN);
  drawButton(292, 356, 56, 54, "A", COLOR_ACCENT);
  g.setTextSize(1); g.setTextColor(COLOR_DIM, COLOR_BG);
  g.setCursor(26, 430); g.print("BOOT: menu");
  g.setCursor(222, 430); g.print("tap screen: START");
}

void startSelected() {
  if (!sdReady || selected >= romCount) return;
  const String rom = String("/sdcard") + kRomDir + "/" + roms[selected];
  String base = roms[selected];
  const int dot = base.lastIndexOf('.');
  if (dot > 0) base = base.substring(0, dot);
  const String save = String("/sdcard") + kSaveDir + "/" + base + ".sav";
  if (!gameBoy.load(rom, save)) {
    display.message("ROM load failed", gameBoy.status().c_str(), COLOR_BAD);
    return;
  }
  playing = true;
  nextFrameUs = micros();
  display.clear();
  drawControls();
}

uint8_t gameButtonsFromTouch(uint16_t x, uint16_t y) {
  if (y < kControlTop) return GameBoyHost::kStart;
  if (y < 378 && x >= 80 && x < 136) return GameBoyHost::kUp;
  if (y >= 378 && x >= 24 && x < 80) return GameBoyHost::kLeft;
  if (y >= 378 && x >= 80 && x < 136) return GameBoyHost::kDown;
  if (y >= 378 && x >= 136 && x < 192) return GameBoyHost::kRight;
  if (x >= 220 && x < 276) return GameBoyHost::kB;
  if (x >= 292 && x < 348) return GameBoyHost::kA;
  return 0;
}

bool bootPressed() {
  return digitalRead(PIN_BOOT_BUTTON) == LOW;
}

void handlePickerTap(uint16_t x, uint16_t y) {
  if (!sdReady || romCount == 0) {
    scanRoms(); drawPicker(); return;
  }
  const int16_t top = 58;
  const int16_t rowH = 52;
  if (y >= top && y < top + 6 * rowH) {
    const uint8_t first = selected > 5 ? selected - 5 : 0;
    const uint8_t index = first + (y - top) / rowH;
    if (index < romCount) {
      if (index == selected) startSelected();
      else { selected = index; drawPicker(); }
    }
  }
}
}  // namespace

void romLauncherSetup() {
  Serial.begin(SERIAL_BAUD);
  delay(250);
  Serial.println("\n[boot] Puter Boy AMOLED");
  pinMode(PIN_BOOT_BUTTON, INPUT_PULLUP);
  display.begin();
  touch.begin();
  WaveshareAmoled::Sensors::begin();
  // Keep the board's ES8311 path alive for launcher feedback and future
  // emulator PCM output. Failure is non-fatal: a silent handheld still boots.
  if (WaveshareAmoled::Sensors::Audio::begin()) {
    WaveshareAmoled::Sensors::Audio::setVolume(70);
    WaveshareAmoled::Sensors::Audio::beep();
  }
  mountCard();
  scanRoms();
  gameBoy.begin();
  drawPicker();
  Serial.println("[rom] GB/GBC picker ready; legal ROMs only: /roms");
}

void romLauncherLoop() {
  static bool bootWasDown = false;
  const bool boot = bootPressed();
  if (boot && !bootWasDown) {
    if (playing) {
      gameBoy.stop();
      playing = false;
    }
    scanRoms();
    drawPicker();
  }
  bootWasDown = boot;

  TouchPoint point;
  uint8_t count = 0;
  const bool down = touch.read(&point, 1, count) && count > 0;
  if (!playing) {
    if (down && !touchDown) handlePickerTap(point.x, point.y);
    touchDown = down;
    delay(12);
    return;
  }

  gameBoy.setButtons(down ? gameButtonsFromTouch(point.x, point.y) : 0);
  touchDown = down;
  const uint32_t now = micros();
  if (static_cast<int32_t>(now - nextFrameUs) >= 0) {
    nextFrameUs += 16743;  // Game Boy's ~59.7 Hz cadence.
    gameBoy.runFrame();
    blitFrame();
    gameBoy.tickSave();
  }
}
