#pragma once

// The LilyGo T-Deck's touch screen: a GT911 controller on I2C (address 0x5D or 0x14), shared with the
// keyboard. It is polled rather than using its interrupt line. Points are in the controller's own
// coordinates; the UI maps them to the screen (see the calibration in DeviceUI.cpp).

#include <Arduino.h>
#include <Wire.h>

class TDeckTouch {
public:
  struct Point {
    int16_t x;
    int16_t y;
  };

  void begin(TwoWire& wire);
  bool found() const { return _addr != 0; }
  // The fingers on the screen now (0 to `max`, at most 2), in the controller's coordinates.
  int read(Point* points, int max);

private:
  bool probe(uint8_t addr);
  bool readRegs(uint16_t reg, uint8_t* buf, size_t n);
  bool writeReg(uint16_t reg, uint8_t value);

  TwoWire* _wire = nullptr;
  uint8_t _addr = 0;
  int _probes = 0;
  unsigned long _next_probe = 0;
  unsigned long _next_poll = 0;
  unsigned long _last_report = 0;
  int _count = 0;
  Point _points[2] = {};
};
