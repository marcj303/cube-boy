#include "RomLauncher.h"

#include <Preferences.h>
#if defined(CUBE_BOY_LCD2)
#include <SD.h>
#include <SPI.h>
#define CUBE_SD SD
#else
#include <SD_MMC.h>
#define CUBE_SD SD_MMC
#endif
#include <esp_heap_caps.h>
#include <esp_system.h>
// The USB PHY switch-back writes ESP32-S3 RTC registers.
// USBMode=default starts TinyUSB before setup() with every registered interface.
#if CONFIG_IDF_TARGET_ESP32S3 && CONFIG_TINYUSB_MSC_ENABLED && ARDUINO_USB_MODE
#define CUBE_USB_DRIVE 1
#include <USB.h>
#include <USBMSC.h>
#include <soc/rtc_cntl_reg.h>
#include <tusb.h>
#endif

#include "AudioOut.h"
#include "BoardConfig.h"
#include "DisplayPort.h"
#include "GameBoyHost.h"
#include "TouchInput.h"
#if !defined(CUBE_BOY_LCD2)
#include <WaveshareAmoledSensors.h>
#endif

namespace {
constexpr const char* kRomDir = "/roms";
constexpr const char* kSaveDir = "/saves";
constexpr uint8_t kMaxRoms = 96;
#if defined(CUBE_BOY_LCD2)
constexpr uint8_t kPickerRows = 5;
constexpr int16_t kScreenX = 40;
constexpr int16_t kScreenY = 36;
constexpr int16_t kScreenW = 160;
constexpr int16_t kScreenH = 144;
constexpr int16_t kControlTop = 188;
constexpr int16_t kMenuBtnX = 158, kMenuBtnY = 2, kMenuBtnW = 74, kMenuBtnH = 24;
constexpr int16_t kSettingsRowH = 36;
#else
constexpr uint8_t kPickerRows = 6;
constexpr int16_t kScreenX = 24;
constexpr int16_t kScreenY = 32;
constexpr int16_t kScreenW = 320;
constexpr int16_t kScreenH = 288;
constexpr int16_t kControlTop = 332;
constexpr int16_t kMenuBtnX = 248, kMenuBtnY = 2, kMenuBtnW = 112, kMenuBtnH = 28;
constexpr int16_t kSettingsRowH = 54;
#endif

DisplayPort display;
TouchInput touch;
GameBoyHost gameBoy;
String roms[kMaxRoms];
uint8_t romCount = 0;
uint8_t selected = 0;
uint8_t pickerPage = 0;
bool sdReady = false;
#if defined(CUBE_BOY_LCD2)
SPIClass sdSpi(LCD_SPI_HOST);
// Arduino's SD filesystem API accepts paths such as /roms, but gnuboy uses
// stdio directly. The Arduino ESP32 SD driver mounts its FAT VFS at /sd, so
// emulator ROMs and saves must use that VFS-visible prefix.
constexpr const char* kFsPrefix = "/sd";
#else
constexpr const char* kFsPrefix = "/sdcard";
#endif
bool playing = false;
bool menuOpen = false;         // pause menu over a running game
bool touchDown = false;
uint32_t nextFrameUs = 0;
String statePath;              // save-state slot for the running ROM
const char* menuStatus = nullptr;
// The picker screen on display while no game runs.
enum class PickerScreen { kList, kSettings, kHelp };
PickerScreen pickerScreen = PickerScreen::kList;
bool fastForward = false;      // uncapped emulation, sparse draws, muted audio
uint8_t soundVol = 70;         // persisted in NVS wamoledos/soundVol, 0 = off
uint8_t brightnessPct = 90;    // persisted in NVS wamoledos/brightness
uint8_t screenOffChoice = 0;   // persisted in NVS wamoledos/screenOff
bool screenDark = false;       // idle timeout set the brightness to 0

struct ScreenOffChoice {
  uint32_t ms;  // 0: never
  const char* name;
};
constexpr ScreenOffChoice kScreenOffChoices[] = {
    {2 * 60 * 1000, "2 min"},
    {5 * 60 * 1000, "5 min"},
    {0, "never"},
};
constexpr uint8_t kScreenOffChoiceCount =
    sizeof(kScreenOffChoices) / sizeof(kScreenOffChoices[0]);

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

// Clean display title: drop the extension and region/revision tags, and
// truncate to what fits a picker card at text size 2.
String romDisplayName(const String& file) {
  String n = file;
  const int slash = n.lastIndexOf('/');
  if (slash >= 0) n = n.substring(slash + 1);
  const int dot = n.lastIndexOf('.');
  if (dot > 0) n = n.substring(0, dot);
  const int par = n.indexOf(" (");
  if (par > 0) n = n.substring(0, par);
  if (n.length() > 21) n = n.substring(0, 19) + "..";
  return n;
}

String romPathPart(const String& path) {
  String part = path;
  const int slash = part.lastIndexOf('/');
  if (slash >= 0) part = part.substring(slash + 1);
  return part;
}

void scanRomDirectory(File& dir, const String& relativePrefix) {
  for (File file = dir.openNextFile(); file && romCount < kMaxRoms;
       file = dir.openNextFile()) {
    const String entry = romPathPart(file.name());
    if (entry.startsWith("._")) continue;
    if (file.isDirectory()) {
      scanRomDirectory(file, relativePrefix + entry + "/");
      continue;
    }
    if (extensionIs(entry, ".gb") || extensionIs(entry, ".gbc")) {
      roms[romCount++] = relativePrefix + entry;
    }
  }
}

void drawButton(int16_t x, int16_t y, int16_t w, int16_t h, const char* label,
                uint16_t color = COLOR_PANEL_2) {
  auto& g = display.gfx();
  g.fillRoundRect(x, y, w, h, 12, color);
  g.drawRoundRect(x, y, w, h, 12, COLOR_DIM);
  g.setTextSize(DISPLAY_TEXT_SIZE);
  g.setTextColor(COLOR_TEXT, color);
  int16_t bx, by; uint16_t bw, bh;
  g.getTextBounds(label, 0, 0, &bx, &by, &bw, &bh);
  g.setCursor(x + (w - bw) / 2, y + (h - bh) / 2 - by);
  g.print(label);
}

bool mountCard() {
#if defined(CUBE_BOY_LCD2)
  SD.end();
  pinMode(PIN_LCD_CS, OUTPUT);
  digitalWrite(PIN_LCD_CS, HIGH);
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);
  sdSpi.begin(PIN_SD_CLK, PIN_SD_D0, PIN_SD_CMD, PIN_SD_CS);
  for (uint32_t hz : {40000000UL, 20000000UL, 10000000UL}) {
    if (SD.begin(PIN_SD_CS, sdSpi, hz, "/sd")) {
      sdReady = true;
      Serial.printf("[sd] mounted type=%u size=%llu MB @%luHz\n",
                    SD.cardType(), static_cast<unsigned long long>(SD.cardSize() / (1024ULL * 1024ULL)),
                    static_cast<unsigned long>(hz));
      return true;
    }
    SD.end();
  }
#else
  CUBE_SD.end();
  pinMode(PIN_SD_CLK, INPUT_PULLUP);
  pinMode(PIN_SD_CMD, INPUT_PULLUP);
  pinMode(PIN_SD_D0, INPUT_PULLUP);
  CUBE_SD.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0);
  for (uint32_t hz : {40000000UL, 20000000UL, 10000000UL}) {
    if (CUBE_SD.begin("/sdcard", true, false, hz)) {
      sdReady = true;
      Serial.printf("[sd] mounted type=%u size=%llu MB @%luHz\n",
                    CUBE_SD.cardType(),
                    static_cast<unsigned long long>(CUBE_SD.cardSize() / (1024ULL * 1024ULL)),
                    static_cast<unsigned long>(hz));
      return true;
    }
    CUBE_SD.end();
  }
