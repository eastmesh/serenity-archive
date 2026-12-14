#pragma once

// The on-device chat for the LilyGo T-Deck (TDECK_DEVICE_UI builds): the Timeline, chats, contacts and device
// status on the screen, driven by the keyboard and trackball. It reads and sends through the same
// message history and send path as the web page, so both show the same conversations.
//
// Replaces the companion UITask for this build. The implementation is in
// examples/companion_radio/DeviceUI.cpp, as it works with the companion's MyMesh; everything there
// runs on the main loop.

#include <MeshCore.h>
#include <helpers/ui/AbstractUITask.h>
#include <helpers/SensorManager.h>
#include <helpers/CompanionNodePrefs.h>
#include <helpers/BaseChatMesh.h>

#include "TDeckDisplay.h"
#include "TDeckInput.h"
#include "TDeckTouch.h"

class UITask : public AbstractUITask {
public:
  UITask(mesh::MainBoard* board, DisplayDriver* display = nullptr);

  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
             BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date);

  // MeshEventListener
  void onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp,
                     const char* text) override;
  void onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& channel_details, const char* text) override;
  void onQueueSizeChanged(int msgcount) override {}

  // AbstractUITask
  void notify(UIEventType t = UIEventType::none) override;
  void loop() override;

  struct State;  // DeviceUI.cpp

private:
  TDeckDisplay* _display;
  State* _s;
};
