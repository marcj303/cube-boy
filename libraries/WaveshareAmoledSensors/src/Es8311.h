#pragma once

// Minimal self-contained ES8311 codec control over I2C (Wire).
//
// Ported from Espressif's esp-adf ES8311 driver
// (components/audio_hal/driver/es8311) — same register map and clock
// coefficient table — but stripped of the esp-adf i2c_bus/board abstractions so
// it talks directly to an Arduino TwoWire bus.
//
// Assumes the standard board wiring for this AMOLED module: MCLK is supplied by
// the ESP32 I2S peripheral (FROM_MCLK_PIN), MCLK = 256 * sampleRate, codec in
// I2S slave mode, 16-bit samples, onboard analog microphone (not DMIC).

#include <Arduino.h>
#include <Wire.h>

namespace Es8311 {

// Volume percent at which the DAC sits at exactly 0 dB (REG32 = 0xBF).
// 1..kUnityVolumePercent is clean attenuation; above it is DIGITAL boost
// (up to +10 dB at 100%) that can clip content already near full scale.
// UIs should mark this point so the boost region is a choice, not a surprise.
constexpr uint8_t kUnityVolumePercent = 80;

// Probes and initializes the codec for full-duplex 16-bit audio at sampleRate.
// Returns false if the chip does not ACK on I2C (e.g. wrong board).
bool init(TwoWire& wire, uint8_t addr, uint32_t sampleRate);

// DAC (speaker) volume, 0..100. Piecewise: 0 = hard mute, 1..80% maps
// -40 dB..0 dB, 81..100% maps 0..+10 dB digital boost. 0.5 dB register steps.
void setVolume(uint8_t percent);

// ADC (microphone) gain, 0..7 in 6 dB steps (0..42 dB, REG16). Persists
// across init() so a runtime gain change survives a codec re-init.
void setMicGain(uint8_t gain);
uint8_t micGain();

void mute(bool muted);

}  // namespace Es8311