#endif
  sdReady = false;
  Serial.println("[sd] mount failed; insert a FAT32 card and retry");
  return false;
}

void scanRoms() {
  romCount = 0;
  selected = 0;
  if (!sdReady && !mountCard()) return;
  if (!CUBE_SD.exists(kRomDir)) CUBE_SD.mkdir(kRomDir);
  if (!CUBE_SD.exists(kSaveDir)) CUBE_SD.mkdir(kSaveDir);
  File dir = CUBE_SD.open(kRomDir);
  if (!dir || !dir.isDirectory()) return;
  scanRomDirectory(dir, "");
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
  pickerScreen = PickerScreen::kList;
  display.clear();
  display.header("Cube Boy");
  drawButton(kMenuBtnX, (HEADER_HEIGHT - kMenuBtnH) / 2, kMenuBtnW, kMenuBtnH, "MENU");
  auto& g = display.gfx();
  if (!sdReady) {
#if defined(CUBE_BOY_LCD2)
    g.setTextSize(1); g.setTextColor(COLOR_WARN, COLOR_BG);
    g.setCursor(18, 92); g.print("Insert a FAT32 microSD card");
    g.setCursor(18, 114); g.print("Place legal ROMs in /roms");
    drawButton(34, 164, 172, 48, "RETRY SD", COLOR_ACCENT);
#else
    g.setTextSize(DISPLAY_TEXT_SIZE); g.setTextColor(COLOR_WARN, COLOR_BG);
    g.setCursor(24, 92); g.print("Insert a FAT32 microSD card");
    g.setCursor(24, 124); g.print("with ROMs in /roms");
    drawButton(76, 202, 216, 54, "RETRY SD", COLOR_ACCENT);
#endif
    display.footer("ROMs are not included");
    return;
  }
  if (romCount == 0) {
#if defined(CUBE_BOY_LCD2)
    g.setTextSize(1); g.setTextColor(COLOR_DIM, COLOR_BG);
    g.setCursor(28, 92); g.print("No .gb or .gbc ROMs found");
    g.setCursor(28, 114); g.print("Copy legal dumps to /roms");
    drawButton(34, 164, 172, 48, "RESCAN", COLOR_ACCENT);
#else
    g.setTextSize(DISPLAY_TEXT_SIZE); g.setTextColor(COLOR_DIM, COLOR_BG);
    g.setCursor(34, 92); g.print("No .gb or .gbc ROMs");
    g.setCursor(34, 124); g.print("Copy legal dumps to /roms");
    drawButton(76, 202, 216, 54, "RESCAN", COLOR_ACCENT);
#endif
    display.footer("No ROMs are shipped");
    return;
  }
  const int16_t top = 58;
#if defined(CUBE_BOY_LCD2)
  const int16_t rowH = 38;
  const int16_t cardX = 8;
  const int16_t cardW = 224;
#else
  const int16_t rowH = 52;
  const int16_t cardX = 16;
  const int16_t cardW = 332;
#endif
  const uint8_t pages = (romCount + kPickerRows - 1) / kPickerRows;
  if (pickerPage >= pages) pickerPage = pages ? pages - 1 : 0;
  const uint8_t first = pickerPage * kPickerRows;
  for (uint8_t row = 0; row < kPickerRows && first + row < romCount; ++row) {
    const uint8_t index = first + row;
    const int16_t y = top + row * rowH;
    const bool sel = index == selected;
    const bool gbc = extensionIs(roms[index], ".gbc");
    const uint16_t bg = sel ? COLOR_ACCENT : COLOR_PANEL;
    // Card: title left, platform badge right, accented selection ring.
    g.fillRoundRect(cardX, y, cardW, rowH - 8, 7, bg);
    g.drawRoundRect(cardX, y, cardW, rowH - 8, 7, sel ? COLOR_TEXT : COLOR_PANEL_2);
#if defined(CUBE_BOY_LCD2)
    g.setTextSize(1);
#else
    g.setTextSize(DISPLAY_TEXT_SIZE);
#endif
    g.setTextColor(sel ? COLOR_BG : COLOR_TEXT, bg);
    g.setCursor(cardX + 10, y + 12);
    g.print(romDisplayName(roms[index]));
    const uint16_t pillBg = sel ? COLOR_BG : COLOR_PANEL_2;
#if defined(CUBE_BOY_LCD2)
    const int16_t pillX = 190;
#else
    const int16_t pillX = 302;
#endif
    g.fillRoundRect(pillX, y + 8, 32, 16, 5, pillBg);
    g.setTextSize(1);
    g.setTextColor(gbc ? COLOR_ACCENT : COLOR_DIM, pillBg);
    g.setCursor(gbc ? pillX + 8 : pillX + 11, y + 13);
    g.print(gbc ? "GBC" : "GB");
  }
  char games[16];
  snprintf(games, sizeof(games), "%u %s", static_cast<unsigned>(romCount),
           romCount == 1 ? "game" : "games");
  // Thin page scrollbar along the right edge.
  if (pages > 1) {
    const int16_t trackTop = top;
    const int16_t trackH = kPickerRows * rowH - 8;
#if !defined(CUBE_BOY_LCD2)
    g.fillRoundRect(354, trackTop, 6, trackH, 3, COLOR_PANEL_2);
    const int16_t thumbH = trackH / pages;
    g.fillRoundRect(354, trackTop + pickerPage * thumbH, 6, thumbH, 3, COLOR_ACCENT);
    drawButton(24, 370, 150, 36, "< PREV", pickerPage > 0 ? COLOR_PANEL_2 : COLOR_PANEL);
    drawButton(194, 370, 150, 36, "NEXT >",
               pickerPage + 1 < pages ? COLOR_PANEL_2 : COLOR_PANEL);
#else
    drawButton(8, 250, 106, 28, "< PREV", pickerPage > 0 ? COLOR_PANEL_2 : COLOR_PANEL);
    drawButton(126, 250, 106, 28, "NEXT >",
               pickerPage + 1 < pages ? COLOR_PANEL_2 : COLOR_PANEL);
#endif
    char pageInfo[24];
    snprintf(pageInfo, sizeof(pageInfo), "Page %u/%u", pickerPage + 1, pages);
    display.footer(pageInfo, games);
  } else {
    display.footer("Tap a ROM to play", games);
  }
}

