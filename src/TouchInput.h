#pragma once

#include <Arduino.h>

#include "BoardConfig.h"

struct TouchPoint {
  uint16_t x = 0;
  uint16_t y = 0;
};

class TouchInput {
public:
  bool begin();
  bool read(TouchPoint* points, uint8_t maxPoints, uint8_t& pointCount);
  bool available() const { return _ready; }

  // While true, the timed fallback poll (used only until the INT line proves
  // itself) is disabled — e.g. during audio capture, when any I2C traffic on
  // the shared bus couples into the analog mic.
  void setIntFallbackSuppressed(bool suppressed) { _fallbackSuppressed = suppressed; }
  // Total INT edges seen; lets diagnostics verify a unit's INT wiring.
  uint32_t intEdges() const;

private:
  bool _ready = false;
  bool _touchActive = false;        // a touch session is in flight
  bool _intSeen = false;            // the INT line has proven itself
  bool _fallbackSuppressed = false;
  uint32_t _lastFallbackPollMs = 0;
  static constexpr uint32_t kIntFallbackPollMs = 20;
};

