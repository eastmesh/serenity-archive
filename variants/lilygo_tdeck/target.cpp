#include <Arduino.h>
#include "target.h"

TDeckBoard board;

#if defined(P_LORA_SCLK)
  static SPIClass spi;
  RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, spi);
#else
  RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
#endif

WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
NmeaGpsDriver gps_driver(Serial1);
MicroNMEALocationProvider gps(gps_driver, &rtc_clock);
EnvironmentSensorManager sensors(gps);

#ifdef DISPLAY_CLASS
  #ifdef TDECK_DEVICE_UI
  DISPLAY_CLASS display(spi);
  #else
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true);  // the trackball's button; TDeckInput reads it otherwise
  #endif
  UITask ui_task(&board, &display);
#endif

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);
  Wire.begin(18, 8);

#if defined(P_LORA_SCLK)
  if (radio.std_init(&spi)) return true;
  // Allow a slow peripheral power-up one more attempt before setup halts.
  delay(500);
  if (radio.std_init(&spi)) return true;
  #ifdef TDECK_DEVICE_UI
    display.startFrame();
    display.setTextSize(2);
    display.drawTextCentered(display.width() / 2, 80, "SX1262 startup failed");
    display.setTextSize(1);
    display.drawTextCentered(display.width() / 2, 118, "Check USB serial at 115200 for the error");
    display.endFrame();
  #endif
  return false;
#else
  return radio.std_init();
#endif
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng); // create new random identity
}
