// JSON API behind the Farscape web interface (FARSCAPE_WEB builds). Every function here
// runs on the main loop: FarscapeWeb hands web requests over from the server task.

#if defined(FARSCAPE_WEB)

#include "MyMesh.h"

#include <WiFi.h>
#include <helpers/TxtDataHelpers.h>

namespace {

constexpr uint32_t kMinSaneEpoch = 1735689600;  // 2025-01-01
#ifndef FARSCAPE_BRIDGE_BODY_SIZE
  #define FARSCAPE_BRIDGE_BODY_SIZE 640  // FARSCAPE_API_BODY_SIZE in WebPanelServer.cpp
#endif

// Contacts added or removed here are written to flash after this delay, as MyMesh does for the app's commands.
#ifndef LAZY_CONTACTS_WRITE_DELAY
  #define LAZY_CONTACTS_WRITE_DELAY 5000
#endif

// Companion protocol notices (MyMesh.cpp's PUSH_CODE_NEW_ADVERT and PUSH_CODE_CONTACT_DELETED), so a MeshCore app
// that is connected hears about contacts added or removed here, as it does when the radio adds or replaces one.
constexpr uint8_t kPushNewContact = 0x8A;
constexpr uint8_t kPushContactDeleted = 0x8F;
// The answers to CMD_APP_START and CMD_GET_CHANNEL, sent unasked when the settings or a channel change here.
constexpr uint8_t kRespSelfInfo = 5;
constexpr uint8_t kRespChannelInfo = 18;

// Appends JSON into a fixed buffer. Once something does not fit, `full` is set and
// nothing more is written; callers commit whole items with mark()/rewind().
class Json {
public:
  Json(char* buf, size_t cap) : _buf(buf), _cap(cap), _len(0), full(false) { if (cap) buf[0] = 0; }

  void raw(const char* s) { put(s, strlen(s)); }
  void chr(char c) { put(&c, 1); }
  void str(const char* s, size_t max_len = (size_t)-1) {
    chr('"');
    for (size_t i = 0; i < max_len && s[i] != 0; i++) {
      unsigned char c = static_cast<unsigned char>(s[i]);
      if (c == '"' || c == '\\') {
        char e[2] = {'\\', static_cast<char>(c)};
        put(e, 2);
      } else if (c < 0x20) {
        char e[8];
        snprintf(e, sizeof(e), "\\u%04x", c);
        raw(e);
      } else {
        chr(static_cast<char>(c));
      }
    }
    chr('"');
  }
  void key(const char* k) { str(k); chr(':'); }
  void u32(uint32_t v) { char t[12]; snprintf(t, sizeof(t), "%lu", static_cast<unsigned long>(v)); raw(t); }
  void i32(int32_t v) { char t[12]; snprintf(t, sizeof(t), "%ld", static_cast<long>(v)); raw(t); }
  void f(double v, int places) { char t[24]; snprintf(t, sizeof(t), "%.*f", places, v); raw(t); }
  void boolean(bool v) { raw(v ? "true" : "false"); }
  void hex(const uint8_t* b, size_t n) {
    char t[2 * PUB_KEY_SIZE + 1];
    if (n > PUB_KEY_SIZE) n = PUB_KEY_SIZE;
    mesh::Utils::toHex(t, b, n);
    str(t);
  }

  size_t mark() const { return _len; }
  void rewind(size_t m) { _len = m; full = false; if (_cap) _buf[_len] = 0; }
  // Room left, keeping `reserve` bytes for closing brackets.
  bool roomFor(size_t n, size_t reserve) const { return !full && _len + n + reserve < _cap; }

  bool full;

private:
  void put(const char* s, size_t n) {
    if (full || _len + n + 1 > _cap) { full = true; return; }
    memcpy(&_buf[_len], s, n);
    _len += n;
    _buf[_len] = 0;
  }
  char* _buf;
  size_t _cap;
  size_t _len;
};

bool queryValue(const char* query, const char* key, char* out, size_t out_size) {
  return query != nullptr && httpd_query_key_value(query, key, out, out_size) == ESP_OK;
}

void error(Json& j, int* status, int code, const char* message) {
  j.rewind(0);
  j.raw("{");
  j.key("error");
  j.str(message);
  j.raw("}");
  *status = code;
}

// True when the `len` bytes of `s` are whole UTF-8 characters with no NUL.
bool isValidUtf8(const char* s, size_t len) {
  size_t i = 0;
  while (i < len) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    size_t extra;
    if (c == 0) return false;
    if (c < 0x80) extra = 0;
    else if ((c >> 5) == 0x6) extra = 1;
    else if ((c >> 4) == 0xE) extra = 2;
    else if ((c >> 3) == 0x1E) extra = 3;
    else return false;
    if (extra > 0 && i + extra >= len) return false;  // cut short
    for (size_t k = 1; k <= extra; k++) {
      if ((static_cast<unsigned char>(s[i + k]) >> 6) != 0x2) return false;
    }
    i += extra + 1;
  }
  return true;
}

