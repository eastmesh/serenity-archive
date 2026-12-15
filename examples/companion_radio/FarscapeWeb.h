#pragma once

// Farscape web companion: joins the home Wi-Fi (or opens a setup network), serves a
// small chat interface over HTTPS, and keeps a message history for it.
//
// Threading: the web server runs on its own task. Every request that touches the mesh
// is handed to the main loop through a one-slot mailbox and answered from there, so
// the mesh, contacts and history are only ever touched by the main loop.

#if defined(FARSCAPE_WEB)

#include <Arduino.h>
#include <helpers/NetworkService.h>
#include <helpers/web/WebService.h>
#include <helpers/web/WebPanelServer.h>
#include <helpers/BaseChatMesh.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#ifndef FARSCAPE_HISTORY_SIZE
  #if defined(BOARD_HAS_PSRAM)
    #define FARSCAPE_HISTORY_SIZE 2000   // about 500 KB of PSRAM
  #else
    #define FARSCAPE_HISTORY_SIZE 160    // about 40 KB of internal RAM: what TLS used to need
  #endif
#endif

#ifndef FARSCAPE_DEFAULT_WEB_PASSWORD
  #define FARSCAPE_DEFAULT_WEB_PASSWORD "password"
#endif

class MyMesh;

// One message in the web history.
struct FarscapeMsg {
  uint32_t seq;          // stable id, increases with each new message
  uint32_t rev;          // change counter: set when added and when its status changes
  uint32_t ts;           // sender's timestamp (ours for outgoing)
  uint32_t ack;          // expected ACK for an outgoing direct message, 0 if none
  uint32_t deadline_ms;  // when an unacknowledged direct message stops waiting
  uint8_t kind;          // FarscapeMsg::DIRECT, CHANNEL, or DELETED once its conversation's history is cleared
  uint8_t out;           // 1 when we sent it
  uint8_t status;        // FarscapeMsg::NONE, PENDING, DELIVERED, UNCONFIRMED, FAILED
  uint8_t channel;       // channel slot, for CHANNEL
  uint8_t peer[PUB_KEY_SIZE];  // the other side of a DIRECT conversation
  char name[32];         // who wrote it (channel sender, DM contact or room author)
  char text[MAX_TEXT_LEN + 1];

  enum { DIRECT = 0, CHANNEL = 1, DELETED = 2 };
  enum { NONE = 0, PENDING = 1, DELIVERED = 2, UNCONFIRMED = 3, FAILED = 4 };
};

class FarscapeWeb : public WebPanelCommandRunner {
public:
  FarscapeWeb();

  void begin(FILESYSTEM* fs, MyMesh* mesh, const char* legacy_ssid, const char* legacy_pwd, const uint8_t* self_pub_key);
  void loop();

  // True once the station has an address or the setup network is up.
  bool isNetworkUp() const;
  bool isStationUp() const { return _network.isWifiConnected(); }

  // History hooks, called from the main loop by MyMesh.
  void recordIncomingDirect(const uint8_t* peer, const char* name, uint32_t ts, const char* text);
  void recordIncomingChannel(uint8_t channel, uint32_t ts, const char* text);
  void recordOutgoingDirect(const uint8_t* peer, const char* name, uint32_t ts, const char* text, uint32_t ack,
                            uint32_t timeout_ms, bool failed);
  void recordOutgoingChannel(uint8_t channel, const char* self_name, uint32_t ts, const char* text);
  void onAck(const uint8_t* ack_crc);
  // Marks a conversation's messages deleted (a channel slot, or a contact's key); browsers drop them on their next poll.
  // Returns how many were marked.
  int clearConversation(bool channel, uint8_t channel_idx, const uint8_t* peer);

  // CLI commands this layer owns (wifi.*, web.*, setup.ap). Returns false for others.
  bool handleCommand(const char* command, char* reply, size_t reply_size);

  // History access for the API (main loop only).
  uint32_t bootId() const { return _boot_id; }
  uint32_t latestRev() const { return _rev; }
  // The newest message that was in the history when the device started (kept in flash), or 0.
  uint32_t savedSeq() const { return _loaded_seq; }
  // Counts saves of the channels and settings, whoever made them (an app, this page, the device's screen), so the
  // page and the screen can tell when to read them again.
  uint32_t configRev() const { return _cfg_rev; }
  void noteConfigChange() { _cfg_rev++; }
  // Counts saves of the contacts (added, removed, renamed, a favourite, a new path or advert), by anyone.
  uint32_t contactsRev() const { return _contacts_rev; }
  void noteContactsChange() { _contacts_rev++; }

