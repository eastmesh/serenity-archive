#pragma once

// MQTT mesh bridge for the Serenity companion (FARSCAPE_MQTT_BRIDGE builds).
//
// Carries raw mesh packets between radios through an MQTT broker, in the same form as the
// MeshCore-EastMesh observer and room server bridges (helpers/bridges/MQTTBridge.cpp there), so a
// companion can join the same broker: topic "meshcore/bridge/packets", each message the magic
// 0xC03E, then a Fletcher-16 checksum and the packet as Packet::writeTo() writes it, both XORed
// with the shared bridge secret.
//
// Threading: the ESP-IDF MQTT client runs its own task. Its callback only copies received
// messages into a queue and sets flags; checking, decoding and handing packets to the mesh happen
// in loop(), on the main loop, as everything that touches the mesh must.

#if defined(ESP_PLATFORM) && defined(FARSCAPE_MQTT_BRIDGE)

#include <Arduino.h>
#include <Mesh.h>
#include <helpers/SimpleMeshTables.h>
#include <mqtt_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

// MeshCore-EastMesh's default bridge.secret, so a radio joins their bridges unless told otherwise.
#define MQTT_BRIDGE_DEFAULT_SECRET "LVSITANOS"

struct MQTTBridgeConfig {
  bool enabled = false;
  char host[64] = "";        // broker host name or address, no scheme or port
  uint16_t port = 1883;
  char username[65] = "";
  char password[96] = "";
  char secret[16] = MQTT_BRIDGE_DEFAULT_SECRET;
  uint16_t delay_ms = 500;  // packets from the broker are handled this long after they arrive
  uint8_t source = 0;       // what goes to the broker: kSourceSent or kSourceHeard
  bool to_lora = true;      // put packets from the broker on the air, whether or not the radio repeats

  enum { kSourceSent = 0, kSourceHeard = 1 };
};

class MQTTBridge {
public:
  explicit MQTTBridge(mesh::PacketManager* mgr);

  // Takes new settings (main loop). The connection starts again with them.
  void configure(const MQTTBridgeConfig& cfg);
  const MQTTBridgeConfig& config() const { return _cfg; }

  // Main loop: connects while enabled and wifi_up, and hands packets from the broker to the mesh.
  void loop(bool wifi_up);

  // Main loop: publishes a packet (once; packets that came from the broker are not sent back).
  void sendPacket(const mesh::Packet* packet);
  // True for a packet that recently came in from the broker.
  bool wasBridgedIn(const mesh::Packet* packet) { return _bridged_in != nullptr && _bridged_in->wasSeen(packet); }

  bool isConnected() const { return _connected; }
  // A few words on where the connection is, for the settings page.
  const char* stateText() const;
  uint32_t sentCount() const { return _sent; }
  uint32_t receivedCount() const { return _received; }
  uint32_t rejectedCount() const { return _rejected; }

  static constexpr uint16_t kMagic = 0xC03E;
  static const char* const kTopic;

private:
  static constexpr size_t kMaxMessage = 4 + MAX_TRANS_UNIT + 1;  // magic, checksum, packet
  static constexpr int kQueueLen = 12;
  struct Frame {
    uint16_t len;
    uint8_t data[kMaxMessage];
  };

  static void onEvent(void* arg, esp_event_base_t base, int32_t id, void* data);
  bool startClient();
  void stopClient();
  void inject(const uint8_t* data, size_t len);
  bool ensureTables();
  void crypt(uint8_t* data, size_t len) const;
  static uint16_t fletcher16(const uint8_t* data, size_t len);

  mesh::PacketManager* _mgr;
  MQTTBridgeConfig _cfg;
  esp_mqtt_client_handle_t _client = nullptr;
  QueueHandle_t _queue = nullptr;
  char _client_id[24] = "";
  volatile bool _connected = false;
  volatile bool _dropped = false;   // the MQTT task saw the connection end: the main loop tears down the client
  volatile uint32_t _queue_full = 0;
  unsigned long _retry_at = 0;
  uint8_t _failures = 0;
  uint32_t _sent = 0, _received = 0, _rejected = 0;
  // Made when the bridge is first turned on (2.6 KB, in PSRAM where there is some), so a bridge that is off costs
  // boards without PSRAM almost no RAM.
  SimpleMeshTables* _seen = nullptr;        // sent or received over the bridge: not sent again
  SimpleMeshTables* _bridged_in = nullptr;  // came from the broker
};

#endif