void blitFrame() {
  const uint16_t* source = gameBoy.frame();
  if (!source) return;
#if defined(CUBE_BOY_LCD2)
  // The 240x320 LCD-2 has room for the native 160x144 Game Boy frame above
  // the touch controls. The ST7789 driver handles the SPI transfer directly.
  display.blitRgb565(kScreenX, kScreenY, const_cast<uint16_t*>(source),
                     GameBoyHost::kWidth, GameBoyHost::kHeight);
  return;
#else
  // Fused 2x scale + LE->BE swap into an internal DMA strip, streamed with raw
  // RAMWRC bursts (Arduino_ESP32QSPI::writeBytes DMAs straight from our
  // buffer). No PSRAM in the video path; the panel wants big-endian RGB565.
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
#endif
}

// In-game control strip. Buttons live in a table so press/release edges can
// repaint just the affected button with a high-contrast pressed style.
enum class BtnRole : uint8_t { kNeutral, kWarn, kAccent };
struct ControlBtn {
  uint8_t mask;
  int16_t x, y, w, h;
  const char* label;
  BtnRole role;
};
// Layout per the user's mockup: SEL and MENU pills in the top strip, a big
// 3x2 grid at the bottom (B/^/A over </v/>). Tapping the game image sends
// START, so there is no STA button; MENU is drawn separately (no pad mask).
constexpr ControlBtn kControls[] = {
#if defined(CUBE_BOY_LCD2)
    {GameBoyHost::kSelect, 8, 2, 70, 24, "SEL", BtnRole::kNeutral},
    {GameBoyHost::kB, 8, 188, 70, 58, "B", BtnRole::kWarn},
    {GameBoyHost::kUp, 85, 188, 70, 58, "^", BtnRole::kNeutral},
    {GameBoyHost::kA, 162, 188, 70, 58, "A", BtnRole::kAccent},
    {GameBoyHost::kLeft, 8, 252, 70, 62, "<", BtnRole::kNeutral},
    {GameBoyHost::kDown, 85, 252, 70, 62, "v", BtnRole::kNeutral},
    {GameBoyHost::kRight, 162, 252, 70, 62, ">", BtnRole::kNeutral},
#else
    {GameBoyHost::kSelect, 8, 2, 110, 28, "SEL", BtnRole::kNeutral},
    {GameBoyHost::kB, 8, 334, 112, 54, "B", BtnRole::kWarn},
    {GameBoyHost::kUp, 128, 334, 112, 54, "^", BtnRole::kNeutral},
    {GameBoyHost::kA, 248, 334, 112, 54, "A", BtnRole::kAccent},
    {GameBoyHost::kLeft, 8, 392, 112, 54, "<", BtnRole::kNeutral},
    {GameBoyHost::kDown, 128, 392, 112, 54, "v", BtnRole::kNeutral},
    {GameBoyHost::kRight, 248, 392, 112, 54, ">", BtnRole::kNeutral},
#endif
};
uint8_t shownButtons = 0;  // mask currently drawn pressed

void drawControlButton(const ControlBtn& b, bool pressed) {
  // Roles resolve at draw time so the live theme applies.
  uint16_t fill = b.role == BtnRole::kWarn ? COLOR_WARN
                : b.role == BtnRole::kAccent ? COLOR_ACCENT
                                             : COLOR_PANEL_2;
  uint16_t label = COLOR_TEXT;
  if (pressed) {  // full-contrast flash in any theme
    fill = COLOR_TEXT;
    label = COLOR_BG;
  }
  auto& g = display.gfx();
  g.fillRoundRect(b.x, b.y, b.w, b.h, 12, fill);
  g.drawRoundRect(b.x, b.y, b.w, b.h, 12, pressed ? COLOR_ACCENT : COLOR_DIM);
  g.setTextSize(2);
  g.setTextColor(label, fill);
  int16_t bx, by; uint16_t bw, bh;
  g.getTextBounds(b.label, 0, 0, &bx, &by, &bw, &bh);
  g.setCursor(b.x + (b.w - bw) / 2, b.y + (b.h - bh) / 2 - by);
  g.print(b.label);
}

void updateControlFeedback(uint8_t now) {
  const uint8_t diff = shownButtons ^ now;
  if (!diff) return;
  for (const ControlBtn& b : kControls) {
    if (diff & b.mask) drawControlButton(b, now & b.mask);
  }
  shownButtons = now;
}

void drawControls() {
  auto& g = display.gfx();
  g.fillRect(0, 0, LCD_WIDTH, 32, COLOR_BG);  // top strip: SEL / FF / MENU
  g.fillRect(0, kControlTop, LCD_WIDTH, LCD_HEIGHT - kControlTop, COLOR_BG);
  shownButtons = 0;
  for (const ControlBtn& b : kControls) drawControlButton(b, false);
  drawButton(kMenuBtnX, kMenuBtnY, kMenuBtnW, kMenuBtnH, "MENU");
  display.showBattery(16, COLOR_BG);  // center row of the 32 px top strip
  if (fastForward) {
    g.setTextSize(1);
    g.setTextColor(COLOR_WARN, COLOR_BG);
#if defined(CUBE_BOY_LCD2)
    g.setCursor(172, 12); g.print("FF");
#else
    // Centered between SEL and the battery pill.
    g.setCursor(131, 12); g.print("FF");
#endif
  }
}

