#pragma once

// Turns the T-Deck trackball's raw pulses into smooth movement.
//
// The ball gives a pulse on one of four pins as it turns, a few per millimetre, with stray pulses on
// the other axis whenever a roll isn't perfectly straight. Taken one pulse at a time that is jumpy
// and drifts sideways, so this:
//
//  - locks each roll to up/down or sideways after its first few pulses, so jitter on the other axis
//    is ignored until the ball has been still for a moment
//  - measures how fast the ball turns and scales the movement with it: a slow roll moves one row at
//    a time, a quick one covers more (like a mouse's pointer acceleration)
//  - for panning, eases between pulses so the view slides at the display's frame rate rather than
//    jumping a pulse at a time, and lets a quick flick glide on and slow down after the ball stops
//  - drops what's left of a roll once the ball stops, so the selection never runs on
//
// Plain C++ with no Arduino dependency, so it can be tested natively (test/test_tdeck_trackball).

#include <stdint.h>

namespace trackball {

struct Config {
  float edges_per_row = 4;        // pin edges (two a pulse) for one row at a slow roll
  float edges_per_tab = 10;       // a sideways roll this long changes tab (once a roll)
  float px_per_edge = 1.5f;       // panning, in pixels an edge at a slow roll
  float accel_from = 40;          // edges a second where acceleration starts...
  float accel_to = 240;           // ...and where it reaches max_gain
  float max_gain = 3.5f;
  uint32_t still_ms = 160;        // still this long: the roll is over
  int lock_edges = 3;             // edges seen before a roll is locked to an axis
  float rate_tau_ms = 70;         // smoothing of the speed estimate
  float ease_tau_ms = 60;         // panning eases towards the ball with this time constant
  float max_pan_px_s = 1100;      // the eased pan never moves faster than this, so a hard flick can't jump
  float glide_tau_ms = 220;       // a flick's glide slows with this time constant
  float glide_min_px_s = 120;     // a flick faster than this glides on
  float glide_stop_px_s = 25;     // a glide this slow stops
};

class Filter {
public:
  enum Axis : uint8_t { kNone, kVertical, kHorizontal };

  explicit Filter(const Config& config = Config()) : _c(config) {}

  // Feed the edges counted since the last call. Call often (every loop), with or without edges.
  void update(int up, int down, int left, int right, uint32_t now_ms);

  // Sideways rolls pan (takePan) rather than change tab (takeTab).
  void setPanning(bool on);

  // Whole rows to move since the last call: positive is down.
  int takeRows();
  // -1 or +1 once for a deliberate sideways roll, otherwise 0. Positive is right.
  int takeTab();
  // Pixels to pan since the last call: positive is the ball rolled right.
  float takePan();

  // Forget the roll in progress (after a click, or when the screen changes).
  void reset();

  Axis axis() const { return _axis; }
  bool moving() const { return _rolling || _glide_v != 0 || _shown != _target; }

private:
  float gain() const;
  void apply(int dx, int dy, float rate_before);

  Config _c;
  bool _panning = false;
  bool _started = false;
  bool _rolling = false;
  uint32_t _last_ms = 0;
  uint32_t _last_edge_ms = 0;

  Axis _axis = kNone;
  int _pre_x = 0, _pre_y = 0;      // edges before the roll is locked, and where they went
  int _pre_dx = 0, _pre_dy = 0;
  float _rate = 0;                 // edges a second, smoothed

  float _rows = 0;                 // rows owed, with the fraction kept
  int _rows_out = 0;
  int _tab_edges = 0;
  bool _tab_done = false;
  int _tab_out = 0;

  float _target = 0;               // where the pan is heading, in pixels
  float _shown = 0;                // where it has got to
  float _taken = 0;                // how much of _shown has been handed out
  float _glide_v = 0;              // pixels a second, after a flick
  float _pan_v = 0;                // the pan's speed during the roll
};

}  // namespace trackball
