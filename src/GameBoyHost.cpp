#include "GameBoyHost.h"

#include "esp_heap_caps.h"

extern "C" {
#include "emulator/gnuboy/gnuboy.h"
}

namespace {
constexpr uint32_t kSampleRate = 32000;
constexpr size_t kSoundScratchSamples = 1024;
constexpr uint32_t kSaveDebounceMs = 2000;
}

bool GameBoyHost::begin() {
  if (ready_) return true;
  frame_ = static_cast<uint16_t*>(heap_caps_malloc(
      kWidth * kHeight * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  soundScratch_ = static_cast<int16_t*>(heap_caps_malloc(
      kSoundScratchSamples * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!frame_ || !soundScratch_) {
    status_ = "Game Boy buffers unavailable";
    return false;
  }
  memset(frame_, 0, kWidth * kHeight * sizeof(uint16_t));
  // A valid mixer target is required even while emulated audio is intentionally
  // silent. Board audio remains available to the launcher through its ES8311 HAL.
  if (gnuboy_init(kSampleRate, GB_AUDIO_STEREO_S16, GB_PIXEL_565_LE, nullptr, nullptr) != 0) {
    status_ = "gnuboy initialization failed";
    return false;
  }
  gnuboy_set_framebuffer(frame_);
  gnuboy_set_soundbuffer(soundScratch_, kSoundScratchSamples);
  ready_ = true;
  status_ = "Game Boy ready";
  return true;
}

bool GameBoyHost::load(const String& romPath, const String& savePath) {
  if (!begin()) return false;
  if (loaded_) stop();
  if (romPath.isEmpty() || gnuboy_load_rom_file(romPath.c_str()) != 0) {
    status_ = "ROM load failed";
    return false;
  }
  savePath_ = savePath;
  gnuboy_reset(true);
  if (!savePath_.isEmpty()) gnuboy_load_sram(savePath_.c_str());
  loaded_ = true;
  savePending_ = false;
  status_ = "Playing " + romPath;
  return true;
}

void GameBoyHost::stop() {
  if (!loaded_) return;
  if (savePending_ && !savePath_.isEmpty()) gnuboy_save_sram(savePath_.c_str(), false);
  gnuboy_free_rom();
  loaded_ = false;
  savePending_ = false;
  status_ = "ROM closed";
}

void GameBoyHost::runFrame(bool draw) {
  if (!loaded_) return;
  gnuboy_run(draw);
  if (gnuboy_sram_dirty()) {
    savePending_ = true;
    dirtyAtMs_ = millis();
  }
}

void GameBoyHost::setButtons(uint8_t buttons) {
  if (ready_) gnuboy_set_pad(buttons);
}

void GameBoyHost::tickSave() {
  if (!savePending_ || !loaded_ || savePath_.isEmpty()) return;
  if (millis() - dirtyAtMs_ < kSaveDebounceMs) return;
  if (gnuboy_save_sram(savePath_.c_str(), false) == 0) savePending_ = false;
}
