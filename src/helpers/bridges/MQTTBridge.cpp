#include "MQTTBridge.h"

#if defined(ESP_PLATFORM) && defined(FARSCAPE_MQTT_BRIDGE)

#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <new>

namespace {
constexpr unsigned long kRetryBaseMs = 10000;
constexpr unsigned long kRetryMaxMs = 120000;

unsigned long retryDelay(uint8_t failures) {
  unsigned long ms = kRetryBaseMs << (failures > 4 ? 4 : failures);
  return ms > kRetryMaxMs ? kRetryMaxMs : ms;
}
}  // namespace

const char* const MQTTBridge::kTopic = "meshcore/bridge/packets";

MQTTBridge::MQTTBridge(mesh::PacketManager* mgr) : _mgr(mgr) {}

bool MQTTBridge::ensureTables() {
  auto make = []() -> SimpleMeshTables* {
    void* p = heap_caps_malloc(sizeof(SimpleMeshTables), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == nullptr) p = heap_caps_malloc(sizeof(SimpleMeshTables), MALLOC_CAP_8BIT);
    return p != nullptr ? new (p) SimpleMeshTables() : nullptr;
  };
  if (_seen == nullptr) _seen = make();
  if (_bridged_in == nullptr) _bridged_in = make();
  return _seen != nullptr && _bridged_in != nullptr;
}

void MQTTBridge::configure(const MQTTBridgeConfig& cfg) {
  stopClient();
  _cfg = cfg;
  _cfg.host[sizeof(_cfg.host) - 1] = 0;
  _cfg.username[sizeof(_cfg.username) - 1] = 0;
  _cfg.password[sizeof(_cfg.password) - 1] = 0;
  _cfg.secret[sizeof(_cfg.secret) - 1] = 0;
  if (_cfg.port == 0) _cfg.port = 1883;
  if (_cfg.enabled) ensureTables();
  _failures = 0;
  _retry_at = 0;
}

const char* MQTTBridge::stateText() const {
  if (!_cfg.enabled) return "off";
  if (_cfg.host[0] == 0) return "no broker set";
  if (_connected) return "connected";
  if (WiFi.status() != WL_CONNECTED) return "waiting for Wi-Fi";
  if (_client != nullptr) return "connecting";
  return _failures > 0 ? "can't connect, trying again soon" : "connecting";
}

void MQTTBridge::onEvent(void* arg, esp_event_base_t, int32_t id, void* data) {
  // On the MQTT task: only flags and copies here.
  auto* self = static_cast<MQTTBridge*>(arg);
  auto* ev = static_cast<esp_mqtt_event_handle_t>(data);
  switch (id) {
    case MQTT_EVENT_CONNECTED:
      self->_connected = true;
      esp_mqtt_client_subscribe(self->_client, kTopic, 0);
      break;
    case MQTT_EVENT_DISCONNECTED:
    case MQTT_EVENT_ERROR:
      self->_connected = false;
      self->_dropped = true;
      break;
    case MQTT_EVENT_DATA: {
      // Whole messages on our topic only (one that didn't fit the client's buffer arrives in pieces).
      if (ev == nullptr || ev->current_data_offset != 0 || ev->data_len != ev->total_data_len) break;
      if (ev->data_len <= 0 || ev->data_len > (int)kMaxMessage) break;
      if (ev->topic_len != (int)strlen(kTopic) || memcmp(ev->topic, kTopic, ev->topic_len) != 0) break;
      Frame f;
      f.len = (uint16_t)ev->data_len;
      memcpy(f.data, ev->data, f.len);
      if (self->_queue == nullptr || xQueueSend(self->_queue, &f, 0) != pdTRUE) self->_queue_full++;
      break;
    }
    default:
      break;
  }
}

bool MQTTBridge::startClient() {
  if (_queue == nullptr) {
    _queue = xQueueCreate(kQueueLen, sizeof(Frame));
    if (_queue == nullptr) return false;
  }
  if (_client_id[0] == 0) {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(_client_id, sizeof(_client_id), "mc-br-%02x%02x%02x", mac[3], mac[4], mac[5]);
  }

  // The client keeps its own copies of these strings.
  esp_mqtt_client_config_t c = {};
#if ESP_IDF_VERSION_MAJOR >= 5
  c.broker.address.hostname = _cfg.host;
  c.broker.address.port = _cfg.port;
  c.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
  c.credentials.client_id = _client_id;
  if (_cfg.username[0]) c.credentials.username = _cfg.username;
  if (_cfg.password[0]) c.credentials.authentication.password = _cfg.password;
  c.session.keepalive = 30;
  c.network.timeout_ms = 10000;
  c.network.disable_auto_reconnect = true;
  c.buffer.size = kMaxMessage;
  c.buffer.out_size = kMaxMessage;
#else
  c.host = _cfg.host;
  c.port = _cfg.port;
  c.transport = MQTT_TRANSPORT_OVER_TCP;
  c.client_id = _client_id;
  if (_cfg.username[0]) c.username = _cfg.username;
  if (_cfg.password[0]) c.password = _cfg.password;
  c.keepalive = 30;
  c.network_timeout_ms = 10000;
  c.disable_auto_reconnect = true;
  c.buffer_size = kMaxMessage;
  c.out_buffer_size = kMaxMessage;
#endif
  _client = esp_mqtt_client_init(&c);
  if (_client == nullptr) return false;
  esp_mqtt_client_register_event(_client, MQTT_EVENT_ANY, &MQTTBridge::onEvent, this);
  _dropped = false;
  if (esp_mqtt_client_start(_client) != ESP_OK) {
    stopClient();
    return false;
  }
  return true;
}