const char* statusName(uint8_t st) {
  switch (st) {
    case FarscapeMsg::PENDING: return "pending";
    case FarscapeMsg::DELIVERED: return "delivered";
    case FarscapeMsg::UNCONFIRMED: return "unconfirmed";
    case FarscapeMsg::FAILED: return "failed";
    default: return "";
  }
}

}  // namespace

const char* MyMesh::webSend(const char* to, const char* body, size_t body_len, int* status) {
  *status = 400;
  if (body_len == 0) {
    return "missing destination or text";
  }
  if (!isValidUtf8(body, body_len)) {
    return "text is not valid UTF-8";
  }
  char text[MAX_TEXT_LEN + 1];
  const uint32_t ts = getRTCClock()->getCurrentTimeUnique();
  if (to[0] == 'c') {
    int idx = atoi(&to[1]);
    ChannelDetails ch;
    if (!getChannel(idx, ch) || ch.name[0] == 0) {
      *status = 404;
      return "no such channel";
    }
    int limit = MAX_TEXT_LEN - (int)strlen(_prefs.node_name) - 2;
    if ((int)body_len > limit) {
      return "text too long for one channel message";
    }
    memcpy(text, body, body_len);
    text[body_len] = 0;
    if (!sendGroupMessage(ts, ch.channel, _prefs.node_name, text, body_len)) {
      *status = 503;
      return "radio busy, try again";
    }
    farscape.recordOutgoingChannel(idx, _prefs.node_name, ts, text);
  } else if (to[0] == 'd' && strlen(&to[1]) == 2 * PUB_KEY_SIZE) {
    uint8_t key[PUB_KEY_SIZE];
    if (!mesh::Utils::fromHex(key, PUB_KEY_SIZE, &to[1])) {
      return "bad contact key";
    }
    ContactInfo* c = lookupContactByPubKey(key, PUB_KEY_SIZE);
    if (c == NULL) {
      *status = 404;
      return "no such contact";
    }
    if (body_len > MAX_TEXT_LEN) {
      return "text too long for one message";
    }
    memcpy(text, body, body_len);
    text[body_len] = 0;
    uint32_t expected_ack = 0, est_timeout = 0;
    int result = sendMessage(*c, ts, 0, text, expected_ack, est_timeout);
    farscape.recordOutgoingDirect(c->id.pub_key, c->name, ts, text, result == MSG_SEND_FAILED ? 0 : expected_ack,
                                  est_timeout, result == MSG_SEND_FAILED);
    if (result == MSG_SEND_FAILED) {
      *status = 503;
      return "could not send, try again";
    }
  } else {
    return "bad destination";
  }
  *status = 200;
  return nullptr;
}

void MyMesh::runCli(const char* command, char* reply, size_t reply_size) {
  char cmd[sizeof(cli_command) + 64];
  char out[192];
  out[0] = 0;
  StrHelper::strncpy(cmd, command, sizeof(cmd));
  if (!handleCommand(cmd, 0, out)) {
    StrHelper::strncpy(out, "Unknown command", sizeof(out));
  }
  StrHelper::strncpy(reply, out, reply_size);
  // set name, set radio, set tx and the like: a connected app shows the node's name and radio from SELF_INFO
  if (strncmp(command, "set ", 4) == 0) pushSelfInfoToApp();
}

void MyMesh::pushChannelToApp(int idx) {
  if (!_serial->isConnected()) return;
  ChannelDetails ch;
  if (!getChannel(idx, ch)) return;
  int i = 0;
  out_frame[i++] = kRespChannelInfo;
  out_frame[i++] = (uint8_t)idx;
  memset(&out_frame[i], 0, 32);
  StrHelper::strncpy((char*)&out_frame[i], ch.name, 32);
  i += 32;
  memcpy(&out_frame[i], ch.channel.secret, 16);  // as CMD_GET_CHANNEL: 128-bit keys only
  i += 16;
  _serial->writeFrame(out_frame, i);
}

void MyMesh::pushSelfInfoToApp() {
  if (!_serial->isConnected()) return;
  // laid out as MyMesh.cpp's answer to CMD_APP_START
  int i = 0;
  out_frame[i++] = kRespSelfInfo;
  out_frame[i++] = ADV_TYPE_CHAT;
  out_frame[i++] = _prefs.tx_power_dbm;
  out_frame[i++] = MAX_LORA_TX_POWER;
  memcpy(&out_frame[i], self_id.pub_key, PUB_KEY_SIZE);
  i += PUB_KEY_SIZE;
  int32_t lat = sensors.node_lat * 1000000.0;
  int32_t lon = sensors.node_lon * 1000000.0;
  memcpy(&out_frame[i], &lat, 4);
  i += 4;
  memcpy(&out_frame[i], &lon, 4);
  i += 4;
  out_frame[i++] = _prefs.multi_acks;
  out_frame[i++] = _prefs.advert_loc_policy;
  out_frame[i++] = (_prefs.telemetry_mode_env << 4) | (_prefs.telemetry_mode_loc << 2) | (_prefs.telemetry_mode_base);
  out_frame[i++] = _prefs.manual_add_contacts;
  uint32_t freq = _prefs.freq * 1000;
  memcpy(&out_frame[i], &freq, 4);
  i += 4;
  uint32_t bw = _prefs.bw * 1000;
  memcpy(&out_frame[i], &bw, 4);
  i += 4;
  out_frame[i++] = _prefs.sf;
  out_frame[i++] = _prefs.cr;
  int tlen = strlen(_prefs.node_name);
  memcpy(&out_frame[i], _prefs.node_name, tlen);
  i += tlen;
  _serial->writeFrame(out_frame, i);
}

