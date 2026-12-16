#pragma once

// The LilyGo T-Deck's 320x240 ST7789 screen at full resolution, for the on-device chat.
//
// Everything is drawn into a frame buffer in PSRAM and sent to the panel in one go by flush(), so the
// screen doesn't flicker while a page is redrawn. The DisplayDriver calls (used for the boot message)
// draw into the same buffer, in screen pixels; endFrame() sends it.
//
// The panel shares its SPI bus with the LoRa radio; both are only used from the main loop.

#include <helpers/ui/DisplayDriver.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

class TDeckDisplay : public DisplayDriver {
public:
  static constexpr int kWidth = 320;
  static constexpr int kHeight = 240;

  explicit TDeckDisplay(SPIClass& spi);

  bool begin();
  // Where to draw: the frame buffer, or the panel itself if there was no memory for one.
  Adafruit_GFX& gfx();
  // The frame buffer behind gfx() (kWidth x kHeight, RGB565), or null when drawing straight to the panel.
  uint16_t* frameBuffer() { return _frame.ready() ? _frame.getBuffer() : nullptr; }
  // Sends what was drawn to the panel: only the rows that changed since the last time, when there was memory for
  // a copy of what the panel shows.
  void flush();
  // Forget what the panel shows, so the next flush sends everything.
  void invalidate() { _sent_valid = false; }
  void setBacklight(bool on);
  bool backlightOn() const { return _backlight; }
  // The backlight's brightness, 1 (dimmest) to kBrightnessLevels. The T-Deck's backlight driver takes it as a
  // count of short pulses on its enable pin.
  static constexpr int kBrightnessLevels = 16;
  void setBrightness(int level);
  int brightness() const { return _want_level; }

  // DisplayDriver
  bool isOn() override { return _isOn; }
  void turnOn() override { setBacklight(true); }
  void turnOff() override { setBacklight(false); }
  void clear() override;
  void startFrame(ColorVal bkg = UIColor::window_bkg) override;
  void setTextSize(int sz) override;
  void setColor(ColorVal c) override;
  void setCursor(int x, int y) override;
  void print(const char* str) override;
  void fillRect(int x, int y, int w, int h) override;
  void drawRect(int x, int y, int w, int h) override;
  void drawXbm(int x, int y, const uint8_t* bits, int w, int h) override;
  uint16_t getTextWidth(const char* str) override;
  void endFrame() override { flush(); }

private:
  // A canvas whose memory comes from PSRAM.
  class Frame : public GFXcanvas16 {
  public:
    Frame() : GFXcanvas16(kWidth, kHeight, false) {}
    bool allocate();
    bool ready() const { return buffer != nullptr; }
  };

  SPIClass& _spi;
  Adafruit_ST7789 _panel;
  void pulseTo(int level);

  Frame _frame;
  uint16_t* _sent = nullptr;  // what the panel shows (PSRAM), for sending only what changed
  bool _sent_valid = false;
  int _level = 0;             // the backlight driver's level now (0: off)
  int _want_level = kBrightnessLevels;
  bool _isOn;
  bool _backlight;
  uint16_t _color;
};
