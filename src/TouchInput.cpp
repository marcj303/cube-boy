#include "TouchInput.h"

#include <Wire.h>

#if !defined(CUBE_BOY_LCD2)
#include <Arduino_DriveBus_Library.h>
#include <memory>
#endif

namespace {
// Maps panel coordinates to UI canvas coordinates. A touch on the border
// clamps to the nearest canvas edge.
void remapTouch(int32_t rawX, int32_t rawY, uint16_t& outX, uint16_t& outY) {
  outX = static_cast<uint16_t>(constrain(rawX - UI_ORIGIN_X, 0, LCD_WIDTH - 1));
  outY = static_cast<uint16_t>(constrain(rawY - UI_ORIGIN_Y, 0, LCD_HEIGHT - 1));
}

#if !defined(CUBE_BOY_LCD2)
std::shared_ptr<Arduino_IIC_DriveBus> touchBus;
std::unique_ptr<Arduino_FT3x68> touchDevice;
volatile bool s_touchIntFlag = false;
volatile uint32_t s_touchIntCount = 0;

void IRAM_ATTR touchIntIsr() {
  s_touchIntFlag = true;
  s_touchIntCount = s_touchIntCount + 1;
}
#endif
}

bool TouchInput::begin() {
#if defined(CUBE_BOY_LCD2)
  // This is the exact direct CST816D probe/read path field-proven on the
  // Waveshare LCD-2. No reset or interrupt GPIO is wired on this revision.
  Wire.beginTransmission(TOUCH_I2C_ADDRESS);
  _ready = Wire.endTransmission() == 0;
  Serial.printf("[touch] CST816D 0x15 %s; portrait raw X/Y mapping\n",
                _ready ? "online" : "not found");
  return _ready;
#else
  touchBus =
      std::make_shared<Arduino_HWIIC>(PIN_TOUCH_SDA, PIN_TOUCH_SCL, &Wire);
  touchDevice.reset(new Arduino_FT3x68(
      touchBus, FT3168_DEVICE_ADDRESS, DRIVEBUS_DEFAULT_VALUE, PIN_TOUCH_INT));
  for (uint8_t tries = 0; tries < 5; tries++) {
    if (touchDevice->begin()) {
      touchDevice->IIC_Write_Device_State(
          touchDevice->Arduino_IIC_Touch::Device::TOUCH_POWER_MODE,
          touchDevice->Arduino_IIC_Touch::Device_Mode::TOUCH_POWER_ACTIVE);
      pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
      attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT), touchIntIsr,
                      FALLING);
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
#endif
}

bool TouchInput::read(TouchPoint* points, uint8_t maxPoints,
                      uint8_t& pointCount) {
  pointCount = 0;
  if (!_ready || !points || maxPoints == 0) return false;

#if defined(CUBE_BOY_LCD2)
  Wire.beginTransmission(TOUCH_I2C_ADDRESS);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0 ||
      Wire.requestFrom(TOUCH_I2C_ADDRESS, static_cast<uint8_t>(5)) != 5) {
    _touchActive = false;
    return false;
  }
  const uint8_t fingers = Wire.read();
  const uint8_t xh = Wire.read();
  const uint8_t xl = Wire.read();
  const uint8_t yh = Wire.read();
  const uint8_t yl = Wire.read();
  if (fingers == 0) {
    _touchActive = false;
    return false;
  }
  const uint16_t rawX = static_cast<uint16_t>(((xh & 0x0F) << 8) | xl);
  const uint16_t rawY = static_cast<uint16_t>(((yh & 0x0F) << 8) | yl);
  remapTouch(rawX, rawY, points[0].x, points[0].y);
  pointCount = 1;
  _touchActive = true;
  return true;
#else
  if (!touchDevice) return false;
  bool wantRead = _touchActive;
  if (s_touchIntFlag) {
    s_touchIntFlag = false;
    _intSeen = true;
    wantRead = true;
  }
  if (!wantRead && digitalRead(PIN_TOUCH_INT) == LOW) wantRead = true;
  if (!wantRead && !_intSeen && !_fallbackSuppressed) {
    const uint32_t nowMs = millis();
    if (nowMs - _lastFallbackPollMs >= kIntFallbackPollMs) {
      _lastFallbackPollMs = nowMs;
      wantRead = true;
    }
  }
  if (!wantRead) return false;

  const int32_t fingers = static_cast<int32_t>(touchDevice->IIC_Read_Device_Value(
      touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH_FINGER_NUMBER));
  if (fingers <= 0) {
    _touchActive = false;
    return false;
  }
  const int32_t rawX = static_cast<int32_t>(touchDevice->IIC_Read_Device_Value(
      touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_X));
  const int32_t rawY = static_cast<int32_t>(touchDevice->IIC_Read_Device_Value(
      touchDevice->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_Y));
  remapTouch(rawX, rawY, points[0].x, points[0].y);
  _touchActive = true;
  pointCount = 1;

  if (fingers >= 2 && maxPoints >= 2) {
    const int32_t raw2X =
        static_cast<int32_t>(touchDevice->IIC_Read_Device_Value(
            touchDevice->Arduino_IIC_Touch::Value_Information::
                TOUCH2_COORDINATE_X));
    const int32_t raw2Y =
        static_cast<int32_t>(touchDevice->IIC_Read_Device_Value(
            touchDevice->Arduino_IIC_Touch::Value_Information::
                TOUCH2_COORDINATE_Y));
    remapTouch(raw2X, raw2Y, points[1].x, points[1].y);
    pointCount = 2;
  }
  return true;
#endif
}

uint32_t TouchInput::intEdges() const {
#if defined(CUBE_BOY_LCD2)
  return 0;
#else
  return s_touchIntCount;
#endif
}
