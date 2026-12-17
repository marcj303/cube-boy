#include "WaveshareAmoledSensors.h"

#include <math.h>

#include <ESP_I2S.h>
#include <FS.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <esp_heap_caps.h>

#define XPOWERS_CHIP_AXP2101
#include <XPowersLib.h>

#include <SensorPCF85063.hpp>
#include <SensorQMI8658.hpp>

#include "Es8311.h"

namespace WaveshareAmoled {
namespace Sensors {

namespace {

TwoWire* g_wire = &Wire;

// Each subsystem is brought up independently; a failure leaves its flag false.
XPowersPMU g_pmu;
bool g_batteryReady = false;

SensorPCF85063 g_rtc;
bool g_rtcReady = false;

SensorQMI8658 g_imu;
bool g_imuReady = false;

void initBattery() {
  g_batteryReady = g_pmu.begin(*g_wire, kAddrAxp2101, kPinSda, kPinScl);
  if (!g_batteryReady) {
    Serial.println("[sensors] AXP2101 not found");
    return;
  }
  g_pmu.enableBattDetection();
  g_pmu.enableBattVoltageMeasure();
  g_pmu.enableVbusVoltageMeasure();
  g_pmu.enableSystemVoltageMeasure();
  // Holding PWR for this time turns the PMU off. Code n means 4 + 2n seconds.
  const uint8_t oldOffCode = g_pmu.getPowerKeyPressOffTime();
  const bool offTimeSet = g_pmu.setPowerKeyPressOffTime(XPOWERS_POWEROFF_4S);
  Serial.printf("[sensors] AXP2101 ok id=0x%X pwr-hold-off=%us->%s\n",
                static_cast<unsigned>(g_pmu.getChipID()),
                static_cast<unsigned>(4 + 2 * oldOffCode),
                offTimeSet ? "4s" : "FAILED");
  if (!g_pmu.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ)) {
    Serial.println("[sensors] AXP2101 PWR IRQ enable failed");
  }
  // Drops the PWR press that turned the board on.
  g_pmu.clearIrqStatus();
  // The PMU cuts power at this battery voltage if the firmware has not shut down.
  g_pmu.setSysPowerDownVoltage(3100);
  // Bit 3 of register 0x18 enables the fuel gauge. XPowersLib 0.3.3 has no enableGauge().
  // Battery::percent() reads the gauge.
  const int gaugeCtrl = g_pmu.readRegister(XPOWERS_AXP2101_CHARGE_GAUGE_WDT_CTRL);
  if (gaugeCtrl >= 0 && !(gaugeCtrl & 0x08)) {
    g_pmu.writeRegister(XPOWERS_AXP2101_CHARGE_GAUGE_WDT_CTRL, gaugeCtrl | 0x08);
  }
#if defined(CUBE_BOY_AMOLED206)
  // Charger policy of the Waveshare factory firmware, at half its current.
  g_pmu.setPrechargeCurr(XPOWERS_AXP2101_PRECHARGE_50MA);
  g_pmu.setChargerConstantCurr(XPOWERS_AXP2101_CHG_CUR_200MA);  // 0.5C for the 400 mAh cell
  g_pmu.setChargerTerminationCurr(XPOWERS_AXP2101_CHG_ITERM_25MA);
  g_pmu.setChargeTargetVoltage(XPOWERS_AXP2101_CHG_VOL_4V2);
#endif
}

void initRtc() {
  g_rtcReady = g_rtc.begin(*g_wire, kPinSda, kPinScl);
  Serial.printf("[sensors] PCF85063 %s\n", g_rtcReady ? "ok" : "not found");
}

void initImu() {
  g_imuReady = g_imu.begin(*g_wire, QMI8658_L_SLAVE_ADDRESS, kPinSda, kPinScl);
  if (!g_imuReady) {
    Serial.println("[sensors] QMI8658 not found");
    return;
  }
  g_imu.configAccelerometer(SensorQMI8658::ACC_RANGE_4G,
                            SensorQMI8658::ACC_ODR_125Hz,
                            SensorQMI8658::LPF_MODE_0);
  g_imu.configGyroscope(SensorQMI8658::GYR_RANGE_256DPS,
                        SensorQMI8658::GYR_ODR_112_1Hz,
                        SensorQMI8658::LPF_MODE_0);
  g_imu.enableAccelerometer();
  g_imu.enableGyroscope();
  Serial.println("[sensors] QMI8658 ok");
}

// ---- Audio state (ES8311 + I2S) ----
I2SClass g_i2s;
bool g_audioReady = false;
bool g_audioStarted = false;
uint32_t g_audioRate = 16000;
volatile bool g_recording = false;
TaskHandle_t g_recTask = nullptr;
File g_recFile;
volatile uint32_t g_recBytes = 0;
volatile bool g_recNormalize = true;
volatile bool g_recGate = true;
void (*g_quietHook)(bool) = nullptr;
volatile uint16_t g_recPeak = 0;
uint8_t* g_recSpool = nullptr;  // PSRAM take spool; null = stream fallback
size_t g_recSpoolCap = 0;
constexpr uint32_t kRecMaxSeconds = 120;  // spool cap (~3.7 MB PSRAM @ 16 kHz)

void writeWavHeader(File& f, uint32_t sampleRate, uint16_t channels,
                    uint16_t bits, uint32_t dataBytes) {
  const uint32_t byteRate = sampleRate * channels * bits / 8;
  const uint16_t blockAlign = channels * bits / 8;
  const uint32_t chunkSize = 36 + dataBytes;
  const uint32_t sub1 = 16;
  const uint16_t fmt = 1;
  f.seek(0);
  f.write(reinterpret_cast<const uint8_t*>("RIFF"), 4);
  f.write(reinterpret_cast<const uint8_t*>(&chunkSize), 4);
  f.write(reinterpret_cast<const uint8_t*>("WAVE"), 4);
  f.write(reinterpret_cast<const uint8_t*>("fmt "), 4);
  f.write(reinterpret_cast<const uint8_t*>(&sub1), 4);
  f.write(reinterpret_cast<const uint8_t*>(&fmt), 2);
  f.write(reinterpret_cast<const uint8_t*>(&channels), 2);
  f.write(reinterpret_cast<const uint8_t*>(&sampleRate), 4);
  f.write(reinterpret_cast<const uint8_t*>(&byteRate), 4);
  f.write(reinterpret_cast<const uint8_t*>(&blockAlign), 2);
  f.write(reinterpret_cast<const uint8_t*>(&bits), 2);
  f.write(reinterpret_cast<const uint8_t*>("data"), 4);
  f.write(reinterpret_cast<const uint8_t*>(&dataBytes), 4);
}

// --- Soft noise gate (downward expander) ------------------------------------
// Pauses in a voice note are where the mic chain's hiss floor is most audible.
// Classify 8 ms windows against a per-take floor estimate and ease the quiet
// ones down 12 dB, with a fast-open / slow-close gain smoother so speech
// attacks survive and word tails are not chopped. Integer-only; three linear
// passes over the PSRAM spool. Runs after capture and BEFORE normalization —
// the thresholds belong to the raw take.
constexpr size_t kGateWin = 128;          // 8 ms at 16 kHz
constexpr uint32_t kGateOpenShift = 5;    // ~2 ms attack time constant
constexpr uint32_t kGateCloseShift = 10;  // ~64 ms release time constant
constexpr int32_t kGateAttenQ15 = 8192;   // -12 dB
constexpr int32_t kGateOpenQ15 = 32768;

uint32_t meanAbs(const int16_t* p, size_t n) {
  uint32_t acc = 0;
  for (size_t i = 0; i < n; i++) {
    acc += p[i] < 0 ? static_cast<uint32_t>(-static_cast<int32_t>(p[i]))
                    : static_cast<uint32_t>(p[i]);
  }
  return acc / static_cast<uint32_t>(n);
}

void applyNoiseGate(int16_t* pcm, size_t count) {
  const size_t wins = count / kGateWin;
  if (wins < 16) {
    return;  // under ~130 ms there is no floor to estimate
  }
  // Pass 1: log2-bucketed histogram of per-window mean-abs level; the 10th
  // percentile bucket locates the floor without per-window storage.
  uint32_t hist[17] = {0};
  for (size_t w = 0; w < wins; w++) {
    const uint32_t maa = meanAbs(pcm + w * kGateWin, kGateWin);
    uint8_t b = 0;
    while (b < 16 && (1u << (b + 1)) <= maa) {
      b++;
    }
    hist[b]++;
  }
  const size_t need = wins / 10 + 1;
  size_t seen = 0;
  uint8_t floorBucket = 0;
  for (uint8_t b = 0; b <= 16; b++) {
    seen += hist[b];
    if (seen >= need) {
      floorBucket = b;
      break;
    }
  }
  // Pass 2: refine the floor as the mean of windows near that bucket.
  const uint32_t lo = (1u << floorBucket) / 2;
  const uint32_t hi = (1u << floorBucket) * 4;
  uint64_t sum = 0;
  uint32_t refined = 0;
  for (size_t w = 0; w < wins; w++) {
    const uint32_t maa = meanAbs(pcm + w * kGateWin, kGateWin);
    if (maa >= lo && maa < hi) {
      sum += maa;
      refined++;
    }
  }
  const uint32_t floorMaa =
      refined > 0 ? static_cast<uint32_t>(sum / refined) : (1u << floorBucket);
  // Open ~8 dB over the floor; +4 keeps digital near-silence from producing a
  // zero threshold that would never gate anything.
  const uint32_t threshold = (floorMaa * 5 + 1) / 2 + 4;
  // Pass 3: per-window target gain, smoothed per sample (fast up, slow down).
  int32_t g = kGateOpenQ15;
  for (size_t w = 0; w < wins; w++) {
    int16_t* win = pcm + w * kGateWin;
    const int32_t target =
        meanAbs(win, kGateWin) < threshold ? kGateAttenQ15 : kGateOpenQ15;
    for (size_t i = 0; i < kGateWin; i++) {
      g += (target - g) >> (target > g ? kGateOpenShift : kGateCloseShift);
      win[i] = static_cast<int16_t>((static_cast<int32_t>(win[i]) * g) >> 15);
    }
  }
  // The sub-window tail (<8 ms) keeps the last gain — inaudible either way.
  int16_t* tail = pcm + wins * kGateWin;
  const size_t rest = count - wins * kGateWin;
  for (size_t i = 0; i < rest; i++) {
    tail[i] = static_cast<int16_t>((static_cast<int32_t>(tail[i]) * g) >> 15);
  }
}

void recordTaskFn(void*) {
  // Read raw stereo frames and keep the left slot — never mix a mono RX
  // configuration with the shared stereo TX clocks (slot misalignment).
  int16_t stereo[1024];
  int16_t mono[512];

  // Let the analog reference/PGA and RX DMA settle before keeping samples.
  // Measured on this board (sibling repo): the bias thump decays into the
  // noise floor ~300 ms after RX starts, so drop a full 400 ms.
  size_t discardBytes =
      static_cast<size_t>(g_audioRate) * 2 * sizeof(int16_t) * 400 / 1000;
  while (discardBytes > 0 && g_recording) {
    size_t request = discardBytes;
    if (request > sizeof(stereo)) request = sizeof(stereo);
    const size_t n = g_i2s.readBytes(reinterpret_cast<char*>(stereo), request);
    if (n == 0) {
      vTaskDelay(1);
      continue;
    }
    discardBytes = n >= discardBytes ? 0 : discardBytes - n;
  }

  while (g_recording) {
    const size_t n =
        g_i2s.readBytes(reinterpret_cast<char*>(stereo), sizeof(stereo));
    if (n == 0) {
      vTaskDelay(1);
      continue;
    }
    const size_t frames = n / (2 * sizeof(int16_t));
    for (size_t i = 0; i < frames; i++) {
      mono[i] = stereo[2 * i];
      const int32_t a = mono[i] < 0 ? -mono[i] : mono[i];
      if (a > g_recPeak) g_recPeak = static_cast<uint16_t>(a);
    }
    const size_t monoBytes = frames * sizeof(int16_t);
    if (g_recSpool != nullptr) {
      const size_t remaining = g_recSpoolCap - g_recBytes;
      const size_t copyBytes = monoBytes < remaining ? monoBytes : remaining;
      if (copyBytes > 0) {
        memcpy(g_recSpool + g_recBytes, mono, copyBytes);
        g_recBytes += copyBytes;
      }
      if (copyBytes < monoBytes) {
        Serial.println("[sensors] recording stopped: PSRAM spool full");
        break;
      }
    } else {
      // Spool allocation failed at start: stream raw to SD (no DSP). Worse
      // (SD writes during capture are audible) but never loses the take.
      g_recFile.write(reinterpret_cast<uint8_t*>(mono), monoBytes);
      g_recBytes += monoBytes;
    }
  }
  g_recording = false;

  if (g_recSpool != nullptr) {
    int16_t* pcm = reinterpret_cast<int16_t*>(g_recSpool);
    const size_t count = g_recBytes / sizeof(int16_t);
    if (g_recGate) {
      applyNoiseGate(pcm, count);
    }
    // Normalize: lift the take's peak to ~-3 dBFS, capped at +18 dB so a
    // near-silent take does not become pure amplified hiss. After the gate,
    // before the SD write, so the WAV describes what will actually play.
    const uint32_t rawPeak = g_recPeak;
    if (g_recNormalize && rawPeak >= 200) {
      uint32_t gainQ15 = (23170u << 15) / rawPeak;  // target ~-3 dBFS
      if (gainQ15 > (8u << 15)) gainQ15 = 8u << 15;
      if (gainQ15 > (1u << 15)) {  // never attenuate a hot take
        for (size_t i = 0; i < count; i++) {
          // No clamp needed: |sample| * gain <= rawPeak * gain <= 23170 << 15.
          pcm[i] = static_cast<int16_t>(
              (static_cast<int32_t>(pcm[i]) * static_cast<int32_t>(gainQ15)) >>
              15);
        }
      }
    }
    // SD writes happen only now, after capture — writing during capture is
    // itself a noise source (31.25 Hz harmonic ladder, proven on this board).
    uint32_t written = 0;
    while (written < g_recBytes) {
      size_t chunk = g_recBytes - written;
      if (chunk > 32768) chunk = 32768;
      const size_t n = g_recFile.write(g_recSpool + written, chunk);
      written += n;
      if (n != chunk) {
        Serial.println("[sensors] recording SD write failed");
        break;
      }
    }
    g_recBytes = written;
  }

  writeWavHeader(g_recFile, g_audioRate, 1, 16, g_recBytes);
  g_recFile.flush();
  g_recFile.close();
  if (g_recSpool != nullptr) {
    heap_caps_free(g_recSpool);
    g_recSpool = nullptr;
    g_recSpoolCap = 0;
  }
  if (g_quietHook != nullptr) g_quietHook(false);
  g_recTask = nullptr;
  vTaskDelete(nullptr);
}

}  // namespace

void begin(TwoWire& wire) {
  g_wire = &wire;
  // Idempotent: the display/touch stack has already brought Wire up, but calling
  // again with the shared pins is harmless and covers init-order surprises.
  g_wire->begin(kPinSda, kPinScl);
  initBattery();
  initRtc();
  initImu();
}

// ---------------------------------------------------------------- Battery ---
namespace Battery {

bool available() { return g_batteryReady; }

int percent() {
  if (!g_batteryReady || !g_pmu.isBatteryConnect()) return -1;
  return g_pmu.getBatteryPercent();
}

uint16_t voltageMv() {
  if (!g_batteryReady) return 0;
  return g_pmu.getBattVoltage();
}

bool isCharging() { return g_batteryReady && g_pmu.isCharging(); }
bool isVbusPresent() { return g_batteryReady && g_pmu.isVbusIn(); }
bool isPresent() { return g_batteryReady && g_pmu.isBatteryConnect(); }

bool powerOff() {
  if (!g_batteryReady) return false;
  g_pmu.shutdown();
  return true;
}

bool pwrPressed() {
  if (!g_batteryReady) return false;
  // A failed read returns -1 and keeps the latch for the next poll.
  const int status = g_pmu.readRegister(XPOWERS_AXP2101_INTSTS2);
  if (status < 0) return false;
  if (status != 0) g_pmu.clearIrqStatus();
  return status & (XPOWERS_AXP2101_PKEY_SHORT_IRQ >> 8);
}

}  // namespace Battery

// -------------------------------------------------------------------- RTC ---
namespace Rtc {

bool available() { return g_rtcReady; }

DateTime now() {
  DateTime out;
  if (!g_rtcReady) return out;
  RTC_DateTime dt = g_rtc.getDateTime();
  out.year = dt.getYear();
  out.month = dt.getMonth();
  out.day = dt.getDay();
  out.hour = dt.getHour();
  out.minute = dt.getMinute();
  out.second = dt.getSecond();
  out.valid = true;
  return out;
}

void set(const DateTime& dt) {
  if (!g_rtcReady) return;
  g_rtc.setDateTime(
      RTC_DateTime(dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second));
}

bool formatHhMm(char* out, size_t len) {
  if (!g_rtcReady || !out || len < 6) return false;
  DateTime dt = now();
  snprintf(out, len, "%02u:%02u", dt.hour, dt.minute);
  return true;
}

}  // namespace Rtc

// -------------------------------------------------------------------- IMU ---
namespace Imu {

bool available() { return g_imuReady; }

bool readAccel(Vec3& a) {
  if (!g_imuReady) return false;
  return g_imu.getAccelerometer(a.x, a.y, a.z);
}

bool readGyro(Vec3& g) {
  if (!g_imuReady) return false;
  return g_imu.getGyroscope(g.x, g.y, g.z);
}

bool pitchRollDeg(float& pitch, float& roll) {
  Vec3 a;
  if (!readAccel(a)) return false;
  // Standard accelerometer tilt: pitch about X, roll about Y.
  pitch = atan2f(-a.x, sqrtf(a.y * a.y + a.z * a.z)) * 180.0f / PI;
  roll = atan2f(a.y, a.z) * 180.0f / PI;
  return true;
}

Orientation orientation() {
  Vec3 a;
  if (!readAccel(a)) return OrientUnknown;
  // Z dominant -> face up/down.
  if (a.z > 0.7f) return OrientFaceUp;
  if (a.z < -0.7f) return OrientFaceDown;
  // Otherwise pick the dominant in-plane axis.
  if (fabsf(a.y) >= fabsf(a.x)) {
    return a.y >= 0 ? OrientPortrait : OrientPortraitInverted;
  }
  return a.x >= 0 ? OrientLandscapeRight : OrientLandscapeLeft;
}

bool isFaceDown() { return orientation() == OrientFaceDown; }

bool isShaken(float thresholdG) {
  Vec3 a;
  if (!readAccel(a)) return false;
  float mag = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
  return mag > thresholdG;
}

}  // namespace Imu

// ------------------------------------------------------------------ Audio ---
namespace Audio {

bool available() { return g_audioReady; }

i2s_chan_handle_t pcmTxHandle() {
  return g_audioReady ? g_i2s.txChan() : nullptr;
}

bool begin(uint32_t sampleRate) {
  if (g_audioStarted && g_audioRate == sampleRate) return g_audioReady;
  if (g_audioStarted) end();
  g_audioRate = sampleRate;

  if (!Es8311::init(*g_wire, kAddrEs8311, sampleRate)) {
    Serial.println("[sensors] ES8311 not found");
    g_audioReady = false;
    return false;
  }
  // Launcher-owned device preferences. Read on every audio initialization so
  // games inherit volume/mute without each sketch needing settings plumbing.
  Preferences prefs;
  uint8_t volume = 70;
  bool muted = false;
  if (prefs.begin("wamoledos", true)) {
    volume = prefs.getUChar("soundVol", 70);
    muted = prefs.getBool("soundMute", false);
    prefs.end();
  }
  if (volume > 100) volume = 100;
  Es8311::setVolume(volume);
  Es8311::mute(muted || volume == 0);
  pinMode(kPinPaEnable, OUTPUT);
  digitalWrite(kPinPaEnable, HIGH);

  g_i2s.setPins(kPinI2sBck, kPinI2sWs, kPinI2sDout, kPinI2sDin, kPinI2sMck);
  // Stereo/both-slots always: a mono slot config on the S3 misplaces
  // alternating samples between the two physical slots (buzz).
  if (!g_i2s.begin(I2S_MODE_STD, sampleRate, I2S_DATA_BIT_WIDTH_16BIT,
                   I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.println("[sensors] I2S begin failed");
    g_audioReady = false;
    return false;
  }
  g_audioStarted = true;
  g_audioReady = true;
  Serial.printf("[sensors] ES8311 audio ok @ %uHz\n",
                static_cast<unsigned>(sampleRate));
  return true;
}

void end() {
  if (g_recording) stopRecord();
  if (g_audioStarted) {
    g_i2s.end();
    g_audioStarted = false;
  }
  digitalWrite(kPinPaEnable, LOW);
  g_audioReady = false;
}

void playTone(uint16_t freqHz, uint16_t ms) {
  if (!g_audioReady && !begin(g_audioRate)) return;
  if (freqHz == 0 || ms == 0) return;
  const uint32_t rate = g_audioRate;
  const size_t total = static_cast<uint32_t>(rate) * ms / 1000;
  const float step = 2.0f * PI * freqHz / rate;
  int16_t buf[512];  // 256 frames, duplicated into both slots
  float phase = 0;
  size_t done = 0;
  while (done < total) {
    size_t frames = total - done;
    if (frames > 256) frames = 256;
    for (size_t i = 0; i < frames; i++) {
      const int16_t s = static_cast<int16_t>(sinf(phase) * 8000.0f);
      buf[2 * i] = s;
      buf[2 * i + 1] = s;
      phase += step;
      if (phase > 2.0f * PI) phase -= 2.0f * PI;
    }
    g_i2s.write(reinterpret_cast<uint8_t*>(buf), frames * 2 * sizeof(int16_t));
    done += frames;
  }
}

void beep() { playTone(2000, 40); }

bool playWavFile(const char* path) {
  if (!g_audioReady && !begin(g_audioRate)) return false;
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) return false;
  uint8_t hdr[44];
  if (f.read(hdr, 44) != 44) {
    f.close();
    return false;
  }
  const uint32_t rate = hdr[24] | (hdr[25] << 8) | (hdr[26] << 16) |
                        (static_cast<uint32_t>(hdr[27]) << 24);
  const uint16_t channels = hdr[22] | (hdr[23] << 8);
  const bool reconfig = rate > 0 && rate != g_audioRate;
  if (reconfig) {
    g_i2s.configureTX(rate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO,
                      I2S_STD_SLOT_BOTH);
  }
  // Mono files are duplicated into both slots; native stereo passes through.
  uint8_t buf[1024];
  int16_t stereo[512];
  size_t n;
  while ((n = f.read(buf, channels >= 2 ? sizeof(buf) : sizeof(buf) / 2)) > 0) {
    if (channels >= 2) {
      g_i2s.write(buf, n);
    } else {
      const int16_t* mono = reinterpret_cast<const int16_t*>(buf);
      const size_t frames = n / sizeof(int16_t);
      for (size_t i = 0; i < frames; i++) {
        stereo[2 * i] = mono[i];
        stereo[2 * i + 1] = mono[i];
      }
      g_i2s.write(reinterpret_cast<const uint8_t*>(stereo),
                  frames * 2 * sizeof(int16_t));
    }
  }
  f.close();
  if (reconfig) {
    g_i2s.configureTX(g_audioRate, I2S_DATA_BIT_WIDTH_16BIT,
                      I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH);
  }
  return true;
}

bool startRecordWav(const char* path, uint32_t sampleRate) {
  if (g_recording) return false;
  if (!begin(sampleRate)) return false;
  g_recFile = SD_MMC.open(path, FILE_WRITE);
  if (!g_recFile) return false;
  g_recBytes = 0;
  g_recPeak = 0;
  writeWavHeader(g_recFile, sampleRate, 1, 16, 0);  // placeholder, patched on stop
  // Spool the whole take in PSRAM so gate/normalize can run and SD stays
  // untouched during capture. On failure fall back to streaming (no DSP).
  g_recSpoolCap = static_cast<size_t>(sampleRate) * sizeof(int16_t) * kRecMaxSeconds;
  g_recSpool = static_cast<uint8_t*>(
      heap_caps_malloc(g_recSpoolCap, MALLOC_CAP_SPIRAM));
  if (g_recSpool == nullptr) {
    g_recSpoolCap = 0;
    Serial.println("[sensors] no PSRAM spool; streaming raw (DSP skipped)");
  }
  if (g_quietHook != nullptr) g_quietHook(true);
  g_recording = true;
  if (xTaskCreate(recordTaskFn, "wavrec", 8192, nullptr, 1, &g_recTask) !=
      pdPASS) {
    g_recording = false;
    if (g_quietHook != nullptr) g_quietHook(false);
    if (g_recSpool != nullptr) {
      heap_caps_free(g_recSpool);
      g_recSpool = nullptr;
      g_recSpoolCap = 0;
    }
    g_recFile.close();
    return false;
  }
  return true;
}

void stopRecord() {
  if (!g_recording && g_recTask == nullptr) return;
  g_recording = false;
  while (g_recTask != nullptr) delay(5);  // task runs DSP, writes SD, closes file
}

bool isRecording() { return g_recording; }

void setVolume(uint8_t percent) { Es8311::setVolume(percent); }
void setMicGain(uint8_t gain) { Es8311::setMicGain(gain); }
uint8_t micGain() { return Es8311::micGain(); }
void setRecordNormalize(bool on) { g_recNormalize = on; }
bool recordNormalize() { return g_recNormalize; }
void setRecordGate(bool on) { g_recGate = on; }
bool recordGate() { return g_recGate; }
void setQuietCaptureHook(void (*hook)(bool active)) { g_quietHook = hook; }

}  // namespace Audio

// --------------------------------------------------------------- Chrome ---
void drawStatusChrome(Adafruit_GFX& gfx, int16_t screenW, int16_t headerH) {
  constexpr int16_t kInset = 12;
  constexpr int16_t kBodyW = 26;
  constexpr int16_t kBodyH = 14;
  constexpr int16_t kNubW = 3;
  constexpr int16_t kNubH = 6;

  const int16_t bodyX = screenW - kInset - kNubW - kBodyW;
  const int16_t bodyY = (headerH - kBodyH) / 2;

  int pct = Battery::percent();
  const bool charging = Battery::isCharging();
  const bool vbus = Battery::isVbusPresent();

  if (Battery::available()) {
    uint16_t fillColor = 0x07E0;  // green
    if (charging) {
      fillColor = 0x07FF;  // accent (cyan) while charging
    } else if (pct >= 0 && pct <= 20) {
      fillColor = 0xF800;  // red when low
    } else if (pct >= 0 && pct <= 45) {
      fillColor = 0xFD20;  // amber mid-low
    }

    gfx.drawRect(bodyX, bodyY, kBodyW, kBodyH, 0xFFFF);
    gfx.fillRect(bodyX + kBodyW, bodyY + (kBodyH - kNubH) / 2, kNubW, kNubH,
                 0xFFFF);

    if (pct >= 0) {
      int16_t innerMax = kBodyW - 4;
      int16_t w = (innerMax * pct) / 100;
      if (w > 0) gfx.fillRect(bodyX + 2, bodyY + 2, w, kBodyH - 4, fillColor);
    } else if (vbus) {
      // No battery but on USB: fill solid to signal external power.
      gfx.fillRect(bodyX + 2, bodyY + 2, kBodyW - 4, kBodyH - 4, 0x07FF);
    }
  }

  // Clock to the left of the battery glyph.
  char hhmm[6];
  if (Rtc::formatHhMm(hhmm, sizeof(hhmm))) {
    gfx.setTextSize(2);
    gfx.setTextColor(0xFFFF);  // transparent background, drawn over fresh header
    int16_t textW = 5 * 12;    // 5 glyphs * 12px at size 2
    int16_t textX = bodyX - 10 - textW;
    if (textX < 4) textX = 4;
    gfx.setCursor(textX, (headerH - 16) / 2);
    gfx.print(hhmm);
  }
}

}  // namespace Sensors
}  // namespace WaveshareAmoled