bool MyMesh::handleWebApi(bool is_post, const char* op, const char* query, const char* body, size_t body_len,
                          char* reply, size_t reply_size, int* status) {
  Json j(reply, reply_size);
  *status = 200;

  if (!is_post && strcmp(op, "state") == 0) {
    j.raw("{");
    j.key("boot"); j.u32(farscape.bootId());
    j.raw(","); j.key("rev"); j.u32(farscape.latestRev());
    j.raw(","); j.key("cfg"); j.u32(farscape.configRev());
    j.raw(","); j.key("name"); j.str(_prefs.node_name);
    j.raw(","); j.key("key"); j.hex(self_id.pub_key, PUB_KEY_SIZE);
    j.raw(","); j.key("time"); j.u32(getRTCClock()->getCurrentTime());
    j.raw(","); j.key("version"); j.str(FIRMWARE_VERSION);
    j.raw(","); j.key("radio"); j.raw("{");
    j.key("freq"); j.f(_prefs.freq, 3);
    j.raw(","); j.key("bw"); j.f(_prefs.bw, 1);
    j.raw(","); j.key("sf"); j.u32(_prefs.sf);
    j.raw(","); j.key("cr"); j.u32(_prefs.cr);
    j.raw(","); j.key("tx"); j.i32(_prefs.tx_power_dbm);
    j.raw("}");
    NetworkService& net = farscape.network();
    j.raw(","); j.key("wifi"); j.raw("{");
    j.key("ssid"); j.str(net.getWifiSSID());
    j.raw(","); j.key("connected"); j.boolean(net.isWifiConnected());
    j.raw(","); j.key("ip"); j.str(net.isWifiConnected() ? WiFi.localIP().toString().c_str() : "");
    j.raw(","); j.key("setupNetwork"); j.boolean(net.isSetupApActive());
    j.raw(","); j.key("setupNetworkAllowed"); j.boolean(net.isSetupApEnabled());
    j.raw(","); j.key("apName"); j.str(net.getSetupApSsid());
    j.raw(","); j.key("apAlways"); j.boolean(net.isApAlways());
    j.raw(","); j.key("apPassword"); j.boolean(net.hasApPassword());
    j.raw("}");
    j.raw(","); j.key("tz"); j.i32(farscape.tzMinutes());
    j.raw(","); j.key("defaultPassword"); j.boolean(farscape.isDefaultPassword());
    j.raw(","); j.key("historySize"); j.u32(farscape.historyCapacity());
    j.raw(","); j.key("limits"); j.raw("{");
    j.key("direct"); j.u32(MAX_TEXT_LEN);
    j.raw(","); j.key("channel"); j.i32(MAX_TEXT_LEN - (int)strlen(_prefs.node_name) - 2);
    j.raw("}");
    j.raw(","); j.key("contacts"); j.i32(getNumContacts());
    j.raw(","); j.key("maxContacts"); j.i32(MAX_CONTACTS);
    j.raw(","); j.key("appConnected"); j.boolean(_serial->isConnected());
    j.raw(","); j.key("autoAdd"); j.raw("{");
    j.key("manual"); j.boolean((_prefs.manual_add_contacts & 1) != 0);
    j.raw(","); j.key("config"); j.u32(_prefs.autoadd_config);
    j.raw(","); j.key("hops"); j.u32(_prefs.autoadd_max_hops);
    j.raw("}");
#if defined(FARSCAPE_MQTT_BRIDGE)
    j.raw(","); j.key("mqtt"); j.raw("{"); j.key("unlocked"); j.boolean(farscape.isMqttPageOn()); j.raw("}");
#endif
    j.raw(","); j.key("channels"); j.raw("[");
    bool first = true;
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
      ChannelDetails ch;
      if (!getChannel(i, ch) || ch.name[0] == 0) continue;
      if (!first) j.raw(",");
      first = false;
      j.raw("{"); j.key("i"); j.i32(i); j.raw(","); j.key("name"); j.str(ch.name, sizeof(ch.name)); j.raw("}");
    }
    j.raw("]}");
    if (j.full) error(j, status, 500, "reply too large");
    return true;
  }

  if (!is_post && strcmp(op, "contacts") == 0) {
    char v[12];
    int offset = queryValue(query, "offset", v, sizeof(v)) ? atoi(v) : 0;
    int total = getNumContacts();
    if (offset < 0) offset = 0;
    j.raw("{"); j.key("total"); j.i32(total); j.raw(","); j.key("items"); j.raw("[");
    int idx = offset;
    bool first = true;
    for (; idx < total; idx++) {
      ContactInfo c;
      if (!getSavedContact(idx, c)) continue;
      size_t m = j.mark();
      if (!first) j.raw(",");
      j.raw("{"); j.key("key"); j.hex(c.id.pub_key, PUB_KEY_SIZE);
      j.raw(","); j.key("name"); j.str(c.name, sizeof(c.name));
      j.raw(","); j.key("type"); j.u32(c.type);
      j.raw(","); j.key("heard"); j.u32(c.last_advert_timestamp);
      j.raw(","); j.key("direct"); j.boolean(c.out_path_len != OUT_PATH_UNKNOWN);
      j.raw(","); j.key("fav"); j.boolean(c.isFav());
      j.raw("}");
      if (!j.roomFor(0, 32)) { j.rewind(m); break; }
      first = false;
    }
    j.raw("],"); j.key("next");
    if (idx < total) j.i32(idx); else j.raw("null");
    j.raw("}");
    return true;
  }

  if (!is_post && strcmp(op, "messages") == 0) {
    char v[12];
    uint32_t since = queryValue(query, "since", v, sizeof(v)) ? strtoul(v, nullptr, 10) : 0;
    j.raw("{"); j.key("boot"); j.u32(farscape.bootId());
    j.raw(","); j.key("rev"); j.u32(farscape.latestRev());
    // so the page reads the channels, settings and contacts again when an app (or the device's screen) changes them
    j.raw(","); j.key("cfg"); j.u32(farscape.configRev());
    j.raw(","); j.key("contacts"); j.i32(getNumContacts());
    j.raw(","); j.key("ctr"); j.u32(farscape.contactsRev());
    j.raw(","); j.key("rd"); j.u32(farscape.readRev());
    j.raw(","); j.key("items"); j.raw("[");
    bool more = false;
    bool first = true;
    uint32_t cursor = since;
    const int n = farscape.historyCount();
    while (true) {
      // next message changed after `cursor`, in change order
      const FarscapeMsg* next = nullptr;
      for (int i = 0; i < n; i++) {
        const FarscapeMsg* m = farscape.historyAt(i);
        if (m->rev > cursor && (next == nullptr || m->rev < next->rev)) next = m;
      }
      if (next == nullptr) break;
      size_t mk = j.mark();
      if (!first) j.raw(",");
      j.raw("{"); j.key("seq"); j.u32(next->seq);
      j.raw(","); j.key("rev"); j.u32(next->rev);
      if (next->kind == FarscapeMsg::DELETED) {
        // its conversation's history was cleared: browsers drop it
        j.raw(","); j.key("del"); j.boolean(true);
        j.raw("}");
        if (!j.roomFor(0, 32)) { j.rewind(mk); more = true; break; }
        first = false;
        cursor = next->rev;
        continue;
      }
      j.raw(","); j.key("ts"); j.u32(next->ts);
      j.raw(","); j.key("out"); j.boolean(next->out != 0);
      if (next->status != FarscapeMsg::NONE) { j.raw(","); j.key("st"); j.str(statusName(next->status)); }
      if (next->kind == FarscapeMsg::CHANNEL) {
        j.raw(","); j.key("ch"); j.u32(next->channel);
      } else {
        j.raw(","); j.key("peer"); j.hex(next->peer, PUB_KEY_SIZE);
      }
      j.raw(","); j.key("name"); j.str(next->name, sizeof(next->name));
      j.raw(","); j.key("text"); j.str(next->text, sizeof(next->text));
      j.raw("}");
      if (!j.roomFor(0, 32)) { j.rewind(mk); more = true; break; }
      first = false;
      cursor = next->rev;
    }
    j.raw("],"); j.key("cursor"); j.u32(cursor);
    j.raw(","); j.key("more"); j.boolean(more);
    j.raw("}");
    return true;
  }

  if (!is_post && strcmp(op, "reads") == 0) {
    // The read marks the device keeps for every browser and its screen: {"rev":n,"c":{"<slot>":seq},"d":{"<16 hex
    // digits of the key>":seq}}
    j.raw("{"); j.key("rev"); j.u32(farscape.readRev());
    j.raw(","); j.key("floor"); j.u32(farscape.readFloor());  // everything up to here counts as read
    j.raw(","); j.key("c"); j.raw("{");
    bool first = true;
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
      const uint32_t seq = farscape.readMark(true, (uint8_t)i, nullptr);
      if (seq == 0) continue;
      if (!first) j.raw(",");
      first = false;
      char k[8];
      snprintf(k, sizeof(k), "%d", i);
      j.key(k); j.u32(seq);
    }
    j.raw("},"); j.key("d"); j.raw("{");
    first = true;
    const FarscapeWeb::ReadMark* dm = farscape.directReadMarks();
    for (int i = 0; i < FarscapeWeb::kReadMarks; i++) {
      if (dm[i].seq == 0) continue;
      if (!first) j.raw(",");
      first = false;
      char k[17];
      mesh::Utils::toHex(k, dm[i].key, sizeof(dm[i].key));
      j.key(k); j.u32(dm[i].seq);
    }
    j.raw("}}");
    return true;
  }

  if (!is_post) {
    return false;
  }

  if (strcmp(op, "read") == 0) {
    // ?to=c<slot>|d<64 hex digits>&seq=<the newest message seen>
    char to[72], v[12];
    uint32_t seq = queryValue(query, "seq", v, sizeof(v)) ? strtoul(v, nullptr, 10) : 0;
    if (!queryValue(query, "to", to, sizeof(to)) || seq == 0) {
      error(j, status, 400, "missing conversation or seq");
      return true;
    }
    if (to[0] == 'c' && to[1] != 0) {
      farscape.markRead(true, (uint8_t)atoi(&to[1]), nullptr, seq);
    } else {
      uint8_t key[PUB_KEY_SIZE];
      if (to[0] != 'd' || strlen(&to[1]) != 2 * PUB_KEY_SIZE || !mesh::Utils::fromHex(key, PUB_KEY_SIZE, &to[1])) {
        error(j, status, 400, "bad conversation");
        return true;
      }
      farscape.markRead(false, 0, key, seq);
    }
    j.raw("{\"ok\":true,\"rd\":"); j.u32(farscape.readRev()); j.raw("}");
    return true;
  }

  if (strcmp(op, "send") == 0) {
    char to[72];
    if (!queryValue(query, "to", to, sizeof(to)) || body_len == 0) {
      error(j, status, 400, "missing destination or text");
      return true;
    }
    const char* why = webSend(to, body, body_len, status);
    if (why != nullptr) {
      error(j, status, *status, why);
      return true;
    }
    j.raw("{\"ok\":true}");
    return true;
  }

  if (strcmp(op, "channel-add") == 0) {
    // body: "<name>" for a #hashtag channel, or "<name>\n<32 hex digit secret>"
    char line[96];
    size_t n = body_len < sizeof(line) - 1 ? body_len : sizeof(line) - 1;
    memcpy(line, body, n);
    line[n] = 0;
    char* secret_hex = strchr(line, '\n');
    if (secret_hex != nullptr) *secret_hex++ = 0;
    ChannelDetails ch;
    memset(&ch, 0, sizeof(ch));
    if (line[0] == 0 || strlen(line) >= sizeof(ch.name)) {
      error(j, status, 400, "channel name must be 1 to 31 bytes");
      return true;
    }
    StrHelper::strncpy(ch.name, line, sizeof(ch.name));
    if (secret_hex != nullptr && secret_hex[0] != 0) {
      if (strlen(secret_hex) != 32 || !mesh::Utils::fromHex(ch.channel.secret, 16, secret_hex)) {
        error(j, status, 400, "secret must be 32 hex digits");
        return true;
      }
    } else if (line[0] == '#') {
      uint8_t hash[32];
      mesh::Utils::sha256(hash, sizeof(hash), reinterpret_cast<const uint8_t*>(line), strlen(line));
      memcpy(ch.channel.secret, hash, 16);
    } else {
      error(j, status, 400, "private channels need a secret; hashtag channels start with #");
      return true;
    }
    int free_idx = -1;
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
      ChannelDetails existing;
      if (!getChannel(i, existing)) continue;
      if (existing.name[0] == 0) {
        if (free_idx < 0) free_idx = i;
      } else if (memcmp(existing.channel.secret, ch.channel.secret, 16) == 0) {
        error(j, status, 409, "that channel is already added");
        return true;
      }
    }
    if (free_idx < 0 || !setChannel(free_idx, ch)) {
      error(j, status, 409, "no free channel slots");
      return true;
    }
    saveChannels();
    pushChannelToApp(free_idx);
    j.raw("{\"ok\":true,\"i\":"); j.i32(free_idx); j.raw("}");
    return true;
  }

  if (strcmp(op, "channel-remove") == 0) {
    char v[8];
    int idx = queryValue(query, "i", v, sizeof(v)) ? atoi(v) : -1;
    ChannelDetails ch;
    if (idx < 0 || !getChannel(idx, ch) || ch.name[0] == 0) {
      error(j, status, 404, "no such channel");
      return true;
    }
    memset(&ch, 0, sizeof(ch));
    setChannel(idx, ch);
    saveChannels();
    pushChannelToApp(idx);
    j.raw("{\"ok\":true}");
    return true;
  }

  if (strcmp(op, "contact-add") == 0) {
    // ?key=<64 hex digits>&type=<1 companion, 2 repeater, 3 room server, 4 sensor>, body: the name
    char hex[2 * PUB_KEY_SIZE + 2], v[4];
    uint8_t key[PUB_KEY_SIZE];
    if (!queryValue(query, "key", hex, sizeof(hex)) || strlen(hex) != 2 * PUB_KEY_SIZE ||
        !mesh::Utils::fromHex(key, PUB_KEY_SIZE, hex)) {
      error(j, status, 400, "public key must be 64 hex digits");
      return true;
    }
    int type = queryValue(query, "type", v, sizeof(v)) ? atoi(v) : 0;
    if (type < ADV_TYPE_CHAT || type > ADV_TYPE_SENSOR) {
      error(j, status, 400, "type must be 1 to 4");
      return true;
    }
    ContactInfo c;
    memset((void*)&c, 0, sizeof(c));
    if (body_len == 0 || body_len >= sizeof(c.name) || !isValidUtf8(body, body_len)) {
      error(j, status, 400, "name must be 1 to 31 bytes of UTF-8");
      return true;
    }
    for (size_t i = 0; i < body_len; i++) {
      if (static_cast<unsigned char>(body[i]) < 0x20) {
        error(j, status, 400, "name can't contain control characters");
        return true;
      }
    }
    bool zero = true;
    for (int i = 0; i < PUB_KEY_SIZE; i++) zero = zero && key[i] == 0;
    if (zero || memcmp(key, self_id.pub_key, PUB_KEY_SIZE) == 0) {
      error(j, status, 400, "that public key can't be added");
      return true;
    }
    if (lookupContactByPubKey(key, PUB_KEY_SIZE) != NULL) {
      error(j, status, 409, "already in your contacts");
      return true;
    }
    memcpy(c.id.pub_key, key, PUB_KEY_SIZE);
    memcpy(c.name, body, body_len);
    c.name[body_len] = 0;
    c.type = type;
    c.out_path_len = OUT_PATH_UNKNOWN;  // sent by flood until a path is learned
    c.lastmod = getRTCClock()->getCurrentTime();
    if (!addContact(c)) {
      error(j, status, 409, "the contact list is full");
      return true;
    }
    dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
    if (_serial->isConnected()) writeContactRespFrame(kPushNewContact, c);
    j.raw("{\"ok\":true}");
    return true;
  }

  if (strcmp(op, "contact-remove") == 0) {
    char hex[2 * PUB_KEY_SIZE + 2];
    uint8_t key[PUB_KEY_SIZE];
    if (!queryValue(query, "key", hex, sizeof(hex)) || strlen(hex) != 2 * PUB_KEY_SIZE ||
        !mesh::Utils::fromHex(key, PUB_KEY_SIZE, hex)) {
      error(j, status, 400, "bad contact key");
      return true;
    }
    ContactInfo* c = lookupContactByPubKey(key, PUB_KEY_SIZE);
    if (c == NULL || !removeContact(*c)) {
      error(j, status, 404, "no such contact");
      return true;
    }
    _store->deleteBlobByKey(key, PUB_KEY_SIZE);
    dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
    if (_serial->isConnected()) {
      out_frame[0] = kPushContactDeleted;
      memcpy(&out_frame[1], key, PUB_KEY_SIZE);
      _serial->writeFrame(out_frame, 1 + PUB_KEY_SIZE);
    }
    j.raw("{\"ok\":true}");
    return true;
  }

  if (strcmp(op, "history-clear") == 0) {
    // ?to=c<slot> or d<64 hex digits>: the conversation's messages leave the device's history
    char to[72];
    int n;
    if (!queryValue(query, "to", to, sizeof(to))) {
      error(j, status, 400, "missing conversation");
      return true;
    }
    if (to[0] == 'c' && to[1] != 0) {
      n = farscape.clearConversation(true, (uint8_t)atoi(&to[1]), nullptr);
    } else {
      uint8_t key[PUB_KEY_SIZE];
      if (to[0] != 'd' || strlen(&to[1]) != 2 * PUB_KEY_SIZE || !mesh::Utils::fromHex(key, PUB_KEY_SIZE, &to[1])) {
        error(j, status, 400, "bad conversation");
        return true;
      }
      n = farscape.clearConversation(false, 0, key);
    }
    j.raw("{\"ok\":true,\"cleared\":"); j.i32(n); j.raw("}");
    return true;
  }

  if (strcmp(op, "autoadd") == 0) {
    // ?manual=0|1&config=<bits: 1 overwrite oldest, 2 companions, 4 repeaters, 8 room servers, 16 sensors>&hops=<0-64>
    char v[8];
    if (!queryValue(query, "manual", v, sizeof(v))) {
      error(j, status, 400, "missing settings");
      return true;
    }
    bool manual = v[0] == '1';
    int config = queryValue(query, "config", v, sizeof(v)) ? atoi(v) : _prefs.autoadd_config;
    int hops = queryValue(query, "hops", v, sizeof(v)) ? atoi(v) : _prefs.autoadd_max_hops;
    if (config < 0 || config > 31 || hops < 0 || hops > 64) {
      error(j, status, 400, "bad settings");
      return true;
    }
    _prefs.manual_add_contacts = (_prefs.manual_add_contacts & ~1) | (manual ? 1 : 0);
    _prefs.autoadd_config = config;
    _prefs.autoadd_max_hops = hops;
    savePrefs();
    pushSelfInfoToApp();  // carries manual_add_contacts
    j.raw("{\"ok\":true}");
    return true;
  }

  if (strcmp(op, "advert") == 0) {
    char v[4];
    bool flood = queryValue(query, "flood", v, sizeof(v)) && v[0] == '1';
    mesh::Packet* pkt = _prefs.advert_loc_policy == ADVERT_LOC_NONE
                            ? createSelfAdvert(_prefs.node_name)
                            : createSelfAdvert(_prefs.node_name, sensors.node_lat, sensors.node_lon);
    if (pkt == NULL) {
      error(j, status, 503, "radio busy, try again");
      return true;
    }
    if (flood) {
      TransportKey default_scope;
      memcpy(&default_scope.key, _prefs.default_scope_key, sizeof(default_scope.key));
      sendFloodScoped(default_scope, pkt, 0);
    } else {
      sendZeroHop(pkt);
    }
    j.raw("{\"ok\":true}");
    return true;
  }

  if (strcmp(op, "clock") == 0) {
    // the browser's clock, used when the device has no network time (e.g. on the setup network)
    char v[16];
    uint32_t t = queryValue(query, "t", v, sizeof(v)) ? strtoul(v, nullptr, 10) : 0;
    if (t < kMinSaneEpoch) {
      error(j, status, 400, "bad time");
      return true;
    }
    if (farscape.network().hasTimeSync()) {
      j.raw("{\"ok\":true,\"ignored\":true}");  // network time wins
      return true;
    }
    getRTCClock()->setCurrentTime(t);
    j.raw("{\"ok\":true}");
    return true;
  }