void startSelected() {
  if (!sdReady || selected >= romCount) return;
  const String rom = String(kFsPrefix) + kRomDir + "/" + roms[selected];
  String base = roms[selected];
  base.replace('/', '_');
  const int dot = base.lastIndexOf('.');
  if (dot > 0) base = base.substring(0, dot);
  const String save = String(kFsPrefix) + kSaveDir + "/" + base + ".sav";
  if (!gameBoy.load(rom, save)) {
    display.message("ROM load failed", gameBoy.status().c_str(), COLOR_BAD);
    return;
  }
  statePath = String(kFsPrefix) + kSaveDir + "/" + base + ".state";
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
  if (y < 32) {
#if defined(CUBE_BOY_LCD2)
    if (x < 80) return GameBoyHost::kSelect;
#else
    if (x < 128) return GameBoyHost::kSelect;
#endif
    return 0;  // MENU zone handled on the press edge, not as a pad button
  }
  if (y < kControlTop) return GameBoyHost::kStart;  // tap the game image = START
#if defined(CUBE_BOY_LCD2)
  const uint8_t col = x < 80 ? 0 : (x < 160 ? 1 : 2);
#else
  const uint8_t col = x < 124 ? 0 : (x < 244 ? 1 : 2);
#endif
#if defined(CUBE_BOY_LCD2)
  if (y < 250) {  // top grid row: B ^ A
#else
  if (y < 392) {  // top grid row: B ^ A
#endif
    return col == 0 ? GameBoyHost::kB : (col == 1 ? GameBoyHost::kUp : GameBoyHost::kA);
  }
  return col == 0 ? GameBoyHost::kLeft
                  : (col == 1 ? GameBoyHost::kDown : GameBoyHost::kRight);
}

bool touchInMenuButton(uint16_t x, uint16_t y) {
  return y < 32 && x >= kMenuBtnX;
}

bool bootPressed() {
  return digitalRead(PIN_BOOT_BUTTON) == LOW;
}

#if CUBE_USB_DRIVE
// USB drive mode exposes the SD card to the host as a mass-storage device.
// The firmware must not access the FAT filesystem while the host owns it.
// The only exit is a restart.
USBMSC usbDrive;
bool usbDriveActive = false;
volatile bool usbDriveStopped = false;

int32_t usbDriveRead(uint32_t lba, uint32_t offset, void* buffer, uint32_t bufsize) {
  const uint32_t sector = CUBE_SD.sectorSize();
  if (sector == 0 || offset != 0 || bufsize % sector != 0) return -1;
  uint8_t* data = static_cast<uint8_t*>(buffer);
  for (uint32_t i = 0; i < bufsize / sector; ++i) {
    if (!CUBE_SD.readRAW(data + i * sector, lba + i)) return -1;
  }
  return bufsize;
}

int32_t usbDriveWrite(uint32_t lba, uint32_t offset, uint8_t* buffer, uint32_t bufsize) {
  const uint32_t sector = CUBE_SD.sectorSize();
  if (sector == 0 || offset != 0 || bufsize % sector != 0) return -1;
  for (uint32_t i = 0; i < bufsize / sector; ++i) {
    if (!CUBE_SD.writeRAW(buffer + i * sector, lba + i)) return -1;
  }
  return bufsize;
}

// Runs in the TinyUSB task.
// A STOP without LoEj is a power-state change, not an eject.
bool usbDriveStartStop(uint8_t, bool start, bool loadEject) {
  if (!start && loadEject) usbDriveStopped = true;
  return true;
}

// esp_restart() and a panic reset keep the RTC-domain PHY select bits.
// With those bits set, USB Serial/JTAG has no USB pads.
void returnUsbPhyToSerialJtag() {
  CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL |
                                                 RTC_CNTL_SW_USB_PHY_SEL |
                                                 RTC_CNTL_USB_PAD_ENABLE);
}

[[noreturn]] void restartFromUsbDrive(bool connected) {
  if (connected) {
    tud_disconnect();
    delay(100);  // The host must see the disconnect before USB Serial/JTAG attaches.
  }
  returnUsbPhyToSerialJtag();
  esp_restart();
}

void enterUsbDrive() {
  if (playing || !sdReady) return;
  display.clear();
  display.header("Cube Boy", "USB drive");
  auto& g = display.gfx();
#if defined(CUBE_BOY_LCD2)
  g.setTextSize(1);
  g.setCursor(18, 92);
#else
  g.setTextSize(DISPLAY_TEXT_SIZE);
  g.setCursor(24, 92);
#endif
  g.setTextColor(COLOR_TEXT, COLOR_BG);
  g.print("Copy ROMs to /roms");
  display.footer("Eject before BOOT");

  usbDrive.vendorID("CubeBoy");
  usbDrive.productID("SD card");
  usbDrive.productRevision("1.0");
  usbDrive.onRead(usbDriveRead);
  usbDrive.onWrite(usbDriveWrite);
  usbDrive.onStartStop(usbDriveStartStop);
  usbDrive.mediaPresent(true);
  if (!usbDrive.begin(CUBE_SD.numSectors(), CUBE_SD.sectorSize())) {
    Serial.println("[usb] drive setup failed");
    drawPicker();
    return;
  }
  Serial.println("[usb] drive mode; the serial console stops until restart");
  Serial.flush();
  USB.productName("Cube Boy SD");
  if (!USB.begin()) restartFromUsbDrive(false);
  usbDriveActive = true;
}

// A BOOT press and release, or a SCSI STOP from the host, restarts the board.
void handleUsbDrive() {
  static bool bootReleased = false;  // The entry hold must end first.
  static bool bootDown = false;
  static uint32_t bootDownAtMs = 0;
  constexpr uint32_t kBootDebounceMs = 30;
  const bool boot = bootPressed();
  const uint32_t nowMs = millis();
  if (boot && bootReleased && !bootDown) bootDownAtMs = nowMs;
  if (!boot && bootDown && nowMs - bootDownAtMs >= kBootDebounceMs) usbDriveStopped = true;
  if (!boot) bootReleased = true;
  bootDown = boot && bootReleased;
  if (usbDriveStopped) {
    delay(200);  // Lets TinyUSB send the status for the STOP command.
    restartFromUsbDrive(true);
  }
  delay(10);
}
#endif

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
#if defined(CUBE_BOY_LCD2)
  // The LCD-2 has no onboard codec or speaker.
  return;
