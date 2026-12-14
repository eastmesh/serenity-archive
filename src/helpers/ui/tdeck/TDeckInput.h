#pragma once

// The LilyGo T-Deck's keyboard and trackball.
//
// The keyboard is a small ESP32-C3 on I2C (address 0x55) that answers each read with one character,
// or 0 when no key was pressed; its own firmware handles Shift, Alt and Sym. The trackball gives a
// pulse on a pin for each step in each direction, and its button is GPIO 0.

#include <Arduino.h>
#include <Wire.h>

#include "Trackball.h"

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
// How far the ball rolls for one row, and how far panning goes, at a slow roll (see Trackball.h).
#ifndef TRACKBALL_EDGES_PER_ROW
  #define TRACKBALL_EDGES_PER_ROW 4
#endif
#ifndef TRACKBALL_PX_PER_EDGE
  #define TRACKBALL_PX_PER_EDGE 1.5f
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
    kClick,  // the trackball pressed and let go
    kHold,   // the trackball held down (no kClick follows)
  };

  void begin(TwoWire& wire);
  // The next key or trackball event, or kNone. Keyboard characters are printable ASCII, kEnter or kBackspace.
  int read();
  bool hasKeyboard() const { return _keyboard_seen; }

  // How far the ball goes for a move: 0 slow, 1 normal, 2 fast.
  void setBallSpeed(int level);
  // While on, sideways rolls pan smoothly (takePan) instead of giving kLeft and kRight.
  void setPanning(bool on) { _ball.setPanning(on); }
  // Pixels to pan since the last call; positive is the ball rolled right.
  float takePan() { return _ball.takePan(); }
  // The ball is rolling, or a pan is still easing or gliding: worth drawing again soon.
  bool ballMoving() const { return _ball.moving(); }
  // Stop a roll, pan or glide where it is.
  void stopBall() {
    _ball.reset();
    _rows = 0;
  }
  // The keyboard's backlight, 0 (off) to 255, if its firmware takes the command (LilyGo's does since 2023).
  bool setKeyboardLight(uint8_t level);

private:
  int readKeyboard();
  void pumpBall();

  TwoWire* _wire = nullptr;
  bool _keyboard_seen = false;
  uint8_t _misses = 0;
  unsigned long _next_poll = 0;
  bool _click_down = false;
  bool _hold_sent = false;
  unsigned long _click_changed = 0;
  trackball::Filter _ball;
  int _rows = 0;  // rows taken from the ball and not yet handed out
  unsigned long _next_row_ms = 0;  // when the next of them may go
  int _ball_speed = 1;
};
