#include "TDeckTouch.h"

namespace {

constexpr uint16_t kRegProductId = 0x8140;  // "911"
constexpr uint16_t kRegStatus = 0x814E;     // bit 7: new data; bits 0-3: number of points
constexpr uint16_t kRegPoints = 0x814F;     // 8 bytes a point: id, x (LE), y (LE), size (LE), reserved
constexpr unsigned long kPollMs = 15;
constexpr unsigned long kStaleMs = 150;
constexpr unsigned long kProbeMs = 1000;
constexpr int kMaxProbes = 15;              // the controller can take a while after power-on

#ifndef PIN_TOUCH_INT
  #define PIN_TOUCH_INT 16
#endif

}  // namespace

void TDeckTouch::begin(TwoWire& wire) {
  _wire = &wire;
  pinMode(PIN_TOUCH_INT, INPUT);
  if (!probe(0x5D)) probe(0x14);
  _probes = 1;
  _next_probe = millis() + kProbeMs;
}

bool TDeckTouch::probe(uint8_t addr) {
  _addr = addr;
  uint8_t id[3];
  if (readRegs(kRegProductId, id, sizeof(id)) && id[0] == '9' && id[1] == '1' && id[2] == '1') return true;
  _addr = 0;
  return false;
}

bool TDeckTouch::readRegs(uint16_t reg, uint8_t* buf, size_t n) {
  _wire->beginTransmission(_addr);
  _wire->write((uint8_t)(reg >> 8));
  _wire->write((uint8_t)(reg & 0xFF));
  if (_wire->endTransmission() != 0) return false;
  if (_wire->requestFrom(_addr, (uint8_t)n) != n) return false;
  for (size_t i = 0; i < n; i++) buf[i] = _wire->read();
  return true;
}

bool TDeckTouch::writeReg(uint16_t reg, uint8_t value) {
  _wire->beginTransmission(_addr);
  _wire->write((uint8_t)(reg >> 8));
  _wire->write((uint8_t)(reg & 0xFF));
  _wire->write(value);
  return _wire->endTransmission() == 0;
}

int TDeckTouch::read(Point* points, int max) {
  if (_wire == nullptr) return 0;
  if (_addr == 0) {
    if (_probes < kMaxProbes && (long)(millis() - _next_probe) >= 0) {
      _probes++;
      _next_probe = millis() + kProbeMs;
      if (!probe(0x5D)) probe(0x14);
    }
    return 0;
  }
  if ((long)(millis() - _next_poll) >= 0) {
    _next_poll = millis() + kPollMs;
    uint8_t status;
    if (readRegs(kRegStatus, &status, 1) && (status & 0x80) != 0) {
      int n = status & 0x0F;
      if (n > 2) n = 2;
      uint8_t buf[16];
      if (n == 0 || readRegs(kRegPoints, buf, 8 * n)) {
        _count = n;
        for (int i = 0; i < n; i++) {
          _points[i].x = (int16_t)(buf[8 * i + 1] | (buf[8 * i + 2] << 8));
          _points[i].y = (int16_t)(buf[8 * i + 3] | (buf[8 * i + 4] << 8));
        }
      }
      writeReg(kRegStatus, 0);  // ready for the next report
      _last_report = millis();
    } else if (_count > 0 && millis() - _last_report > kStaleMs) {
      _count = 0;  // it reports often while touched: no report means the finger lifted
    }
  }
  const int n = _count < max ? _count : max;
  for (int i = 0; i < n; i++) points[i] = _points[i];
  return n;
}
