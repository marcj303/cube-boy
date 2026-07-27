#pragma once

#include <Arduino.h>

#include "driver/i2s_types.h"

// Bounded, non-blocking PCM path for emulator audio: the gnuboy audio
// callback pushes interleaved stereo S16 into a FIFO ring, and pump() drains
// the ring into the I2S DMA (~44 ms deep, auto-clear plays silence on
// starvation) with a zero timeout. Producer and consumer both run on
// loopTask, so the ring needs no locking; it exists to absorb the mismatch
// between per-frame bursts and DMA acceptance.
namespace AudioOut {
// Captures the I2S TX handle from the sensors HAL. Returns false when board
// audio is unavailable — callers then run silent (failure-soft).
bool begin();
bool available();
// gb_audio_cb_t shape; len is a count of int16 samples (2 per stereo frame).
// Never blocks: on a full ring the oldest samples are dropped.
void onSamples(void* buf, size_t len);
// Call every loop iteration while a game runs.
void pump();
// Discard incoming samples without counting them as drops (fast-forward:
// audio at >1x would be garbage, so it goes silent instead).
void setDiscard(bool on);
// Reset the ring and prefill the DMA with a little silence at game start so
// playback begins with latency headroom instead of an immediate underrun.
void startStream();
// Reads and resets the counters for the 1 s diagnostics line.
void stats(uint32_t& pushed, uint32_t& dropped, uint32_t& underruns);
}  // namespace AudioOut