#if defined(FARSCAPE_MQTT_BRIDGE)
  if (handleBridgeApi(is_post, op, query, body, body_len, reply, reply_size, status)) return true;
#endif
  return false;
}

#if defined(FARSCAPE_MQTT_BRIDGE)
// ---------- MQTT mesh bridge (hidden: the /mqtt page, turned on from the version line in the web page's Settings, or
// by typing skippy on the T-Deck's Device screen)

namespace {

constexpr const char* kBridgeFile = "/farscape_mqtt";
constexpr size_t kBridgeTextSize = 512;

bool bridgeHostOk(const char* h) {
  for (; *h; h++) {
    const char c = *h;
    if (!isalnum((unsigned char)c) && c != '.' && c != '-' && c != '_') return false;
  }
  return true;
}

bool printable(const char* s) {
  for (; *s; s++) {
    if ((unsigned char)*s < 0x20 || *s == 0x7f) return false;
  }
  return true;
}

bool setText(char* dest, size_t size, const char* v) {
  if (strlen(v) >= size || !printable(v)) return false;
  StrHelper::strncpy(dest, v, size);
  return true;
}

// Applies one setting. Returns why it can't be used, or nullptr.
const char* applyBridgeSetting(MQTTBridgeConfig& c, bool& unlocked, const char* k, const char* v) {
  if (strcmp(k, "unlocked") == 0) unlocked = v[0] == '1';
  else if (strcmp(k, "enabled") == 0) c.enabled = v[0] == '1';
  else if (strcmp(k, "host") == 0) {
    if (!bridgeHostOk(v) || !setText(c.host, sizeof(c.host), v)) return "use a host name or address only, without http:// or a port";
  } else if (strcmp(k, "port") == 0) {
    const long n = atol(v);
    if (n < 1 || n > 65535) return "use a port from 1 to 65535";
    c.port = (uint16_t)n;
  } else if (strcmp(k, "username") == 0) {
    if (!setText(c.username, sizeof(c.username), v)) return "username too long";
  } else if (strcmp(k, "password") == 0) {
    if (!setText(c.password, sizeof(c.password), v)) return "password too long";
  } else if (strcmp(k, "secret") == 0) {
    // empty: the default
    if (!setText(c.secret, sizeof(c.secret), v[0] ? v : MQTT_BRIDGE_DEFAULT_SECRET)) return "use a bridge secret of up to 15 characters";
  } else if (strcmp(k, "delay") == 0) {
    const long n = atol(v);
    if (n < 0 || n > 10000) return "use a delay from 0 to 10000 ms";
    c.delay_ms = (uint16_t)n;
  } else if (strcmp(k, "source") == 0) {
    if (strcmp(v, "sent") == 0) c.source = MQTTBridgeConfig::kSourceSent;
    else if (strcmp(v, "heard") == 0) c.source = MQTTBridgeConfig::kSourceHeard;
    else return "source is sent or heard";
  } else if (strcmp(k, "toLora") == 0) c.to_lora = v[0] == '1';
  // other keys are ignored, so a newer page or file still works
  return nullptr;
}

// Applies "key=value" lines (the file, or a request's body) in `text`, which it changes.
const char* applyBridgeText(MQTTBridgeConfig& c, bool& unlocked, char* text) {
  char* save = nullptr;
  for (char* line = strtok_r(text, "\n", &save); line != nullptr; line = strtok_r(nullptr, "\n", &save)) {
    const size_t n = strlen(line);
    if (n > 0 && line[n - 1] == '\r') line[n - 1] = 0;
    char* eq = strchr(line, '=');
    if (eq == nullptr) continue;
    *eq = 0;
    const char* why = applyBridgeSetting(c, unlocked, line, eq + 1);
    if (why != nullptr) return why;
  }
  return nullptr;
}

}  // namespace