#else
  WaveshareAmoled::Sensors::Audio::setVolume(soundVol);
#endif
}

void savePrefU8(const char* key, uint8_t value) {
  Preferences prefs;
  prefs.begin("wamoledos", false);
  prefs.putUChar(key, value);
  prefs.end();
}

void nextTheme() {
  theme::applyTheme((theme::currentTheme() + 1) % theme::kThemeCount);
  savePrefU8("theme", theme::currentTheme());
}

void applyBrightness() {
  display.setBrightness(brightnessPct * 255 / 100);
}

// Returns false on a board with an on/off backlight.
bool stepBrightness(bool up) {
#if defined(CUBE_BOY_LCD2)
  (void)up;
  return false;
#else
  if (up) {
    brightnessPct = brightnessPct > 90 ? 100 : brightnessPct + 10;
  } else {
    brightnessPct = brightnessPct < 20 ? 10 : brightnessPct - 10;
  }
  savePrefU8("brightness", brightnessPct);
  applyBrightness();
  return true;
#endif
}

void nextScreenOff() {
  screenOffChoice = (screenOffChoice + 1) % kScreenOffChoiceCount;
  savePrefU8("screenOff", screenOffChoice);
}

void formatScreenOffRow(char* buf, size_t len) {
  snprintf(buf, len, "Screen off: %s", kScreenOffChoices[screenOffChoice].name);
}

void formatBrightnessRow(char* buf, size_t len) {
#if defined(CUBE_BOY_LCD2)
  snprintf(buf, len, "Brightness: fixed");
#else
  snprintf(buf, len, "-  Brightness %u%%  +", brightnessPct);
#endif
}

constexpr const char* kNoAudioStatus = "No audio";

// Returns false on a board without audio.
bool stepVolume(bool up) {
#if defined(CUBE_BOY_LCD2)
  (void)up;
  return false;
#else
  if (up) {
    soundVol = soundVol > 90 ? 100 : soundVol + 10;
  } else {
    soundVol = soundVol < 10 ? 0 : soundVol - 10;
  }
  savePrefU8("soundVol", soundVol);
  applyVolume();
  WaveshareAmoled::Sensors::Audio::beep();
  return true;
#endif
}

void formatVolumeRow(char* buf, size_t len) {
#if defined(CUBE_BOY_LCD2)
  snprintf(buf, len, "Audio unavailable");
#else
  if (soundVol == 0) {
    snprintf(buf, len, "-   Volume off   +");
  } else {
    snprintf(buf, len, "-   Volume %u%%   +", soundVol);
  }
#endif
}

void formatThemeRow(char* buf, size_t len) {
  snprintf(buf, len, "Theme: %s", theme::themeName(theme::currentTheme()));
}

constexpr int16_t kMenuTop = 58;
#if defined(CUBE_BOY_LCD2)
constexpr int16_t kMenuRowH = 36;
#else
constexpr int16_t kMenuRowH = 52;
#endif
constexpr uint8_t kMenuRows = 7;

void drawMenuRows(const char* const* rows, uint8_t count, int16_t rowH, int16_t cardH) {
  auto& g = display.gfx();
  for (uint8_t row = 0; row < count; ++row) {
    const int16_t y = kMenuTop + row * rowH;
    g.fillRoundRect(8, y, LCD_WIDTH - 16, cardH, 7, COLOR_PANEL);
    g.setTextSize(DISPLAY_TEXT_SIZE);
    g.setTextColor(COLOR_TEXT, COLOR_PANEL);
    g.setCursor(16, y + (cardH - 8 * DISPLAY_TEXT_SIZE) / 2);
    g.print(rows[row]);
  }
}

// Returns the menu row under y, or -1.
int menuRowAt(uint16_t y, uint8_t count, int16_t rowH) {
  if (y < kMenuTop || y >= kMenuTop + count * rowH) return -1;
  return (y - kMenuTop) / rowH;
}

void drawPauseMenu() {
  display.clear();
  // Status lives in the header's right slot; a bottom footer would collide
  // with the rows.
  display.header("Paused", menuStatus ? menuStatus : "BOOT: back");
  char volRow[28];
  formatVolumeRow(volRow, sizeof(volRow));
  char themeRow[28];
  formatThemeRow(themeRow, sizeof(themeRow));
  const char* rows[kMenuRows] = {
      "Resume",
      "Save state",
      "Load state",
      volRow,
      fastForward ? "Fast forward: on" : "Fast forward: off",
      themeRow,
      "Exit to ROM list",
  };
  drawMenuRows(rows, kMenuRows, kMenuRowH, kMenuRowH - 3);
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
  switch (menuRowAt(y, kMenuRows, kMenuRowH)) {
    case 0:
      closeMenuResume();
      break;
    case 1:
      menuStatus = gameBoy.saveState(statePath.c_str()) ? "Saved" : "Save error";
      drawPauseMenu();
      break;
    case 2:
      if (gameBoy.loadState(statePath.c_str())) {
        closeMenuResume();
      } else {
        menuStatus = "No state";
        drawPauseMenu();
      }
      break;
    case 3:
      if (!stepVolume(x >= LCD_WIDTH / 2)) menuStatus = kNoAudioStatus;
      drawPauseMenu();
      break;
    case 4:
      setFastForward(!fastForward);
      drawPauseMenu();
      break;
    case 5:
      nextTheme();
      drawPauseMenu();  // live preview; picker and game chrome follow on redraw
      break;
    case 6:
      exitToPicker();
      break;
  }
}

// ---- Picker settings (MENU pill in the ROM picker) -------------------------

constexpr uint8_t kSettingsRows = 7;

void drawSettings() {
  pickerScreen = PickerScreen::kSettings;
  display.clear();
  display.header("Settings", menuStatus ? menuStatus : "BOOT: back");
  char volRow[28];
  formatVolumeRow(volRow, sizeof(volRow));
  char brightRow[28];
  formatBrightnessRow(brightRow, sizeof(brightRow));
  char themeRow[28];
  formatThemeRow(themeRow, sizeof(themeRow));
  char screenOffRow[28];
  formatScreenOffRow(screenOffRow, sizeof(screenOffRow));
  const char* rows[kSettingsRows] = {
      volRow,           brightRow, themeRow, screenOffRow,
      "USB drive mode", "Help",    "",
  };
  constexpr int16_t kCardH = kSettingsRowH - 8;
  drawMenuRows(rows, kSettingsRows, kSettingsRowH, kCardH);
  // The Back label sits at the right end of the last card.
  auto& g = display.gfx();
  int16_t bx, by; uint16_t bw, bh;
  g.getTextBounds("Back", 0, 0, &bx, &by, &bw, &bh);
  g.setCursor(LCD_WIDTH - 16 - bw, kMenuTop + (kSettingsRows - 1) * kSettingsRowH +
                                       (kCardH - 8 * DISPLAY_TEXT_SIZE) / 2);
  g.print("Back");
}