void MQTTBridge::stopClient() {
  if (_client != nullptr) {
    esp_mqtt_client_stop(_client);
    esp_mqtt_client_destroy(_client);
    _client = nullptr;
  }
  _connected = false;
  _dropped = false;
  if (_queue != nullptr) xQueueReset(_queue);
}

void MQTTBridge::loop(bool wifi_up) {
  if (_queue_full != 0) {
    _rejected += _queue_full;
    _queue_full = 0;
  }
  if (_queue != nullptr) {
    Frame f;
    for (int i = 0; i < 4 && xQueueReceive(_queue, &f, 0) == pdTRUE; i++) inject(f.data, f.len);
  }

  const bool wanted = _cfg.enabled && _cfg.host[0] != 0 && wifi_up;
  if (!wanted) {
    if (_client != nullptr) stopClient();
    return;
  }
  if (_connected) _failures = 0;
  if (_dropped) {  // torn down here, not on the MQTT task that reported it
    stopClient();
    if (_failures < 255) _failures++;
    _retry_at = millis() + retryDelay(_failures - 1);
    return;
  }
  if (_client == nullptr && (_retry_at == 0 || (long)(millis() - _retry_at) >= 0)) {
    if (!ensureTables() || !startClient()) {
      if (_failures < 255) _failures++;
      _retry_at = millis() + retryDelay(_failures - 1);
    }
  }
}

void MQTTBridge::crypt(uint8_t* data, size_t len) const {
  const size_t n = strlen(_cfg.secret);
  if (n == 0) return;
  for (size_t i = 0; i < len; i++) data[i] ^= (uint8_t)_cfg.secret[i % n];
}

uint16_t MQTTBridge::fletcher16(const uint8_t* data, size_t len) {
  uint8_t a = 0, b = 0;
  for (size_t i = 0; i < len; i++) {
    a = (a + data[i]) % 255;
    b = (b + a) % 255;
  }
  return (uint16_t)((b << 8) | a);
}

void MQTTBridge::inject(const uint8_t* data, size_t len) {
  if (len < 4 + 2 || ((data[0] << 8) | data[1]) != kMagic) {
    _rejected++;
    return;
  }
  uint8_t buf[kMaxMessage];
  const size_t n = len - 2;
  memcpy(buf, data + 2, n);
  crypt(buf, n);
  const size_t plen = n - 2;
  if (((buf[0] << 8) | buf[1]) != fletcher16(buf + 2, plen) || plen > MAX_TRANS_UNIT) {
    _rejected++;  // another secret, or damaged
    return;
  }
  mesh::Packet* pkt = _mgr->allocNew();
  if (pkt == nullptr) {
    _rejected++;
    return;
  }
  if (!pkt->readFrom(buf + 2, (uint8_t)plen)) {
    _mgr->free(pkt);
    _rejected++;
    return;
  }
  if (_seen == nullptr || _bridged_in == nullptr) {
    _mgr->free(pkt);
    return;
  }
  if (_seen->wasSeen(pkt)) {
    _mgr->free(pkt);  // already sent or received over the bridge
    return;
  }
  _seen->markSeen(pkt);
  _bridged_in->markSeen(pkt);
  _received++;
  _mgr->queueInbound(pkt, millis() + _cfg.delay_ms);
}

void MQTTBridge::sendPacket(const mesh::Packet* packet) {
  if (!_connected || _client == nullptr || packet == nullptr || _seen == nullptr) return;
  if (_seen->wasSeen(packet)) return;
  _seen->markSeen(packet);

  uint8_t buf[kMaxMessage + 8];
  const uint8_t plen = packet->writeTo(buf + 4);
  if (plen == 0 || plen > MAX_TRANS_UNIT) return;
  const uint16_t sum = fletcher16(buf + 4, plen);
  buf[0] = kMagic >> 8;
  buf[1] = kMagic & 0xFF;
  buf[2] = sum >> 8;
  buf[3] = sum & 0xFF;
  crypt(buf + 2, plen + 2);
  if (esp_mqtt_client_publish(_client, kTopic, reinterpret_cast<const char*>(buf), plen + 4, 0, 0) >= 0) _sent++;
}

#endif