void MyMesh::loadBridgeSettings() {
  MQTTBridgeConfig c;
  bool unlocked = false;
  FILESYSTEM* fs = _store->getPrimaryFS();
  if (fs != nullptr && fs->exists(kBridgeFile)) {
    File f = fs->open(kBridgeFile, "r");
    if (f) {
      char text[kBridgeTextSize];
      const int n = f.read(reinterpret_cast<uint8_t*>(text), sizeof(text) - 1);
      f.close();
      text[n > 0 ? n : 0] = 0;
      MQTTBridgeConfig read = c;
      if (applyBridgeText(read, unlocked, text) == nullptr) c = read;
    }
  }
  if (!unlocked) c.enabled = false;
  farscape.setMqttPage(unlocked);
  bridge.configure(c);
}

bool MyMesh::saveBridgeSettings() {
  FILESYSTEM* fs = _store->getPrimaryFS();
  if (fs == nullptr) return false;
  File f = fs->open(kBridgeFile, "w");
  if (!f) return false;
  const MQTTBridgeConfig& c = bridge.config();
  f.printf("unlocked=%d\nenabled=%d\nhost=%s\nport=%u\nusername=%s\npassword=%s\nsecret=%s\ndelay=%u\nsource=%s\ntoLora=%d\n",
           farscape.isMqttPageOn() ? 1 : 0, c.enabled ? 1 : 0, c.host, (unsigned)c.port, c.username, c.password,
           c.secret, (unsigned)c.delay_ms, c.source == MQTTBridgeConfig::kSourceHeard ? "heard" : "sent",
           c.to_lora ? 1 : 0);
  f.close();
  return true;
}