  // Read marks, shared by every browser and the device's screen: the newest message seq read in a channel slot or a
  // direct conversation (by the contact's key). Kept in flash with the history.
  static constexpr int kReadMarks = 64;
  uint32_t readMark(bool channel, uint8_t channel_idx, const uint8_t* peer) const;
  // Moves a mark forward (never back). Returns true when it moved.
  bool markRead(bool channel, uint8_t channel_idx, const uint8_t* peer, uint32_t seq);
  uint32_t readRev() const { return _read_rev; }
  // Messages up to here count as read everywhere: the history kept from before an update that brought read marks.
  uint32_t readFloor() const { return _read_floor; }
  struct ReadMark {
    uint8_t key[8];
    uint32_t seq;
  };
  const ReadMark* directReadMarks() const { return _read_dm; }
  int historyCapacity() const { return _capacity; }
  int historyCount() const { return _count; }
  const FarscapeMsg* historyAt(int i) const;  // 0 = oldest
  bool isDefaultPassword() const;
  NetworkService& network() { return _network; }
  // Time zone for the e-reader page, in minutes east of UTC.
  int tzMinutes() const { return _tz_minutes; }

  // WebPanelCommandRunner (called on the httpd task)
  void runWebCommand(const char* command, char* reply, size_t reply_size) override;
  const char* getWebAdminPassword() const override { return _password; }
  bool handleWebApi(bool is_post, const char* op, const char* query, const char* body, size_t body_len, char* reply,
                    size_t reply_size, int* status) override;
  bool handleEink(int what, const char* query, const char* body, const char* token, char* reply, size_t reply_size,
                  int* status) override;
  // The hidden /mqtt page (FARSCAPE_MQTT_BRIDGE builds): set on the main loop, read on the httpd task.
  bool isMqttPageOn() const override { return _mqtt_page; }
  void setMqttPage(bool on) { _mqtt_page = on; }

private:
  struct Job {
    bool is_cli;
    int eink;  // -1, or which e-reader page request
    const char* token;
    bool is_post;
    const char* op;
    const char* query;
    const char* body;
    size_t body_len;
    char* reply;
    size_t reply_size;
    int status;
    bool handled;
    volatile bool done;
  };

  bool submit(Job& job);
  void runPendingJob();
  FarscapeMsg* append();
  void touch(FarscapeMsg* m);
  bool loadPassword();
  bool savePassword(const char* pwd);
  void loadTimeZone();
  bool saveTimeZone(int minutes);
  void syncClockFromNetwork();
  // The history is kept in flash, in a file of fixed slots (one a message, by seq), so it survives a restart.
  void loadHistory();
  void saveHistory();
  bool createHistoryFile(uint32_t slots);
  void loadReadMarks();
  void saveReadMarks();

  FILESYSTEM* _fs;
  MyMesh* _mesh;
  NetworkService _network;
  WebService _web;
  FarscapeMsg* _history;
  int _capacity;
  int _head;   // index of the oldest message
  int _count;
  uint32_t _seq;
  uint32_t _rev;
  uint32_t _cfg_rev;
  uint32_t _contacts_rev = 0;
  uint32_t _read_ch[MAX_GROUP_CHANNELS] = {};
  ReadMark _read_dm[kReadMarks] = {};
  uint32_t _read_rev = 0;
  uint32_t _read_floor = 0;
  bool _read_dirty = false;
  unsigned long _read_changed = 0;
  uint32_t _saved_rev = 0;      // changes up to here are in flash
  uint32_t _saved_slots = 0;    // messages the file holds (0: not kept)
  uint32_t _loaded_seq = 0;
  unsigned long _last_save = 0;
  uint32_t _boot_id;
  char _password[33];
  int _tz_minutes;
  unsigned long _last_clock_check;
  uint32_t _last_deadline_check;

  SemaphoreHandle_t _job_mutex;
  SemaphoreHandle_t _job_done;
  SemaphoreHandle_t _submit_mutex;
  Job* volatile _job;
  volatile bool _mqtt_page = false;
};

#endif
