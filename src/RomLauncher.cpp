#include "RomLauncher.h"

#include <Preferences.h>
#include <SD_MMC.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include "AudioOut.h"
#include "BoardConfig.h"
#include "DisplayPort.h"
#include "GameBoyHost.h"
#include "TouchInput.h"
#include <WaveshareAmoledSensors.h>

namespace {
constexpr const char* kRomDir = "/roms";
constexpr const char* kSaveDir = "/saves";
constexpr uint8_t kMaxRoms = 96;
constexpr uint8_t kPickerRows = 6;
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
uint8_t pickerPage = 0;
bool sdReady = false;
bool playing = false;
bool menuOpen = false;         // pause menu over a running game
bool touchDown = false;
uint32_t nextFrameUs = 0;
String statePath;              // save-state slot for the running ROM
const char* menuStatus = nullptr;
bool fastForward = false;      // uncapped emulation, sparse draws, muted audio
uint8_t soundVol = 70;         // persisted in NVS wamoledos/soundVol
bool soundMuted = false;       // persisted in NVS wamoledos/soundMute

// Per-second frame instrumentation. All accumulators are microseconds except
// the counters; reported once per second so the serial link never becomes the
// bottleneck it is measuring.
struct PerfStats {
  uint32_t emuUs = 0, scaleUs = 0, presentUs = 0, frameUs = 0;
  uint16_t drawn = 0, skipped = 0, rebase = 0;
  uint32_t windowStartMs = 0;
};
PerfStats perf;

void reportPerf() {
  const uint32_t nowMs = millis();
  const uint32_t elapsed = nowMs - perf.windowStartMs;
  if (elapsed < 1000) return;
  const uint16_t frames = perf.drawn ? perf.drawn : 1;
  char aud[48];
  if (AudioOut::available()) {
    uint32_t p = 0, d = 0, u = 0;
    AudioOut::stats(p, d, u);
    snprintf(aud, sizeof(aud), "aud p=%lu d=%lu u=%lu",
             static_cast<unsigned long>(p), static_cast<unsigned long>(d),
             static_cast<unsigned long>(u));
  } else {
    snprintf(aud, sizeof(aud), "aud=off");
  }
  Serial.printf(
      "[perf] fps=%lu.%lu drawn=%u skip=%u reb=%u emu=%lu.%lums scale=%lu.%lums "
      "present=%lu.%lums frame=%lu.%lums %s iheap=%u\n",
      static_cast<unsigned long>((perf.drawn * 1000u) / elapsed),
      static_cast<unsigned long>(((perf.drawn * 10000u) / elapsed) % 10),
      perf.drawn, perf.skipped, perf.rebase,
      static_cast<unsigned long>(perf.emuUs / frames / 1000),
      static_cast<unsigned long>((perf.emuUs / frames / 100) % 10),
      static_cast<unsigned long>(perf.scaleUs / frames / 1000),
      static_cast<unsigned long>((perf.scaleUs / frames / 100) % 10),
      static_cast<unsigned long>(perf.presentUs / frames / 1000),
      static_cast<unsigned long>((perf.presentUs / frames / 100) % 10),
      static_cast<unsigned long>(perf.frameUs / frames / 1000),
      static_cast<unsigned long>((perf.frameUs / frames / 100) % 10),
      aud,
      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
  perf = PerfStats{};
  perf.windowStartMs = nowMs;
}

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
  // Case-insensitive alphabetical order so a large library is navigable.
  for (uint8_t i = 1; i < romCount; ++i) {
    String key = roms[i];
    String lowerKey = key;
    lowerKey.toLowerCase();
    int8_t j = i - 1;
    while (j >= 0) {
      String lowerJ = roms[j];
      lowerJ.toLowerCase();
      if (lowerJ.compareTo(lowerKey) <= 0) break;
      roms[j + 1] = roms[j];
      --j;
    }
    roms[j + 1] = key;
  }
  pickerPage = 0;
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
  const uint8_t pages = (romCount + kPickerRows - 1) / kPickerRows;
  if (pickerPage >= pages) pickerPage = pages ? pages - 1 : 0;
  const uint8_t first = pickerPage * kPickerRows;
  for (uint8_t row = 0; row < kPickerRows && first + row < romCount; ++row) {
    const uint8_t index = first + row;
    const int16_t y = top + row * rowH;
    const uint16_t bg = index == selected ? COLOR_ACCENT : COLOR_PANEL;
    g.fillRoundRect(16, y, 336, 44, 9, bg);
    g.setTextSize(2); g.setTextColor(index == selected ? COLOR_BG : COLOR_TEXT, bg);
    g.setCursor(28, y + 14); g.print(roms[index]);
  }
  if (pages > 1) {
    drawButton(24, 374, 150, 40, "< PREV", pickerPage > 0 ? COLOR_PANEL_2 : COLOR_PANEL);
    drawButton(194, 374, 150, 40, "NEXT >",
               pickerPage + 1 < pages ? COLOR_PANEL_2 : COLOR_PANEL);
    char pageInfo[24];
    snprintf(pageInfo, sizeof(pageInfo), "Page %u/%u", pickerPage + 1, pages);
    display.footer(pageInfo, "BOOT: refresh");
  } else {
    display.footer("Tap a ROM to play", "BOOT: refresh");
  }
}

void blitFrame() {
  const uint16_t* source = gameBoy.frame();
  if (!source) return;
  // Fused 2x scale + LE->BE swap into an internal DMA strip, streamed with raw
  // RAMWRC bursts (Arduino_ESP32QSPI::writeBytes DMAs straight from our
  // buffer). No PSRAM in the video path; the SH8601 wants big-endian RGB565.
  // A strip of 8 source rows = 16 display rows = 10,240 B = five full
  // 2,048-byte DMA chunks, so all 18 bursts hit the QSPI chunk size exactly.
  constexpr int16_t kStripSrcRows = 8;
  constexpr size_t kDstRowBytes = static_cast<size_t>(kScreenW) * 2;  // 640
  constexpr size_t kStripBytes = kStripSrcRows * 2 * kDstRowBytes;    // 10240
  static uint8_t* strip = nullptr;
  if (!strip) {
    strip = static_cast<uint8_t*>(heap_caps_aligned_alloc(
        16, kStripBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (!strip) {
      Serial.println("[video] internal DMA strip allocation failed");
      return;
    }
  }

  display.beginBlit(kScreenX, kScreenY, kScreenW, kScreenH);
  for (int16_t sy = 0; sy < GameBoyHost::kHeight; sy += kStripSrcRows) {
    const uint32_t scaleStart = micros();
    for (int16_t row = 0; row < kStripSrcRows; ++row) {
      const uint16_t* src = source + static_cast<size_t>(sy + row) * GameBoyHost::kWidth;
      uint32_t* dst = reinterpret_cast<uint32_t*>(strip + row * 2 * kDstRowBytes);
      for (int16_t sx = 0; sx < GameBoyHost::kWidth; ++sx) {
        const uint32_t be = __builtin_bswap16(src[sx]);
        dst[sx] = (be << 16) | be;  // two horizontally doubled big-endian pixels
      }
      memcpy(reinterpret_cast<uint8_t*>(dst) + kDstRowBytes, dst, kDstRowBytes);
    }
    const uint32_t presentStart = micros();
    display.blitBytes(strip, kStripBytes);
    perf.scaleUs += presentStart - scaleStart;
    perf.presentUs += micros() - presentStart;
  }
  display.endBlit();
}

void drawControls() {
  auto& g = display.gfx();
  g.fillRect(0, kControlTop, LCD_WIDTH, LCD_HEIGHT - kControlTop, COLOR_BG);
  drawButton(80, 334, 56, 38, "^");
  drawButton(24, 378, 56, 38, "<");
  drawButton(80, 378, 56, 38, "v");
  drawButton(136, 378, 56, 38, ">");
  drawButton(220, 346, 56, 54, "B", COLOR_WARN);
  drawButton(292, 346, 56, 54, "A", COLOR_ACCENT);
  drawButton(220, 406, 56, 30, "SEL");
  drawButton(292, 406, 56, 30, "STA");
  g.setTextSize(1); g.setTextColor(COLOR_DIM, COLOR_BG);
  g.setCursor(26, 430); g.print("BOOT: menu");
  g.setCursor(26, 440); g.print("hold 3s: quit");
  if (fastForward) {
    g.setTextColor(COLOR_WARN, COLOR_BG);
    g.setCursor(190, 435); g.print("FF");
  }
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
  statePath = String("/sdcard") + kSaveDir + "/" + base + ".state";
  playing = true;
  menuOpen = false;
  fastForward = false;
  AudioOut::setDiscard(false);
  nextFrameUs = micros();
  perf = PerfStats{};
  perf.windowStartMs = millis();
  AudioOut::startStream();
  display.clear();
  drawControls();
}

uint8_t gameButtonsFromTouch(uint16_t x, uint16_t y) {
  if (y < kControlTop) return GameBoyHost::kStart;  // tap the screen = START
  if (y < 378 && x >= 80 && x < 136) return GameBoyHost::kUp;
  if (y >= 378 && x >= 24 && x < 80) return GameBoyHost::kLeft;
  if (y >= 378 && x >= 80 && x < 136) return GameBoyHost::kDown;
  if (y >= 378 && x >= 136 && x < 192) return GameBoyHost::kRight;
  if (y < 404 && x >= 220 && x < 276) return GameBoyHost::kB;
  if (y < 404 && x >= 292 && x < 348) return GameBoyHost::kA;
  if (y >= 404 && x >= 220 && x < 276) return GameBoyHost::kSelect;
  if (y >= 404 && x >= 292 && x < 348) return GameBoyHost::kStart;
  return 0;
}

bool bootPressed() {
  return digitalRead(PIN_BOOT_BUTTON) == LOW;
}

void exitToPicker() {
  gameBoy.stop();  // flushes pending SRAM
  playing = false;
  menuOpen = false;
  fastForward = false;
  AudioOut::setDiscard(false);
  scanRoms();
  drawPicker();
}

// ---- Pause menu (BOOT short press during gameplay) -------------------------

void applyVolume() {
  WaveshareAmoled::Sensors::Audio::setVolume(soundMuted ? 0 : soundVol);
}

void saveSoundPrefs() {
  Preferences prefs;
  prefs.begin("wamoledos", false);
  prefs.putUChar("soundVol", soundVol);
  prefs.putBool("soundMute", soundMuted);
  prefs.end();
}

constexpr int16_t kMenuTop = 58;
constexpr int16_t kMenuRowH = 46;
constexpr uint8_t kMenuRows = 7;

void drawPauseMenu() {
  display.clear();
  display.header("Paused", "menu");
  auto& g = display.gfx();
  char volRow[28];
  snprintf(volRow, sizeof(volRow), "-   Volume %u%%   +", soundVol);
  const char* rows[kMenuRows] = {
      "Resume",
      "Save state",
      "Load state",
      volRow,
      soundMuted ? "Sound: muted" : "Sound: on",
      fastForward ? "Fast forward: on" : "Fast forward: off",
      "Exit to ROM list",
  };
  for (uint8_t row = 0; row < kMenuRows; ++row) {
    const int16_t y = kMenuTop + row * kMenuRowH;
    g.fillRoundRect(16, y, 336, 40, 9, COLOR_PANEL);
    g.setTextSize(2);
    g.setTextColor(COLOR_TEXT, COLOR_PANEL);
    g.setCursor(28, y + 12);
    g.print(rows[row]);
  }
  display.footer(menuStatus ? menuStatus : "Tap an option",
                 "BOOT: resume");
}

void openPauseMenu() {
  menuOpen = true;
  menuStatus = nullptr;
  drawPauseMenu();
}

void setFastForward(bool on) {
  fastForward = on;
  AudioOut::setDiscard(on);
  if (!on) AudioOut::startStream();  // resync the audio clock after silence
}

void closeMenuResume() {
  menuOpen = false;
  display.clear();
  drawControls();
  blitFrame();                // restore the paused game image
  nextFrameUs = micros();     // rebase pacing after the pause
  perf = PerfStats{};
  perf.windowStartMs = millis();
  AudioOut::startStream();    // drop stale queued audio, prefill headroom
}

void handleMenuTap(uint16_t x, uint16_t y) {
  if (y < kMenuTop || y >= kMenuTop + kMenuRows * kMenuRowH) return;
  switch ((y - kMenuTop) / kMenuRowH) {
    case 0:
      closeMenuResume();
      break;
    case 1:
      menuStatus = gameBoy.saveState(statePath.c_str()) ? "State saved"
                                                        : "State save failed";
      drawPauseMenu();
      break;
    case 2:
      if (gameBoy.loadState(statePath.c_str())) {
        closeMenuResume();
      } else {
        menuStatus = "No saved state";
        drawPauseMenu();
      }
      break;
    case 3:
      if (x < LCD_WIDTH / 2) {
        soundVol = soundVol < 10 ? 0 : soundVol - 10;
      } else {
        soundVol = soundVol > 90 ? 100 : soundVol + 10;
      }
      if (soundVol > 0) soundMuted = false;
      saveSoundPrefs();
      applyVolume();
      WaveshareAmoled::Sensors::Audio::beep();
      drawPauseMenu();
      break;
    case 4:
      soundMuted = !soundMuted;
      saveSoundPrefs();
      applyVolume();
      drawPauseMenu();
      break;
    case 5:
      setFastForward(!fastForward);
      drawPauseMenu();
      break;
    case 6:
      exitToPicker();
      break;
  }
}

// Serial debug console for bench verification: launch ROMs and pulse Game Boy
// buttons without touching the screen. Digits start a ROM by index, 'q' quits
// to the picker, 'i' lists state, 'm' toggles the pause menu, 'S'/'L' save and
// load the state slot, and w/a/s/d/j/k/g/h pulse
// up/left/down/right/B/A/SELECT/START for 150 ms.
uint8_t injectMask = 0;
uint32_t injectUntilMs = 0;

void handleSerialConsole() {
  while (Serial.available()) {
    const int c = Serial.read();
    if (c >= '0' && c <= '9') {
      if (!playing) {
        const uint8_t index = c - '0';
        if (index < romCount) {
          selected = index;
          startSelected();
        }
      }
    } else if (c == '+' || c == '-') {
      if (!playing && romCount > 0) {
        selected = (c == '+') ? (selected + 1) % romCount
                              : (selected + romCount - 1) % romCount;
        Serial.printf("[dbg] sel=%u %s\n", static_cast<unsigned>(selected),
                      roms[selected].c_str());
      }
    } else if (c == 'x') {
      if (!playing && selected < romCount) startSelected();
    } else if (c == 'q') {
      if (playing) exitToPicker();
    } else if (c == 'R') {
      Serial.println("[dbg] restarting");
      Serial.flush();
      esp_restart();
    } else if (c == 'm') {
      if (playing) {
        if (menuOpen) closeMenuResume(); else openPauseMenu();
      }
    } else if (c == 'f') {
      if (playing) {
        setFastForward(!fastForward);
        Serial.printf("[dbg] fastForward=%d\n", fastForward);
      }
    } else if (c == 'S') {
      if (playing) {
        Serial.printf("[dbg] saveState: %s\n",
                      gameBoy.saveState(statePath.c_str()) ? "ok" : "FAILED");
      }
    } else if (c == 'L') {
      if (playing) {
        Serial.printf("[dbg] loadState: %s\n",
                      gameBoy.loadState(statePath.c_str()) ? "ok" : "FAILED");
      }
    } else if (c == 'i') {
      Serial.printf("[dbg] playing=%d roms=%u sel=%u\n", playing,
                    static_cast<unsigned>(romCount), static_cast<unsigned>(selected));
      for (uint8_t i = 0; i < romCount; ++i) {
        Serial.printf("[dbg]  %u: %s\n", static_cast<unsigned>(i), roms[i].c_str());
      }
    } else {
      uint8_t m = 0;
      switch (c) {
        case 'w': m = GameBoyHost::kUp; break;
        case 'a': m = GameBoyHost::kLeft; break;
        case 's': m = GameBoyHost::kDown; break;
        case 'd': m = GameBoyHost::kRight; break;
        case 'j': m = GameBoyHost::kB; break;
        case 'k': m = GameBoyHost::kA; break;
        case 'g': m = GameBoyHost::kSelect; break;
        case 'h': m = GameBoyHost::kStart; break;
      }
      if (m) {
        injectMask = m;
        injectUntilMs = millis() + 150;
      }
    }
  }
  if (injectMask && static_cast<int32_t>(millis() - injectUntilMs) >= 0) injectMask = 0;
}

void handlePickerTap(uint16_t x, uint16_t y) {
  if (!sdReady || romCount == 0) {
    scanRoms(); drawPicker(); return;
  }
  const int16_t top = 58;
  const int16_t rowH = 52;
  if (y >= top && y < top + kPickerRows * rowH) {
    const uint8_t index = pickerPage * kPickerRows + (y - top) / rowH;
    if (index < romCount) {
      if (index == selected) startSelected();
      else { selected = index; drawPicker(); }
    }
    return;
  }
  if (y >= 374 && y < 414) {
    const uint8_t pages = (romCount + kPickerRows - 1) / kPickerRows;
    if (x < 184) {
      if (pickerPage > 0) { pickerPage--; drawPicker(); }
    } else if (pickerPage + 1 < pages) {
      pickerPage++;
      drawPicker();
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
  {
    Preferences prefs;
    prefs.begin("wamoledos", true);
    soundVol = prefs.getUChar("soundVol", 70);
    if (soundVol > 100) soundVol = 100;
    soundMuted = prefs.getBool("soundMute", false);
    prefs.end();
  }
  // Bring up the ES8311 path at gnuboy's exact rate; the same bus carries the
  // launcher beep and emulator PCM. Failure is non-fatal: a silent handheld
  // still boots, and AudioOut::begin() then leaves the audio callback unset.
  if (WaveshareAmoled::Sensors::Audio::begin(32768)) {
    applyVolume();
    if (!soundMuted) WaveshareAmoled::Sensors::Audio::beep();
  } else {
    Serial.println("[audio] ES8311 init failed; running silent");
  }
  AudioOut::begin();
  mountCard();
  scanRoms();
  gameBoy.begin();
  drawPicker();
  Serial.println("[rom] GB/GBC picker ready; legal ROMs only: /roms");
}

void romLauncherLoop() {
  handleSerialConsole();

  // BOOT button state machine. During gameplay a short press (released before
  // the hold threshold) toggles the pause menu; holding for 3 s flushes the
  // SRAM save and returns to the picker. A short press can therefore never
  // exit a game. In the picker a short press keeps its old meaning: rescan.
  static uint32_t bootDownAtMs = 0;
  static bool bootHeld = false;
  static bool bootConsumed = false;
  constexpr uint32_t kBootHoldExitMs = 3000;
  constexpr uint32_t kBootDebounceMs = 30;

  const bool boot = bootPressed();
  const uint32_t bootNowMs = millis();
  if (boot && !bootHeld) {
    bootDownAtMs = bootNowMs;
    bootConsumed = false;
  }
  if (boot && !bootConsumed && playing && bootNowMs - bootDownAtMs >= kBootHoldExitMs) {
    bootConsumed = true;  // swallow the eventual release
    exitToPicker();
  }
  if (!boot && bootHeld && !bootConsumed && bootNowMs - bootDownAtMs >= kBootDebounceMs) {
    if (playing) {
      if (menuOpen) closeMenuResume(); else openPauseMenu();
    } else {
      scanRoms();
      drawPicker();
    }
  }
  bootHeld = boot;

  // During gameplay, poll the touch controller at most every 8 ms (it is a
  // blocking I2C transaction chain) and latch the last button mask between
  // polls so held buttons stay asserted.
  static uint32_t lastTouchPollMs = 0;
  static uint8_t touchMask = 0;
  TouchPoint point;
  uint8_t count = 0;
  bool down = touchDown;
  const uint32_t touchNowMs = millis();
  const bool gameActive = playing && !menuOpen;
  if (!gameActive || touchNowMs - lastTouchPollMs >= 8) {
    lastTouchPollMs = touchNowMs;
    down = touch.read(&point, 1, count) && count > 0;
    touchMask = (gameActive && down) ? gameButtonsFromTouch(point.x, point.y) : 0;
  }
  if (!playing) {
    if (down && !touchDown) handlePickerTap(point.x, point.y);
    touchDown = down;
    delay(12);
    return;
  }
  if (menuOpen) {
    if (down && !touchDown) handleMenuTap(point.x, point.y);
    touchDown = down;
    delay(12);
    return;
  }

  gameBoy.setButtons(touchMask | injectMask);
  touchDown = down;
  AudioOut::pump();
  constexpr uint32_t kFramePeriodUs = 16743;  // Game Boy's ~59.7 Hz cadence.
  static uint8_t consecSkips = 0;
  const uint32_t now = micros();
  if (fastForward) {
    // Uncapped: emulate flat-out, draw every 6th frame, audio discarded.
    static uint8_t ffPhase = 0;
    const bool draw = (ffPhase++ % 6) == 0;
    const uint32_t t0 = micros();
    gameBoy.runFrame(draw);
    perf.emuUs += micros() - t0;
    if (draw) {
      blitFrame();
      perf.drawn++;
    } else {
      perf.skipped++;
    }
    gameBoy.tickSave();
    perf.frameUs += micros() - t0;
    nextFrameUs = micros() + kFramePeriodUs;  // clean handoff when FF ends
    reportPerf();
    return;
  }
  if (static_cast<int32_t>(now - nextFrameUs) >= 0) {
    const int32_t lag = static_cast<int32_t>(now - nextFrameUs);
    nextFrameUs += kFramePeriodUs;
    if (lag > static_cast<int32_t>(8 * kFramePeriodUs)) {
      // A long stall (SD bank page-in, save flush, ROM load): rebase instead
      // of letting the accumulator demand an unpayable frame debt.
      nextFrameUs = now + kFramePeriodUs;
      perf.rebase++;
    }
    // When behind by more than a frame, emulate without rendering (gnuboy
    // still runs the APU) for at most 2 consecutive frames so the display
    // never drops below ~20 Hz and input latency stays bounded.
    bool draw = true;
    if (lag > static_cast<int32_t>(kFramePeriodUs) && consecSkips < 2) {
      draw = false;
      consecSkips++;
      perf.skipped++;
    } else {
      consecSkips = 0;
    }
    const uint32_t emuStart = micros();
    gameBoy.runFrame(draw);
    perf.emuUs += micros() - emuStart;
    if (draw) {
      blitFrame();
      perf.drawn++;
    }
    gameBoy.tickSave();
    perf.frameUs += micros() - now;
  }
  reportPerf();
}
