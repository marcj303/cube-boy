#include "TouchInput.h"

#include <Arduino_DriveBus_Library.h>
#include <Wire.h>
#include <memory>

namespace {
std::shared_ptr<Arduino_IIC_DriveBus> touchBus;
std::unique_ptr<Arduino_FT3x68> touchDevice;

// INT edge latch. The ISR catches every FT3168 interrupt regardless of loop
// cadence, so a tap can never be missed between polls.
volatile bool s_touchIntFlag = false;
volatile uint32_t s_touchIntCount = 0;

void IRAM_ATTR touchIntIsr() {
  s_touchIntFlag = true;
  s_touchIntCount = s_touchIntCount + 1;
}

void remapTouch(int32_t rawX, int32_t rawY, uint16_t& outX, uint16_t& outY) {
  int32_t x = rawX;
  int32_t y = rawY;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x >= LCD_WIDTH) x = LCD_WIDTH - 1;
  if (y >= LCD_HEIGHT) y = LCD_HEIGHT - 1;
  outX = static_cast<uint16_t>(x);
  outY = static_cast<uint16_t>(y);
}
}

bool TouchInput::begin() {
  touchBus = std::make_shared<Arduino_HWIIC>(PIN_TOUCH_SDA, PIN_TOUCH_SCL, &Wire);
  touchDevice.reset(new Arduino_FT3x68(touchBus, FT3168_DEVICE_ADDRESS,
                                       DRIVEBUS_DEFAULT_VALUE, PIN_TOUCH_INT));
  for (uint8_t tries = 0; tries < 5; tries++) {
    if (touchDevice->begin()) {
      // ACTIVE keeps the controller at full scan rate; MONITOR (low-power)
      // degraded two-finger tracking to alternating single-point reports.
      touchDevice->IIC_Write_Device_State(touchDevice->Arduino_IIC_Touch::Device::TOUCH_POWER_MODE,
                                          touchDevice->Arduino_IIC_Touch::Device_Mode::TOUCH_POWER_ACTIVE);
      // INT-gated polling: FALLING catches both level-hold and per-report
      // pulse INT modes; the pullup keeps an open-drain line sane.
      pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
      attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT), touchIntIsr, FALLING);
      Serial.printf("[touch] FT3168 init ok id=0x%X\n",
                    static_cast<unsigned>(touchDevice->IIC_Read_Device_ID()));
      _ready = true;
      return true;
    }
    Serial.println("[touch] FT3168 init retry");
    delay(250);
  }
  Serial.println("[touch] FT3168 init failed");
  _ready = false;
  return false;
}

bool TouchInput::read(TouchPoint* points, uint8_t maxPoints, uint8_t& pointCount) {
  pointCount = 0;
  if (!_ready || !touchDevice || !points || maxPoints == 0) return false;

  // I2C-silent idle: touch the controller only while a touch session is in
  // flight or the INT line reports fresh contact. Any I2C on this shared bus
  // couples into the ES8311 analog mic — a per-loop poll puts a deterministic
  // 500 Hz comb over recordings (root-caused in the sibling repo).
  bool wantRead = _touchActive;
  if (s_touchIntFlag) {
    s_touchIntFlag = false;
    _intSeen = true;
    wantRead = true;
  }
  if (!wantRead && digitalRead(PIN_TOUCH_INT) == LOW) {
    wantRead = true;  // level backstop: INT still asserted or edge lost
  }
  if (!wantRead && !_intSeen && !_fallbackSuppressed) {
    // INT unproven on this unit: slow timed polling so touch cannot go dead.
    const uint32_t nowMs = millis();
    if (nowMs - _lastFallbackPollMs >= kIntFallbackPollMs) {
      _lastFallbackPollMs = nowMs;
      wantRead = true;
    }
  }
  if (!wantRead) return false;

  const int32_t fingers = static_cast<int32_t>(
      touchDevice->IIC_Read_Device_Value(touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH_FINGER_NUMBER));
  if (fingers <= 0) {
    _touchActive = false;
    return false;
  }

  const int32_t rawX = static_cast<int32_t>(
      touchDevice->IIC_Read_Device_Value(touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_X));
  const int32_t rawY = static_cast<int32_t>(
      touchDevice->IIC_Read_Device_Value(touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_Y));

  remapTouch(rawX, rawY, points[0].x, points[0].y);
  _touchActive = true;
  pointCount = 1;

  // Second contact (FT3168 tracks two): lets gameplay chord a face button
  // with a direction. Costs 4 extra I2C reads only while two fingers are down.
  if (fingers >= 2 && maxPoints >= 2) {
    const int32_t raw2X = static_cast<int32_t>(touchDevice->IIC_Read_Device_Value(
        touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH2_COORDINATE_X));
    const int32_t raw2Y = static_cast<int32_t>(touchDevice->IIC_Read_Device_Value(
        touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH2_COORDINATE_Y));
    remapTouch(raw2X, raw2Y, points[1].x, points[1].y);
    pointCount = 2;
  }
  return true;
}

uint32_t TouchInput::intEdges() const {
  return s_touchIntCount;
}