void openSettings() {
  menuStatus = nullptr;
  drawSettings();
}

void drawHelp() {
  pickerScreen = PickerScreen::kHelp;
  struct HelpLine {
    bool heading;
    const char* text;
  };
  static const HelpLine kLines[] = {
      {true, "Picker"},
      {false, "Tap a ROM to select it"},
      {false, "Tap it again to play"},
      {false, "BOOT: rescan the card"},
#if CUBE_USB_DRIVE
      {false, "Hold BOOT 3 s: USB drive"},
#endif
      {true, "In game"},
      {false, "MENU or BOOT: pause"},
      {false, "Hold BOOT 3 s: quit"},
      {false, "Tap the game: START"},
  };
#if defined(CUBE_BOY_LCD2)
  constexpr int16_t kLineH = 22, kHeadingX = 8, kItemX = 16;
#else
  constexpr int16_t kLineH = 36, kHeadingX = 24, kItemX = 40;
#endif
  constexpr int16_t kTop = HEADER_HEIGHT + 20;
  display.clear();
  display.header("Help");
  auto& g = display.gfx();
  g.setTextSize(DISPLAY_TEXT_SIZE);
  int16_t y = kTop;
  for (const HelpLine& line : kLines) {
    if (line.heading && y > kTop) y += kLineH / 2;  // Gap between the sections.
    g.setTextColor(line.heading ? COLOR_ACCENT : COLOR_TEXT, COLOR_BG);
    g.setCursor(line.heading ? kHeadingX : kItemX, y);
    g.print(line.text);
    y += kLineH;
  }
  display.footer("Tap to go back");
}

void handleSettingsTap(uint16_t x, uint16_t y) {
  switch (menuRowAt(y, kSettingsRows, kSettingsRowH)) {
    case 0:
      if (!stepVolume(x >= LCD_WIDTH / 2)) menuStatus = kNoAudioStatus;
      drawSettings();
      break;
    case 1:
      if (!stepBrightness(x >= LCD_WIDTH / 2)) menuStatus = "Brightness fixed on LCD-2";
      drawSettings();
      break;
    case 2:
      nextTheme();
      drawSettings();
      break;
    case 3:
      nextScreenOff();
      drawSettings();
      break;
    case 4:
#if CUBE_USB_DRIVE
      if (sdReady) {
        enterUsbDrive();
        break;
      }
      menuStatus = "No SD card";
#else
      menuStatus = "No USB drive on LCD-2";
#endif
      drawSettings();
      break;
    case 5:
      drawHelp();
      break;
    case 6:
      drawPicker();
      break;
  }
}

#if !defined(CUBE_BOY_LCD2)
// Flushes the battery save and unmounts the card before the PMU cuts power.
// The board restarts if power is still on 1 s after the shutdown command.
void powerOffNow() {
  if (!WaveshareAmoled::Sensors::Battery::available()) {
    Serial.println("[power] no PMU, power-off skipped");
    return;
  }
  gameBoy.stop();
  CUBE_SD.end();
  Serial.println("[power] idle power-off");
  Serial.flush();
  delay(100);  // The host reads the USB CDC data after flush() returns.
  WaveshareAmoled::Sensors::Battery::powerOff();
  delay(1000);
  Serial.println("[power] power-off FAILED, restarting");
  Serial.flush();
  esp_restart();
}
#endif

// Serial debug console for bench verification: launch ROMs and pulse Game Boy
// buttons without touching the screen. Digits start a ROM by index, 'q' quits
// to the picker, 'i' lists state, 'm' toggles the pause menu, 'S'/'L' save and
// load the state slot, and w/a/s/d/j/k/g/h pulse
// up/left/down/right/B/A/SELECT/START for 150 ms.
uint8_t injectMask = 0;
uint32_t injectUntilMs = 0;
bool touchDebug = false;  // 'T' serial key: dump raw poll results

