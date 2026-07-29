#include "AudioOut.h"

#include <esp_timer.h>

#if !defined(CUBE_BOY_LCD2)
#include <WaveshareAmoledSensors.h>
#endif

#include "driver/i2s_std.h"

namespace {
constexpr uint32_t kRate = 32768;        // matches GameBoyHost's gnuboy rate
constexpr uint32_t kRingSamples = 8192;  // int16 units; power of two; ~7 frames
int16_t ring[kRingSamples];
uint32_t head = 0, tail = 0;  // monotonic; masked on access; same-task FIFO
i2s_chan_handle_t tx = nullptr;
bool ready = false;
uint32_t pushed = 0, dropped = 0, underruns = 0;
int64_t queuedFrames = 0;  // stereo frames accepted by the DMA
int64_t clockStartUs = 0;
bool starved = false;
bool discard = false;
}  // namespace

bool AudioOut::begin() {
#if defined(CUBE_BOY_LCD2)
  ready = false;
  Serial.println("[audio] unavailable: LCD-2 has no onboard codec; running silent");
  return false;
#else
  tx = WaveshareAmoled::Sensors::Audio::pcmTxHandle();
  ready = (tx != nullptr);
  if (!ready) Serial.println("[audio] unavailable: no I2S TX channel; running silent");
  return ready;
#endif
}

bool AudioOut::available() { return ready; }

void AudioOut::setDiscard(bool on) { discard = on; }

void AudioOut::onSamples(void* buf, size_t len) {  // called from inside gnuboy_run
  if (!ready || discard || len == 0) return;
  const int16_t* s = static_cast<const int16_t*>(buf);
  if (len > kRingSamples) {  // pathological burst: keep only the newest ringful
    dropped += len - kRingSamples;
    s += len - kRingSamples;
    len = kRingSamples;
  }
  const uint32_t free = kRingSamples - (head - tail);
  if (len > free) {  // drop oldest so the freshest audio stays in sync
    const uint32_t drop = len - free;
    tail += drop;
    dropped += drop;
  }
  for (size_t i = 0; i < len; ++i) ring[(head + i) & (kRingSamples - 1)] = s[i];
  head += len;
  pushed += len;
}

void AudioOut::pump() {
  if (!ready || discard) return;
  while (head != tail) {
    const uint32_t idx = tail & (kRingSamples - 1);
    const uint32_t contiguous = min(head - tail, kRingSamples - idx);
    size_t wrote = 0;
    i2s_channel_write(tx, &ring[idx], contiguous * sizeof(int16_t), &wrote, 0);
    tail += wrote / sizeof(int16_t);
    queuedFrames += static_cast<int64_t>(wrote) / 4;  // stereo frame = 2x int16
    if (wrote < contiguous * sizeof(int16_t)) break;  // DMA full; retry next loop
  }
  // Underrun estimate: the DMA consumes kRate stereo frames per second of
  // wall clock. If it has consumed more than we ever queued, it starved and
  // auto_clear played silence. (There is no driver-level fill query.)
  const int64_t consumed = (esp_timer_get_time() - clockStartUs) * kRate / 1000000;
  if (queuedFrames < consumed) {
    if (!starved) {
      underruns++;
      starved = true;
    }
    queuedFrames = consumed;  // re-sync the estimate
  } else {
    starved = false;
  }
}

void AudioOut::startStream() {
  if (!ready) return;
  head = tail = 0;
  static const int16_t silence[256] = {};
  for (int i = 0; i < 6; ++i) {  // ~23 ms of silence = startup latency headroom
    size_t wrote = 0;
    i2s_channel_write(tx, silence, sizeof(silence), &wrote, 10);
  }
  clockStartUs = esp_timer_get_time();
  queuedFrames = 6 * (sizeof(silence) / 4);
  starved = false;
}

void AudioOut::stats(uint32_t& p, uint32_t& d, uint32_t& u) {
  p = pushed;
  d = dropped;
  u = underruns;
  pushed = dropped = underruns = 0;
}