bool MyMesh::setBridgeUnlocked(bool on) {
  farscape.setMqttPage(on);
  if (!on && bridge.config().enabled) {  // hidden again: the bridge goes off too
    MQTTBridgeConfig c = bridge.config();
    c.enabled = false;
    bridge.configure(c);
  }
  return saveBridgeSettings();
}

bool MyMesh::handleBridgeApi(bool is_post, const char* op, const char* query, const char* body, size_t body_len,
                             char* reply, size_t reply_size, int* status) {
  Json j(reply, reply_size);
  *status = 200;

  if (is_post && strcmp(op, "mqtt-unlock") == 0) {
    // ?on=1 shows the /mqtt page (the web page's hidden switch, as the T-Deck's); ?on=0 hides it and turns the bridge off
    char v[4];
    if (!queryValue(query, "on", v, sizeof(v))) {
      error(j, status, 400, "missing on");
      return true;
    }
    if (!setBridgeUnlocked(v[0] == '1')) {
      error(j, status, 500, "couldn't save");
      return true;
    }
    j.raw("{\"ok\":true}");
    return true;
  }

  if (strcmp(op, "mqtt") != 0) return false;
  if (!farscape.isMqttPageOn()) {
    error(j, status, 404, "not found");
    return true;
  }

  if (is_post) {
    // body: "key=value" lines (enabled, host, port, username, password, secret, delay, source, toLora); keys left
    // out keep their value, and an empty secret is the default
    char text[FARSCAPE_BRIDGE_BODY_SIZE];
    if (body_len >= sizeof(text)) {
      error(j, status, 413, "too long");
      return true;
    }
    memcpy(text, body, body_len);
    text[body_len] = 0;
    MQTTBridgeConfig c = bridge.config();
    bool unlocked = true;
    const char* why = applyBridgeText(c, unlocked, text);
    if (why != nullptr) {
      error(j, status, 400, why);
      return true;
    }
    if (c.enabled && c.host[0] == 0) {
      error(j, status, 400, "set the broker's host first");
      return true;
    }
    bridge.configure(c);
    if (!saveBridgeSettings()) {
      error(j, status, 500, "couldn't save");
      return true;
    }
    j.raw("{\"ok\":true}");
    return true;
  }

  const MQTTBridgeConfig& c = bridge.config();
  j.raw("{");
  j.key("enabled"); j.boolean(c.enabled);
  j.raw(","); j.key("host"); j.str(c.host);
  j.raw(","); j.key("port"); j.u32(c.port);
  j.raw(","); j.key("username"); j.str(c.username);
  j.raw(","); j.key("password"); j.boolean(c.password[0] != 0);
  // empty while it's the default, so the page can leave it blank
  j.raw(","); j.key("secret"); j.str(strcmp(c.secret, MQTT_BRIDGE_DEFAULT_SECRET) == 0 ? "" : c.secret);
  j.raw(","); j.key("delay"); j.u32(c.delay_ms);
  j.raw(","); j.key("source"); j.str(c.source == MQTTBridgeConfig::kSourceHeard ? "heard" : "sent");
  j.raw(","); j.key("toLora"); j.boolean(c.to_lora);
  j.raw(","); j.key("repeat"); j.boolean(_prefs.isRepeatEn());
  j.raw(","); j.key("topic"); j.str(MQTTBridge::kTopic);
  j.raw(","); j.key("wifi"); j.boolean(farscape.isStationUp());
  j.raw(","); j.key("connected"); j.boolean(bridge.isConnected());
  j.raw(","); j.key("state"); j.str(bridge.stateText());
  j.raw(","); j.key("sent"); j.u32(bridge.sentCount());
  j.raw(","); j.key("received"); j.u32(bridge.receivedCount());
  j.raw(","); j.key("rejected"); j.u32(bridge.rejectedCount());
  j.raw("}");
  return true;
}
#endif

#endif
