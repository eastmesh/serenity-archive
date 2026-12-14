#pragma once

// The LilyGo T-Deck's keyboard and trackball.
//
// The keyboard is a small ESP32-C3 on I2C (address 0x55) that answers each read with one character,
// or 0 when no key was pressed; its own firmware handles Shift, Alt and Sym. The trackball gives a
// pulse on a pin for each step in each direction, and its button is GPIO 0.

#include <Arduino.h>
#include <Wire.h>

#ifndef PIN_TRACKBALL_UP
  #define PIN_TRACKBALL_UP 3
#endif
#ifndef PIN_TRACKBALL_DOWN
  #define PIN_TRACKBALL_DOWN 15
#endif
#ifndef PIN_TRACKBALL_LEFT
  #define PIN_TRACKBALL_LEFT 1
#endif
#ifndef PIN_TRACKBALL_RIGHT
  #define PIN_TRACKBALL_RIGHT 2
#endif
#ifndef PIN_TRACKBALL_CLICK
  #define PIN_TRACKBALL_CLICK 0
#endif
#ifndef TDECK_KEYBOARD_ADDR
  #define TDECK_KEYBOARD_ADDR 0x55
#endif

class TDeckInput {
public:
  // What read() returns besides keyboard characters.
  enum : int {
    kNone = 0,
    kBackspace = 0x08,
    kEnter = 0x0D,
    kUp = 0x100,
    kDown,
    kLeft,
    kRight,
    kClick,
  };

  void begin(TwoWire& wire);
  // The next key or trackball event, or kNone. Keyboard characters are printable ASCII, kEnter or kBackspace.
  int read();
  bool hasKeyboard() const { return _keyboard_seen; }

private:
  int readKeyboard();

  TwoWire* _wire = nullptr;
  bool _keyboard_seen = false;
  uint8_t _misses = 0;
  unsigned long _next_poll = 0;
  bool _click_down = false;
  unsigned long _click_changed = 0;
};
