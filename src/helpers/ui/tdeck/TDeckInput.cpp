#include "TDeckInput.h"

namespace {

// Pulses counted by the trackball's interrupts.
volatile int16_t g_up, g_down, g_left, g_right;

void IRAM_ATTR onUp() { g_up++; }
void IRAM_ATTR onDown() { g_down++; }
void IRAM_ATTR onLeft() { g_left++; }
void IRAM_ATTR onRight() { g_right++; }

// Each step of the ball gives two edges; one step is one move.
constexpr int kEdgesPerStep = 2;
constexpr unsigned long kKeyboardPollMs = 20;
constexpr unsigned long kKeyboardBackoffMs = 2000;
constexpr int kMissesBeforeBackoff = 100;  // two seconds of polling
constexpr unsigned long kDebounceMs = 30;

// Takes one step from a counter, if it has one.
bool takeStep(volatile int16_t& count) {
  bool step = false;
  noInterrupts();
  if (count >= kEdgesPerStep) {
    count -= kEdgesPerStep;
    step = true;
  }
  interrupts();
  return step;
}

}  // namespace

void TDeckInput::begin(TwoWire& wire) {
  _wire = &wire;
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

int TDeckInput::read() {
  // The button (active low), debounced; reported when pressed.
  const bool down = digitalRead(PIN_TRACKBALL_CLICK) == LOW;
  if (down != _click_down && millis() - _click_changed > kDebounceMs) {
    _click_down = down;
    _click_changed = millis();
    if (down) return kClick;
  }
  if (takeStep(g_up)) return kUp;
  if (takeStep(g_down)) return kDown;
  if (takeStep(g_left)) return kLeft;
  if (takeStep(g_right)) return kRight;
  return readKeyboard();
}
