#include "TDeckDisplay.h"

#include <esp_heap_caps.h>

#ifndef DISPLAY_ROTATION
  #define DISPLAY_ROTATION 3
#endif

#ifndef PIN_TFT_MISO
  #define PIN_TFT_MISO -1
#endif

// The T-Deck's microSD card sits on the same bus: keep it deselected.
#ifndef PIN_SDCARD_CS
  #define PIN_SDCARD_CS 39
#endif

bool TDeckDisplay::Frame::allocate() {
  const size_t bytes = (size_t)kWidth * kHeight * sizeof(uint16_t);
  buffer = static_cast<uint16_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (buffer == nullptr) return false;
  memset(buffer, 0, bytes);
  return true;
}

// The panel's bus is the same hardware SPI as the radio's (HSPI, same pins), as in ST7789LCDDisplay.
TDeckDisplay::TDeckDisplay(SPIClass& spi)
    : DisplayDriver(kWidth, kHeight), _spi(spi), _panel(&_spi, PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST),
      _isOn(false), _backlight(false), _color(0xFFFF) {}

bool TDeckDisplay::begin() {
  if (_isOn) return true;
  pinMode(PIN_SDCARD_CS, OUTPUT);
  digitalWrite(PIN_SDCARD_CS, HIGH);
#ifdef P_LORA_NSS
  pinMode(P_LORA_NSS, OUTPUT);
  digitalWrite(P_LORA_NSS, HIGH);
#endif
  _spi.begin(PIN_TFT_SCL, PIN_TFT_MISO, PIN_TFT_SDA, PIN_TFT_CS);
  _panel.init(kHeight, kWidth);  // the panel is 240x320 upright; rotated to landscape below
  _panel.setRotation(DISPLAY_ROTATION);
  _panel.setSPISpeed(40000000);
  _panel.fillScreen(0x0000);
  if (_frame.allocate()) {
    _sent = static_cast<uint16_t*>(heap_caps_malloc((size_t)kWidth * kHeight * sizeof(uint16_t),
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  _sent_valid = false;
  _isOn = true;
  setBacklight(true);
  return true;
}

Adafruit_GFX& TDeckDisplay::gfx() {
  if (_frame.ready()) return _frame;
  return _panel;
}

void TDeckDisplay::flush() {
  if (!_isOn || !_frame.ready()) return;
  const uint16_t* frame = _frame.getBuffer();
  if (_sent == nullptr) {
    _panel.drawRGBBitmap(0, 0, const_cast<uint16_t*>(frame), kWidth, kHeight);
    return;
  }
  // Send each run of changed rows as one block: a clock ticking over or a toast sends a few rows, not the
  // whole screen, which is quicker and leaves the radio's shared bus free sooner.
  const size_t row_bytes = kWidth * sizeof(uint16_t);
  int y = 0;
  _panel.startWrite();
  while (y < kHeight) {
    if (_sent_valid && memcmp(frame + y * kWidth, _sent + y * kWidth, row_bytes) == 0) {
      y++;
      continue;
    }
    const int y0 = y;
    while (y < kHeight && (!_sent_valid || memcmp(frame + y * kWidth, _sent + y * kWidth, row_bytes) != 0)) y++;
    const int h = y - y0;
    _panel.setAddrWindow(0, y0, kWidth, h);
    _panel.writePixels(const_cast<uint16_t*>(frame + y0 * kWidth), (uint32_t)kWidth * h);
    memcpy(_sent + y0 * kWidth, frame + y0 * kWidth, row_bytes * h);
  }
  _panel.endWrite();
  _sent_valid = true;
}

// The backlight driver (as in LilyGo's T-Deck examples): its enable pin high turns it on at full brightness, and
// each short low pulse after that steps it one level dimmer, wrapping from the dimmest back to full. Held low for
// a few milliseconds, it turns off and forgets its level.
void TDeckDisplay::pulseTo(int level) {
#if defined(PIN_TFT_LEDA_CTL) && PIN_TFT_LEDA_CTL >= 0
  pinMode(PIN_TFT_LEDA_CTL, OUTPUT);
  if (_level == 0) {
    digitalWrite(PIN_TFT_LEDA_CTL, HIGH);
    delayMicroseconds(30);
    _level = kBrightnessLevels;
  }
  const int pulses = (kBrightnessLevels + _level - level) % kBrightnessLevels;
  noInterrupts();
  for (int i = 0; i < pulses; i++) {
    digitalWrite(PIN_TFT_LEDA_CTL, LOW);
    digitalWrite(PIN_TFT_LEDA_CTL, HIGH);
  }
  interrupts();
#endif
  _level = level;
}

void TDeckDisplay::setBacklight(bool on) {
#if defined(PIN_TFT_LEDA_CTL) && PIN_TFT_LEDA_CTL >= 0
  if (on) {
    if (_level != _want_level) pulseTo(_want_level);
  } else if (_level != 0) {
    pinMode(PIN_TFT_LEDA_CTL, OUTPUT);
    digitalWrite(PIN_TFT_LEDA_CTL, LOW);
    _level = 0;
  }
#endif
  _backlight = on;
}

void TDeckDisplay::setBrightness(int level) {
  if (level < 1) level = 1;
  if (level > kBrightnessLevels) level = kBrightnessLevels;
  _want_level = level;
  if (_backlight && _level != level) pulseTo(level);
}

void TDeckDisplay::clear() {
  gfx().fillScreen(0x0000);
}

void TDeckDisplay::startFrame(ColorVal bkg) {
  Adafruit_GFX& g = gfx();
  g.fillScreen(bkg);
  g.setFont(nullptr);
  g.setTextSize(1);
  g.setTextWrap(false);
  g.setTextColor(_color = UIColor::primary_txt);
}

void TDeckDisplay::setTextSize(int sz) {
  gfx().setTextSize(sz < 1 ? 1 : sz);
}

void TDeckDisplay::setColor(ColorVal c) {
  _color = c;
  gfx().setTextColor(c);
}

void TDeckDisplay::setCursor(int x, int y) {
  gfx().setCursor(x, y);
}

void TDeckDisplay::print(const char* str) {
  gfx().print(str);
}

void TDeckDisplay::fillRect(int x, int y, int w, int h) {
  gfx().fillRect(x, y, w, h, _color);
}

void TDeckDisplay::drawRect(int x, int y, int w, int h) {
  gfx().drawRect(x, y, w, h, _color);
}

void TDeckDisplay::drawXbm(int x, int y, const uint8_t* bits, int w, int h) {
  const int byte_width = (w + 7) / 8;
  Adafruit_GFX& g = gfx();
  for (int j = 0; j < h; j++) {
    for (int i = 0; i < w; i++) {
      if (bits[j * byte_width + i / 8] & (0x80 >> (i & 7))) g.drawPixel(x + i, y + j, _color);
    }
  }
}

uint16_t TDeckDisplay::getTextWidth(const char* str) {
  int16_t x1, y1;
  uint16_t w, h;
  gfx().getTextBounds(str, 0, 0, &x1, &y1, &w, &h);
  return w;
}