void handleSerialConsole() {
  // A Linux host tty echoes the queued board output back until the opener
  // sets raw mode. Input in the first 250 ms after a host connects is dropped.
  // The guard covers the first open after the board connects.
  static bool hostWasConnected = false;
  static uint32_t ignoreUntilMs = 0;
  static uint32_t droppedBytes = 0;
  const bool hostConnected = static_cast<bool>(Serial);
  if (hostConnected && !hostWasConnected) ignoreUntilMs = millis() + 250;
  hostWasConnected = hostConnected;
  const bool ignoring = static_cast<int32_t>(millis() - ignoreUntilMs) < 0;
  if (!ignoring && droppedBytes) {
    Serial.printf("[console] dropped %lu bytes after host connect\n",
                  static_cast<unsigned long>(droppedBytes));
    droppedBytes = 0;
  }
  while (Serial.available()) {
    const int c = Serial.read();
    if (ignoring) {
      ++droppedBytes;
      continue;
    }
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
    } else if (c == 'T') {
      touchDebug = !touchDebug;
      Serial.printf("[dbg] touchDebug=%d\n", touchDebug);
    } else if (c == 'R') {
      Serial.println("[dbg] restarting");
      Serial.flush();
      esp_restart();
#if !defined(CUBE_BOY_LCD2)
    } else if (c == 0x10) {
      // Ctrl-P. The firmware never prints it, so a host tty echo cannot send it.
      powerOffNow();
#endif
    } else if (c == 'm') {
      if (playing) {
        if (menuOpen) closeMenuResume(); else openPauseMenu();
      }
    } else if (c == 'f') {
      if (playing) {
        setFastForward(!fastForward);
        Serial.printf("[dbg] fastForward=%d\n", fastForward);
      }
    } else if (c == 't') {
      nextTheme();
      Serial.printf("[dbg] theme=%s\n", theme::themeName(theme::currentTheme()));
      if (menuOpen) {
        drawPauseMenu();
      } else if (playing) {
        display.clear();
        drawControls();
        blitFrame();
      } else if (pickerScreen == PickerScreen::kSettings) {
        drawSettings();
      } else if (pickerScreen == PickerScreen::kHelp) {
        drawHelp();
      } else {
        drawPicker();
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
  if (pickerScreen == PickerScreen::kSettings) {
    handleSettingsTap(x, y);
    return;
  }
  if (pickerScreen == PickerScreen::kHelp) {
    openSettings();
    return;
  }
  const int16_t top = 58;
  if (y < top && x >= kMenuBtnX) {
    openSettings();
    return;
  }
  if (!sdReady || romCount == 0) {
    scanRoms(); drawPicker(); return;
  }
#if defined(CUBE_BOY_LCD2)
  const int16_t rowH = 38;
#else
  const int16_t rowH = 52;
#endif
  if (y >= top && y < top + kPickerRows * rowH) {
    const uint8_t index = pickerPage * kPickerRows + (y - top) / rowH;
    if (index < romCount) {
      if (index == selected) startSelected();
      else { selected = index; drawPicker(); }
    }
    return;
  }
#if defined(CUBE_BOY_LCD2)
  if (y >= 248 && y < 280) {
#else
  if (y >= 370 && y < 406) {
#endif
    const uint8_t pages = (romCount + kPickerRows - 1) / kPickerRows;
    if (x < LCD_WIDTH / 2) {
      if (pickerPage > 0) { pickerPage--; drawPicker(); }
    } else if (pickerPage + 1 < pages) {
      pickerPage++;
      drawPicker();
    }
  }
}
}  // namespace

void romLauncherSetup() {
#if CUBE_USB_DRIVE
  returnUsbPhyToSerialJtag();  // Recovers the console after a crash in drive mode.
#endif
  Serial.begin(SERIAL_BAUD);
  delay(250);
  Serial.printf("\n[boot] Cube Boy %s\n", BOARD_NAME);
  pinMode(PIN_BOOT_BUTTON, INPUT_PULLUP);
  {
    // Theme must be live before the first pixel (display.begin clears to bg).
    Preferences prefs;
    prefs.begin("wamoledos", true);
    theme::applyTheme(prefs.getUChar("theme", 0));
    prefs.end();
  }
  const bool displayReady = display.begin();
  Serial.printf("[display] %s %ux%u rotation=%u spi=%ldHz\n",
                displayReady ? "ready" : "FAILED",
                static_cast<unsigned>(LCD_WIDTH),
                static_cast<unsigned>(LCD_HEIGHT),
                static_cast<unsigned>(LCD_ROTATION),
#if defined(CUBE_BOY_LCD2)
                static_cast<long>(LCD_SPI_HZ)
#else
                static_cast<long>(AMOLED_QSPI_HZ)
#endif
  );
  const bool touchReady = touch.begin();
  Serial.printf("[touch] service=%s\n", touchReady ? "ready" : "FAILED");
#if !defined(CUBE_BOY_LCD2)
  WaveshareAmoled::Sensors::begin();
#endif
  {
    Preferences prefs;
    prefs.begin("wamoledos", false);
    soundVol = prefs.getUChar("soundVol", 70);
    if (soundVol > 100) soundVol = 100;
    // A soundMute key set to true becomes volume 0.
    // The soundMute key is then deleted.
    if (prefs.isKey("soundMute")) {
      if (prefs.getBool("soundMute", false)) {
        soundVol = 0;
        prefs.putUChar("soundVol", 0);
      }
      prefs.remove("soundMute");
    }
    brightnessPct = prefs.getUChar("brightness", 90);
    if (brightnessPct < 10 || brightnessPct > 100) brightnessPct = 90;
    screenOffChoice = prefs.getUChar("screenOff", 0);
    if (screenOffChoice >= kScreenOffChoiceCount) screenOffChoice = 0;
    prefs.end();
  }
  applyBrightness();
#if !defined(CUBE_BOY_LCD2)
  // Bring up the ES8311 path at gnuboy's exact rate. Failure is non-fatal.
  if (WaveshareAmoled::Sensors::Audio::begin(32768)) {
    applyVolume();
    if (soundVol > 0) WaveshareAmoled::Sensors::Audio::beep();
  } else {
    Serial.println("[audio] ES8311 init failed; running silent");
  }
#else
  Serial.println("[audio] unavailable: LCD-2 has no onboard codec; running silent");
#endif
  AudioOut::begin();
  mountCard();
  scanRoms();
  const bool emulatorReady = gameBoy.begin();
  Serial.printf("[emu] %s heap=%u psram=%u\n",
                emulatorReady ? "ready" : "FAILED",
                static_cast<unsigned>(ESP.getFreeHeap()),
                static_cast<unsigned>(ESP.getFreePsram()));
  drawPicker();
  Serial.println("[rom] GB/GBC picker ready; legal ROMs only: /roms");
}

void romLauncherLoop() {
#if CUBE_USB_DRIVE
  if (usbDriveActive) {
    handleUsbDrive();
    return;
  }
#endif
  handleSerialConsole();

  // BOOT button state machine. During gameplay a short press (released before
  // the hold threshold) toggles the pause menu; holding for 3 s flushes the
  // SRAM save and returns to the picker. A short press can therefore never
  // exit a game. In the picker a short press keeps its old meaning: rescan.
  // A 3 s hold in the picker enters USB drive mode.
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
  if (boot && screenDark) bootConsumed = true;  // The wake press has no other action.
  if (boot && !bootConsumed && playing && bootNowMs - bootDownAtMs >= kBootHoldExitMs) {
    bootConsumed = true;  // swallow the eventual release
    exitToPicker();
  }
#if CUBE_USB_DRIVE
  if (boot && !bootConsumed && !playing && bootNowMs - bootDownAtMs >= kBootHoldExitMs) {
    bootConsumed = true;
    enterUsbDrive();
    if (usbDriveActive) return;  // Touch handling below can open ROM files.
  }
#endif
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
  TouchPoint points[2];
  uint8_t count = 0;
  bool down = touchDown;
  const uint32_t touchNowMs = millis();
  const bool gameActive = playing && !menuOpen;
  if (!gameActive || touchNowMs - lastTouchPollMs >= 8) {
    lastTouchPollMs = touchNowMs;
    // Gameplay reads two contacts so a face button can be chorded with a
    // direction (or a second finger can tap the screen for START).
    down = touch.read(points, gameActive ? 2 : 1, count) && count > 0;
    uint8_t mask = 0;
    if (gameActive && down) {
      for (uint8_t i = 0; i < count; ++i) {
        mask |= gameButtonsFromTouch(points[i].x, points[i].y);
      }
    }
    // Chord synthesizer. The FT3168 is self-capacitive and cannot resolve two
    // simultaneous touches: with two fingers down it rapidly alternates
    // single-point reports between the contacts (with n=0 gaps). Fuse that
    // signature by holding each button for a short window after its last
    // report, so alternation reads as a chord. A lone button still releases
    // instantly on the first empty report, keeping single-press feel crisp.
    constexpr uint32_t kChordHoldMs = 100;
    static uint32_t btnSeenMs[8] = {};
    if (!gameActive) {
      memset(btnSeenMs, 0, sizeof(btnSeenMs));
      touchMask = 0;
    } else {
      for (uint8_t b = 0; b < 8; ++b) {
        if (mask & (1u << b)) btnSeenMs[b] = touchNowMs;
      }
      uint8_t fused = 0;
      for (uint8_t b = 0; b < 8; ++b) {
        if (btnSeenMs[b] && touchNowMs - btnSeenMs[b] <= kChordHoldMs) fused |= 1u << b;
      }
      if (!down && (fused & (fused - 1)) == 0) {
        fused = 0;  // single button + empty report = real release, no decay tail
        memset(btnSeenMs, 0, sizeof(btnSeenMs));
      }
      // Impossible on real hardware and produced here only by finger slides:
      // for opposing directions keep the most recent.
      if ((fused & (GameBoyHost::kLeft | GameBoyHost::kRight)) ==
          (GameBoyHost::kLeft | GameBoyHost::kRight)) {
        fused &= btnSeenMs[0] > btnSeenMs[1] ? ~GameBoyHost::kLeft : ~GameBoyHost::kRight;
      }
      if ((fused & (GameBoyHost::kUp | GameBoyHost::kDown)) ==
          (GameBoyHost::kUp | GameBoyHost::kDown)) {
        fused &= btnSeenMs[2] > btnSeenMs[3] ? ~GameBoyHost::kDown : ~GameBoyHost::kUp;
      }
      touchMask = fused;
    }
    if (touchDebug) {
      static uint8_t lastDbgCount = 255;
      static uint8_t lastDbgMask = 255;
      if (count != lastDbgCount || mask != lastDbgMask) {
        lastDbgCount = count;
        lastDbgMask = mask;
        Serial.printf("[tdbg] n=%u p0=%u,%u p1=%u,%u raw=%02X fused=%02X\n", count,
                      count > 0 ? points[0].x : 0, count > 0 ? points[0].y : 0,
                      count > 1 ? points[1].x : 0, count > 1 ? points[1].y : 0,
                      mask, touchMask);
      }
    }
    if (gameActive && down && !touchDown) {
      for (uint8_t i = 0; i < count; ++i) {
        if (touchInMenuButton(points[i].x, points[i].y)) {
          openPauseMenu();
          touchMask = 0;
          touchDown = true;  // swallow this press so it can't also menu-tap
          break;
        }
      }
    }
  }

  // A static AMOLED image burns in. Gameplay never blanks the screen.
  static uint32_t lastInputMs = 0;
  const uint32_t idleNowMs = millis();
  const uint32_t screenOffMs = kScreenOffChoices[screenOffChoice].ms;
  bool pwr = false;
#if !defined(CUBE_BOY_LCD2)
  // The PWR read is an I2C transaction.
  static uint32_t lastPwrPollMs = 0;
  if (screenDark && idleNowMs - lastPwrPollMs >= 100) {
    lastPwrPollMs = idleNowMs;
    pwr = WaveshareAmoled::Sensors::Battery::pwrPressed();
  }
#endif
  const bool input = boot || down || gameActive || pwr;
  if (screenDark && input) {
    screenDark = false;
    applyBrightness();
    touchDown = down;  // The wake touch has no other action.
  }
  if (input) {
    lastInputMs = idleNowMs;
  } else if (!screenDark && screenOffMs != 0 && idleNowMs - lastInputMs >= screenOffMs) {
    screenDark = true;
    display.setBrightness(0);
#if !defined(CUBE_BOY_LCD2)
    // Drops a PWR press latched while the screen was lit.
    WaveshareAmoled::Sensors::Battery::pwrPressed();
#endif
  }
#if !defined(CUBE_BOY_LCD2)
  // USB power keeps the board on. The VBUS read is an I2C transaction.
  // A failed read reports no VBUS, so 3 reads in a row must agree.
  constexpr uint32_t kPowerOffMs = 10 * 60 * 1000;
  static uint32_t lastVbusCheckMs = 0;
  static uint8_t noVbusReads = 0;
  if (!WaveshareAmoled::Sensors::Battery::available() ||
      idleNowMs - lastInputMs < kPowerOffMs) {
    noVbusReads = 0;
  } else if (idleNowMs - lastVbusCheckMs >= 1000) {
    lastVbusCheckMs = idleNowMs;
    noVbusReads = WaveshareAmoled::Sensors::Battery::isVbusPresent() ? 0 : noVbusReads + 1;
    if (noVbusReads >= 3) powerOffNow();
  }

  // Logs the battery and refreshes the battery pill. The first pass reads at once.
  constexpr uint32_t kBatteryPollMs = 10 * 1000;
  static uint32_t lastBatteryMs = 0;
  static bool batteryPolled = false;
  if (!batteryPolled || idleNowMs - lastBatteryMs >= kBatteryPollMs) {
    batteryPolled = true;
    lastBatteryMs = idleNowMs;
    namespace Battery = WaveshareAmoled::Sensors::Battery;
    if (!Battery::available()) {
      Serial.println("[bat] unavailable");
    } else {
      const int pct = Battery::percent();
      const bool charging = Battery::isCharging();
      const bool vbus = Battery::isVbusPresent();
      Serial.printf("[bat] pct=%d mv=%u chg=%d vbus=%d\n", pct,
                    static_cast<unsigned>(Battery::voltageMv()), charging, vbus);
      // The board runs on VBUS or on the battery. A reading with neither is a failed I2C read.
      if ((pct >= 0 && pct <= 100) || vbus) display.setBattery(pct, charging);
    }
  }
#endif

  if (!playing) {
    if (down && !touchDown) handlePickerTap(points[0].x, points[0].y);
    touchDown = down;
    delay(12);
    return;
  }
  if (menuOpen) {
    if (down && !touchDown) handleMenuTap(points[0].x, points[0].y);
    touchDown = down;
    delay(12);
    return;
  }

  const uint8_t buttons = touchMask | injectMask;
  gameBoy.setButtons(buttons);
  updateControlFeedback(buttons);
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
