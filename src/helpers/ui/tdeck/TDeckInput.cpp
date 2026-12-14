#include "TDeckInput.h"

namespace {

// Pulses counted by the trackball's interrupts.
volatile int16_t g_up, g_down, g_left, g_right;

void IRAM_ATTR onUp() { g_up++; }
void IRAM_ATTR onDown() { g_down++; }
void IRAM_ATTR onLeft() { g_left++; }
void IRAM_ATTR onRight() { g_right++; }

constexpr unsigned long kKeyboardPollMs = 20;
constexpr unsigned long kKeyboardBackoffMs = 2000;
constexpr int kMissesBeforeBackoff = 100;  // two seconds of polling
constexpr unsigned long kDebounceMs = 30;
// Pressing the ball can roll it a little: movement this soon after a press or release is ignored.
constexpr unsigned long kClickSettleMs = 150;
constexpr int kMaxRowsWaiting = 6;

trackball::Config ballConfig(int speed) {
  // Slow needs more roll for each move, fast less.
  static const float kScale[] = {1.6f, 1.0f, 0.6f};
  const float k = kScale[speed < 0 ? 0 : speed > 2 ? 2 : speed];
  trackball::Config c;
  c.edges_per_row = TRACKBALL_EDGES_PER_ROW * k;
  c.edges_per_tab = c.edges_per_tab * k;
  c.px_per_edge = TRACKBALL_PX_PER_EDGE / k;
  return c;
}

// Takes and clears a counter.
int16_t take(volatile int16_t& count) {
  noInterrupts();
  const int16_t n = count;
  count = 0;
  interrupts();
  return n;
}

}  // namespace

void TDeckInput::begin(TwoWire& wire) {
  _wire = &wire;
  _ball = trackball::Filter(ballConfig(_ball_speed));
  const int pins[] = {PIN_TRACKBALL_UP, PIN_TRACKBALL_DOWN, PIN_TRACKBALL_LEFT, PIN_TRACKBALL_RIGHT};
  void (*handlers[])() = {onUp, onDown, onLeft, onRight};
  for (int i = 0; i < 4; i++) {
    pinMode(pins[i], INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(pins[i]), handlers[i], CHANGE);
  }
  pinMode(PIN_TRACKBALL_CLICK, INPUT_PULLUP);
}

int TDeckInput::readKeyboard() {
  if (_wire == nullptr || (long)(millis() - _next_poll) < 0) return kNone;
  if (_wire->requestFrom((uint8_t)TDECK_KEYBOARD_ADDR, (uint8_t)1) != 1) {
    // Not answering: still starting up, or no keyboard. Ask less often so the bus (and the log) stays quiet.
    if (_misses < 255) _misses++;
    _next_poll = millis() + (_misses > kMissesBeforeBackoff ? kKeyboardBackoffMs : kKeyboardPollMs);
    return kNone;
  }
  _misses = 0;
  _next_poll = millis() + kKeyboardPollMs;
  _keyboard_seen = true;
  const int c = _wire->read();
  if (c == kEnter || c == '\n') return kEnter;
  if (c == kBackspace || c == 0x7F) return kBackspace;
  if (c >= 0x20 && c < 0x7F) return c;
  return kNone;
}

void TDeckInput::setBallSpeed(int level) {
  if (level == _ball_speed) return;
  _ball_speed = level;
  _ball = trackball::Filter(ballConfig(level));  // the UI sets panning again on its next loop
  _rows = 0;
}

void TDeckInput::pumpBall() {
  const unsigned long now = millis();
  const int up = take(g_up), down = take(g_down), left = take(g_left), right = take(g_right);
  if (now - _click_changed < kClickSettleMs) _ball.update(0, 0, 0, 0, now);
  else _ball.update(up, down, left, right, now);
  _rows += _ball.takeRows();
  if (_rows > kMaxRowsWaiting) _rows = kMaxRowsWaiting;  // never run on far after the ball stops
  if (_rows < -kMaxRowsWaiting) _rows = -kMaxRowsWaiting;
}

int TDeckInput::read() {
  // The button (active low), debounced; reported when pressed.
  const bool down = digitalRead(PIN_TRACKBALL_CLICK) == LOW;
  if (down != _click_down && millis() - _click_changed > kDebounceMs) {
    _click_down = down;
    _click_changed = millis();
    _ball.reset();
    _rows = 0;
    if (down) return kClick;
  }
  pumpBall();
  if (_rows != 0) {
    const int dir = _rows > 0 ? 1 : -1;
    _rows -= dir;
    return dir > 0 ? kDown : kUp;
  }
  const int tab = _ball.takeTab();
  if (tab != 0) return tab > 0 ? kRight : kLeft;
  return readKeyboard();
}
