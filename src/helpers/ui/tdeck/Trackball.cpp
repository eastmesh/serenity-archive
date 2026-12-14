#include "Trackball.h"

#include <math.h>

namespace trackball {

namespace {

constexpr uint32_t kMaxStepMs = 200;  // a long gap between updates counts as this long

float absf(float v) { return v < 0 ? -v : v; }
int absi(int v) { return v < 0 ? -v : v; }

}  // namespace

float Filter::gain() const {
  float t = (_rate - _c.accel_from) / (_c.accel_to - _c.accel_from);
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  const float s = t * t * (3 - 2 * t);  // ease in and out, so speeding up never jumps
  return 1 + (_c.max_gain - 1) * s;
}

void Filter::apply(int dx, int dy, float rate_before) {
  // The speed before these edges and after, averaged: when the loop was held up (the screen being sent), the edges
  // arrive in a bunch, and the speed straight after the bunch would scale it as if the ball had been spun.
  const float after = _rate;
  _rate = (rate_before + after) / 2;
  const float g = gain();
  _rate = after;
  if (_axis == kVertical && dy != 0) {
    _rows += dy * g / _c.edges_per_row;
    const int whole = (int)_rows;  // towards zero; the fraction waits for the next edges
    _rows_out += whole;
    _rows -= whole;
  } else if (_axis == kHorizontal && dx != 0) {
    if (_panning) {
      _target += dx * g * _c.px_per_edge;
      _pan_v = (dx < 0 ? -1 : 1) * _rate * g * _c.px_per_edge;
      if (absf(_pan_v) > _c.max_pan_px_s) _pan_v = _pan_v < 0 ? -_c.max_pan_px_s : _c.max_pan_px_s;
    } else {
      _tab_edges += dx;
      if (!_tab_done && absi(_tab_edges) >= _c.edges_per_tab) {
        _tab_out = _tab_edges < 0 ? -1 : 1;
        _tab_done = true;
      }
    }
  }
}

void Filter::update(int up, int down, int left, int right, uint32_t now_ms) {
  if (!_started) {
    _started = true;
    _last_ms = now_ms;
  }
  uint32_t dt = now_ms - _last_ms;
  if (dt > kMaxStepMs) dt = kMaxStepMs;
  _last_ms = now_ms;
  if (dt > 0) _rate *= expf(-(float)dt / _c.rate_tau_ms);

  const int total = up + down + left + right;
  if (total > 0) {
    const bool new_roll = !_rolling || now_ms - _last_edge_ms > _c.still_ms;
    if (new_roll) {
      _rolling = true;
      _axis = kNone;
      _pre_x = _pre_y = _pre_dx = _pre_dy = 0;
      _rate = 0;
      _rows = 0;
      _tab_edges = 0;
      _tab_done = false;
      _glide_v = 0;
      _pan_v = 0;
    }
    _last_edge_ms = now_ms;
    if (_axis == kNone) {
      _pre_x += left + right;
      _pre_y += up + down;
      _pre_dx += right - left;
      _pre_dy += down - up;
      if (_pre_x + _pre_y >= _c.lock_edges) {
        // Up and down is the usual roll, so sideways has to be clearly sideways.
        _axis = _pre_x * 2 > _pre_y * 3 ? kHorizontal : kVertical;
        const float before = _rate;
        _rate += (_axis == kHorizontal ? _pre_x : _pre_y) * 1000.0f / _c.rate_tau_ms;
        apply(_pre_dx, _pre_dy, before);
      }
    } else {
      const float before = _rate;
      _rate += (_axis == kHorizontal ? left + right : up + down) * 1000.0f / _c.rate_tau_ms;
      apply(right - left, down - up, before);
    }
  } else if (_rolling && now_ms - _last_edge_ms > _c.still_ms) {
    // The ball has stopped: the roll is over. A quick sideways flick glides on.
    if (_axis == kHorizontal && _panning && absf(_pan_v) >= _c.glide_min_px_s) _glide_v = _pan_v;
    _rolling = false;
    _axis = kNone;
    _rows = 0;
    _rate = 0;
    _pan_v = 0;
  }

  if (_panning && dt > 0) {
    if (_glide_v != 0) {
      _target += _glide_v * dt / 1000.0f;
      _glide_v *= expf(-(float)dt / _c.glide_tau_ms);
      if (absf(_glide_v) < _c.glide_stop_px_s) _glide_v = 0;
    }
    // Ease towards the ball: pulses arrive unevenly, the view should not.
    float step = (_target - _shown) * (1 - expf(-(float)dt / _c.ease_tau_ms));
    const float most = _c.max_pan_px_s * dt / 1000.0f;
    if (step > most) step = most;
    if (step < -most) step = -most;
    _shown += step;
    if (absf(_target - _shown) < 0.05f) _shown = _target;
    // A hard flick can't build up a long way to catch up on after the ball stops.
    const float lead = _c.max_pan_px_s * 0.25f;
    if (_target - _shown > lead) _target = _shown + lead;
    if (_shown - _target > lead) _target = _shown - lead;
  }
}

void Filter::setPanning(bool on) {
  if (on == _panning) return;
  _panning = on;
  _target = _shown = _taken = 0;
  _glide_v = 0;
  _pan_v = 0;
  _tab_out = 0;
  _tab_done = _rolling;  // a roll already going doesn't then also change tab
}

int Filter::takeRows() {
  const int n = _rows_out;
  _rows_out = 0;
  return n;
}

int Filter::takeTab() {
  const int t = _tab_out;
  _tab_out = 0;
  return t;
}

float Filter::takePan() {
  const float out = _shown - _taken;
  _taken = _shown;
  if (_shown == _target && _glide_v == 0) _target = _shown = _taken = 0;  // keep the numbers small
  return out;
}

void Filter::reset() {
  _axis = kNone;
  _pre_x = _pre_y = _pre_dx = _pre_dy = 0;
  _rate = 0;
  _rows = 0;
  _rows_out = 0;
  _tab_out = 0;
  _tab_edges = 0;
  _tab_done = _rolling;  // the rest of a roll that was going doesn't change tab
  _glide_v = 0;
  _pan_v = 0;
  _target = _shown;      // stop where the pan has got to
}

}  // namespace trackball
