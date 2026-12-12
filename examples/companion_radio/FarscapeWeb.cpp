#if defined(FARSCAPE_WEB)

#include "FarscapeWeb.h"
#include "MyMesh.h"

#include <esp_heap_caps.h>
#include <esp_system.h>
#include <time.h>
#include <helpers/TxtDataHelpers.h>

namespace {

constexpr const char* kPasswordFile = "/farscape_web";
constexpr const char* kTimeZoneFile = "/farscape_tz";

// "+10", "-5:30", "0" (hours east of UTC, in steps of 15 minutes, -12:00 to +14:00) to minutes.
bool parseTimeZone(const char* s, int& minutes) {
  int sign = 1;
  if (*s == '+' || *s == '-') sign = *s++ == '-' ? -1 : 1;
  if (*s < '0' || *s > '9') return false;
  char* end;
  long h = strtol(s, &end, 10);
  long m = 0;
  if (*end == ':') {
    const char* ms = end + 1;
    if (strlen(ms) != 2) return false;
    m = strtol(ms, &end, 10);
  }
  if (*end != 0 || m < 0 || m >= 60 || m % 15 != 0) return false;
  long total = sign * (h * 60 + m);
  if (total < -12 * 60 || total > 14 * 60) return false;
  minutes = static_cast<int>(total);
  return true;
}

void formatTimeZone(int minutes, char* out, size_t out_size) {
  const int a = minutes < 0 ? -minutes : minutes;
  snprintf(out, out_size, "%c%d:%02d", minutes < 0 ? '-' : '+', a / 60, a % 60);
}
constexpr uint32_t kMinSaneEpoch = 1735689600;  // 2025-01-01
constexpr unsigned long kClockCheckMillis = 60000;
constexpr uint32_t kClockDriftSeconds = 30;
constexpr TickType_t kJobWaitTicks = pdMS_TO_TICKS(5000);

void copyName(char* dest, size_t dest_size, const char* src, size_t src_len) {
  size_t n = src_len < dest_size - 1 ? src_len : dest_size - 1;
  memcpy(dest, src, n);
  dest[n] = 0;
}

}  // namespace

FarscapeWeb::FarscapeWeb()
    : _fs(nullptr), _mesh(nullptr), _history(nullptr), _capacity(0), _head(0), _count(0), _seq(0), _rev(0),
      _boot_id(0), _password{0}, _tz_minutes(0), _last_clock_check(0), _last_deadline_check(0), _job_mutex(nullptr), _job_done(nullptr),
      _submit_mutex(nullptr), _job(nullptr) {
}

void FarscapeWeb::begin(FILESYSTEM* fs, MyMesh* mesh, const char* legacy_ssid, const char* legacy_pwd,
                        const uint8_t* self_pub_key) {
  _fs = fs;
  _mesh = mesh;
  _boot_id = esp_random() | 1;  // never 0, so the page can tell "unknown" apart

  _capacity = FARSCAPE_HISTORY_SIZE;
  size_t bytes = sizeof(FarscapeMsg) * _capacity;
  _history = static_cast<FarscapeMsg*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (_history == nullptr) {
    _history = static_cast<FarscapeMsg*>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
  }
  if (_history == nullptr) {
    _capacity = 0;
    Serial.println("[FARSCAPE] no memory for message history");
  }

  _job_mutex = xSemaphoreCreateMutex();
  _submit_mutex = xSemaphoreCreateMutex();
  _job_done = xSemaphoreCreateBinary();

  if (!loadPassword()) {
    StrHelper::strncpy(_password, FARSCAPE_DEFAULT_WEB_PASSWORD, sizeof(_password));
  }
  loadTimeZone();

  _network.begin(fs, 0, legacy_ssid, legacy_pwd);
  char ap_ssid[24];
  snprintf(ap_ssid, sizeof(ap_ssid), "Serenity-%02X%02X", self_pub_key[0], self_pub_key[1]);
  _network.setSetupApSsid(ap_ssid);

  _web.setCommandRunner(this);
  _web.setNetworkStateProvider(&_network);
  _web.begin(fs);
}

void FarscapeWeb::loop() {
  // The web panel is the point of this build, so Wi-Fi is always wanted while it is on.
  const bool web_on = _web.isWebEnabled();
  _network.loop(web_on, web_on);
  _web.loop();
  runPendingJob();

  // Unconfirmed direct messages stop waiting once their deadline passes.
  const uint32_t now_ms = millis();
  if (now_ms - _last_deadline_check < 500) {
    syncClockFromNetwork();
    return;
  }
  _last_deadline_check = now_ms;
  for (int i = 0; i < _count; i++) {
    FarscapeMsg* m = &_history[(_head + i) % _capacity];
    if (m->status == FarscapeMsg::PENDING && (int32_t)(now_ms - m->deadline_ms) >= 0) {
      m->status = FarscapeMsg::UNCONFIRMED;
      touch(m);
    }
  }

  syncClockFromNetwork();
}

bool FarscapeWeb::isNetworkUp() const {
  return _network.isWifiConnected() || _network.isSetupApActive();
}

void FarscapeWeb::syncClockFromNetwork() {
  const unsigned long now_ms = millis();
  if (_last_clock_check != 0 && now_ms - _last_clock_check < kClockCheckMillis) {
    return;
  }
  _last_clock_check = now_ms != 0 ? now_ms : 1;
  if (!_network.hasTimeSync()) {
    return;
  }
  const time_t now = time(nullptr);
  if (now < (time_t)kMinSaneEpoch) {
    return;
  }
  mesh::RTCClock* rtc = _mesh->getRTCClock();
  const uint32_t device = rtc->getCurrentTime();
  const uint32_t net = static_cast<uint32_t>(now);
  if (device + kClockDriftSeconds < net || device > net + kClockDriftSeconds) {
    rtc->setCurrentTime(net);
    Serial.printf("[FARSCAPE] clock set from network time (%lu)\n", static_cast<unsigned long>(net));
  }
}

// ---------- history

FarscapeMsg* FarscapeWeb::append() {
  if (_capacity == 0) {
    return nullptr;
  }
  int idx;
  if (_count < _capacity) {
    idx = (_head + _count) % _capacity;
    _count++;
  } else {
    idx = _head;  // overwrite the oldest
    _head = (_head + 1) % _capacity;
  }
  FarscapeMsg* m = &_history[idx];
  memset(m, 0, sizeof(*m));
  m->seq = ++_seq;
  touch(m);
  return m;
}

void FarscapeWeb::touch(FarscapeMsg* m) {
  m->rev = ++_rev;
}

const FarscapeMsg* FarscapeWeb::historyAt(int i) const {
  if (i < 0 || i >= _count) {
    return nullptr;
  }
  return &_history[(_head + i) % _capacity];
}

void FarscapeWeb::recordIncomingDirect(const uint8_t* peer, const char* name, uint32_t ts, const char* text) {
  FarscapeMsg* m = append();
  if (m == nullptr) return;
  m->kind = FarscapeMsg::DIRECT;
  m->ts = ts;
  memcpy(m->peer, peer, PUB_KEY_SIZE);
  StrHelper::strncpy(m->name, name != nullptr ? name : "", sizeof(m->name));
  StrHelper::strncpy(m->text, text, sizeof(m->text));
}

void FarscapeWeb::recordIncomingChannel(uint8_t channel, uint32_t ts, const char* text) {
  FarscapeMsg* m = append();
  if (m == nullptr) return;
  m->kind = FarscapeMsg::CHANNEL;
  m->channel = channel;
  m->ts = ts;
  // Channel text arrives as "<sender>: <message>".
  const char* sep = strstr(text, ": ");
  if (sep != nullptr && sep - text > 0 && sep - text < (ptrdiff_t)sizeof(m->name)) {
    copyName(m->name, sizeof(m->name), text, sep - text);
    StrHelper::strncpy(m->text, sep + 2, sizeof(m->text));
  } else {
    StrHelper::strncpy(m->text, text, sizeof(m->text));
  }
}

void FarscapeWeb::recordOutgoingDirect(const uint8_t* peer, const char* name, uint32_t ts, const char* text,
                                       uint32_t ack, uint32_t timeout_ms, bool failed) {
  // An app retry re-sends the same message with the same timestamp: update that entry
  // (it gets a new expected ACK) instead of adding a copy.
  FarscapeMsg* m = nullptr;
  for (int i = _count - 1; i >= 0 && i >= _count - 32; i--) {
    FarscapeMsg* e = &_history[(_head + i) % _capacity];
    if (e->out && e->kind == FarscapeMsg::DIRECT && e->ts == ts && memcmp(e->peer, peer, PUB_KEY_SIZE) == 0 &&
        strncmp(e->text, text, MAX_TEXT_LEN) == 0) {
      m = e;
      touch(m);
      break;
    }
  }
  if (m == nullptr) {
    m = append();
  }
  if (m == nullptr) return;
  m->kind = FarscapeMsg::DIRECT;
  m->out = 1;
  m->ts = ts;
  m->ack = ack;
  memcpy(m->peer, peer, PUB_KEY_SIZE);
  StrHelper::strncpy(m->name, name != nullptr ? name : "", sizeof(m->name));
  StrHelper::strncpy(m->text, text, sizeof(m->text));
  if (failed) {
    m->status = FarscapeMsg::FAILED;
  } else if (ack != 0) {
    m->status = FarscapeMsg::PENDING;
    m->deadline_ms = millis() + timeout_ms;
  }
}

void FarscapeWeb::recordOutgoingChannel(uint8_t channel, const char* self_name, uint32_t ts, const char* text) {
  FarscapeMsg* m = append();
  if (m == nullptr) return;
  m->kind = FarscapeMsg::CHANNEL;
  m->out = 1;
  m->channel = channel;
  m->ts = ts;
  StrHelper::strncpy(m->name, self_name, sizeof(m->name));
  StrHelper::strncpy(m->text, text, sizeof(m->text));
}

void FarscapeWeb::onAck(const uint8_t* ack_crc) {
  uint32_t ack;
  memcpy(&ack, ack_crc, 4);
  if (ack == 0) return;
  for (int i = _count - 1; i >= 0; i--) {
    FarscapeMsg* m = &_history[(_head + i) % _capacity];
    if (m->out && m->ack == ack) {
      if (m->status != FarscapeMsg::DELIVERED) {
        m->status = FarscapeMsg::DELIVERED;
        touch(m);
      }
      return;
    }
  }
}

int FarscapeWeb::clearConversation(bool channel, uint8_t channel_idx, const uint8_t* peer) {
  int n = 0;
  for (int i = 0; i < _count; i++) {
    FarscapeMsg* m = &_history[(_head + i) % _capacity];
    bool match = channel ? m->kind == FarscapeMsg::CHANNEL && m->channel == channel_idx
                         : m->kind == FarscapeMsg::DIRECT && memcmp(m->peer, peer, PUB_KEY_SIZE) == 0;
    if (!match) continue;
    m->kind = FarscapeMsg::DELETED;
    m->status = FarscapeMsg::NONE;  // no longer waits for an ACK
    m->ack = 0;
    m->name[0] = 0;
    m->text[0] = 0;
    touch(m);
    n++;
  }
  return n;
}

// ---------- password

bool FarscapeWeb::loadPassword() {
  if (_fs == nullptr || !_fs->exists(kPasswordFile)) {
    return false;
  }
  File f = _fs->open(kPasswordFile, "r");
  if (!f) return false;
  char buf[sizeof(_password)];
  int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  if (n <= 0) return false;
  buf[n] = 0;
  StrHelper::strncpy(_password, buf, sizeof(_password));
  return _password[0] != 0;
}

bool FarscapeWeb::savePassword(const char* pwd) {
  if (_fs == nullptr) return false;
  File f = _fs->open(kPasswordFile, "w");
  if (!f) return false;
  f.write(reinterpret_cast<const uint8_t*>(pwd), strlen(pwd));
  f.close();
  StrHelper::strncpy(_password, pwd, sizeof(_password));
  return true;
}

void FarscapeWeb::loadTimeZone() {
  if (_fs == nullptr || !_fs->exists(kTimeZoneFile)) {
    return;
  }
  File f = _fs->open(kTimeZoneFile, "r");
  if (!f) return;
  char buf[12];
  int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  if (n <= 0) return;
  buf[n] = 0;
  int minutes;
  if (parseTimeZone(buf, minutes)) {
    _tz_minutes = minutes;
  }
}

bool FarscapeWeb::saveTimeZone(int minutes) {
  if (_fs == nullptr) return false;
  char buf[12];
  formatTimeZone(minutes, buf, sizeof(buf));
  File f = _fs->open(kTimeZoneFile, "w");
  if (!f) return false;
  f.write(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  f.close();
  _tz_minutes = minutes;
  return true;
}

bool FarscapeWeb::isDefaultPassword() const {
  return strcmp(_password, FARSCAPE_DEFAULT_WEB_PASSWORD) == 0;
}

// ---------- CLI

bool FarscapeWeb::handleCommand(const char* command, char* reply, size_t reply_size) {
  if (memcmp(command, "set wifi.ssid ", 14) == 0) {
    snprintf(reply, reply_size, _network.setWifiSSID(&command[14]) ? "OK - connecting to %s" : "Err - bad wifi.ssid",
             &command[14]);
  } else if (strcmp(command, "set wifi.ssid") == 0 || strcmp(command, "set wifi.clear") == 0) {
    _network.setWifiSSID("");
    _network.setWifiPassword("");
    snprintf(reply, reply_size, "OK - Wi-Fi forgotten");
  } else if (memcmp(command, "set wifi.pwd ", 13) == 0 || strcmp(command, "set wifi.pwd") == 0) {
    const char* pwd = command[12] == ' ' ? &command[13] : "";
    snprintf(reply, reply_size, "%s", _network.setWifiPassword(pwd) ? "OK" : "Err - bad wifi.pwd");
  } else if (strcmp(command, "get wifi.ssid") == 0) {
    snprintf(reply, reply_size, "> %s", _network.getWifiSSID()[0] ? _network.getWifiSSID() : "(not set)");
  } else if (strcmp(command, "get wifi.pwd") == 0) {
    snprintf(reply, reply_size, "> (hidden)");
  } else if (strcmp(command, "get wifi.status") == 0 || strcmp(command, "get wifi.ip") == 0) {
    _network.formatWifiStatusReply(reply, reply_size);
  } else if (strcmp(command, "wifi.reconnect") == 0) {
    _network.forceReconnect();
    snprintf(reply, reply_size, "OK");
  } else if (strcmp(command, "get setup.ap") == 0) {
    _network.formatSetupApReply(reply, reply_size);
  } else if (strcmp(command, "set setup.ap on") == 0 || strcmp(command, "set setup.ap off") == 0) {
    snprintf(reply, reply_size, "%s", _network.setSetupApEnabled(command[13] == 'n') ? "OK" : "Err - save failed");
  } else if (strcmp(command, "set setup.ap always") == 0) {
    snprintf(reply, reply_size, "%s",
             !_network.hasApPassword()      ? "Err - set setup.ap.pwd first (8 to 63 characters)"
             : _network.setApAlways(true)   ? "OK - the device's network stays on"
                                            : "Err - save failed");
  } else if (memcmp(command, "set setup.ap.pwd ", 17) == 0 || strcmp(command, "set setup.ap.pwd") == 0) {
    const char* pwd = command[16] == ' ' ? &command[17] : "";
    if (pwd[0] == 0 && _network.isApAlways()) {
      snprintf(reply, reply_size, "Err - turn off always first (set setup.ap on)");
    } else {
      snprintf(reply, reply_size, "%s",
               _network.setApPassword(pwd) ? "OK" : "Err - use 8 to 63 characters (letters, digits, symbols)");
    }
  } else if (strcmp(command, "get setup.ap.pwd") == 0) {
    snprintf(reply, reply_size, "> %s", _network.hasApPassword() ? "(hidden)" : "(not set)");
  } else if (strcmp(command, "get web.tz") == 0) {
    char tz[12];
    formatTimeZone(_tz_minutes, tz, sizeof(tz));
    snprintf(reply, reply_size, "> UTC%s", tz);
  } else if (memcmp(command, "set web.tz ", 11) == 0) {
    int minutes;
    if (!parseTimeZone(&command[11], minutes)) {
      snprintf(reply, reply_size, "Err - use hours from UTC, like +10, -5 or +5:30");
    } else {
      snprintf(reply, reply_size, "%s", saveTimeZone(minutes) ? "OK" : "Err - save failed");
    }
  } else if (strcmp(command, "get web.status") == 0 || strcmp(command, "get web") == 0) {
    _web.formatWebStatusReply(reply, reply_size);
  } else if (memcmp(command, "set web.password ", 17) == 0) {
    const char* pwd = &command[17];
    size_t len = strlen(pwd);
    if (len < 4 || len >= sizeof(_password)) {
      snprintf(reply, reply_size, "Err - use 4 to %u characters", (unsigned)(sizeof(_password) - 1));
    } else {
      snprintf(reply, reply_size, "%s", savePassword(pwd) ? "OK - sign in again with the new password" : "Err - save failed");
    }
  } else {
    return false;
  }
  return true;
}

// ---------- requests from the web server task

bool FarscapeWeb::submit(Job& job) {
  if (_job_mutex == nullptr || _job_done == nullptr || _submit_mutex == nullptr) {
    return false;
  }
  job.done = false;
  job.handled = false;
  job.status = 200;
  xSemaphoreTake(_submit_mutex, portMAX_DELAY);  // one request at a time
  xSemaphoreTake(_job_mutex, portMAX_DELAY);
  xSemaphoreTake(_job_done, 0);  // clear a stale signal
  _job = &job;
  xSemaphoreGive(_job_mutex);

  bool ok = xSemaphoreTake(_job_done, kJobWaitTicks) == pdTRUE;
  if (!ok) {
    // The main loop holds _job_mutex while it runs a job, so once we hold it the job
    // has either finished or not started; withdraw it in the second case.
    xSemaphoreTake(_job_mutex, portMAX_DELAY);
    if (_job == &job) {
      _job = nullptr;
    }
    ok = job.done;
    xSemaphoreTake(_job_done, 0);
    xSemaphoreGive(_job_mutex);
  }
  xSemaphoreGive(_submit_mutex);
  return ok;
}

void FarscapeWeb::runPendingJob() {
  if (_job_mutex == nullptr || _job == nullptr) {
    return;
  }
  if (xSemaphoreTake(_job_mutex, 0) != pdTRUE) {
    return;
  }
  Job* job = _job;
  if (job != nullptr) {
    if (job->eink >= 0) {
      job->handled = _mesh->handleEink(job->eink, job->query, job->body, job->token, job->reply, job->reply_size,
                                       &job->status);
    } else if (job->is_cli) {
      job->reply[0] = 0;
      _mesh->runCli(job->op, job->reply, job->reply_size);
      job->handled = true;
    } else {
      job->handled = _mesh->handleWebApi(job->is_post, job->op, job->query, job->body, job->body_len, job->reply,
                                         job->reply_size, &job->status);
    }
    job->done = true;
    _job = nullptr;
  }
  xSemaphoreGive(_job_mutex);
  if (job != nullptr) {
    xSemaphoreGive(_job_done);
  }
}

void FarscapeWeb::runWebCommand(const char* command, char* reply, size_t reply_size) {
  if (reply_size == 0) return;
  Job job = {};
  job.eink = -1;
  job.is_cli = true;
  job.op = command;
  job.reply = reply;
  job.reply_size = reply_size;
  if (!submit(job)) {
    snprintf(reply, reply_size, "Err - busy, try again");
  }
}

bool FarscapeWeb::handleWebApi(bool is_post, const char* op, const char* query, const char* body, size_t body_len,
                               char* reply, size_t reply_size, int* status) {
  Job job = {};
  job.eink = -1;
  job.is_post = is_post;
  job.op = op;
  job.query = query;
  job.body = body;
  job.body_len = body_len;
  job.reply = reply;
  job.reply_size = reply_size;
  if (!submit(job)) {
    snprintf(reply, reply_size, "{\"error\":\"busy\"}");
    *status = 503;
    return true;
  }
  *status = job.status;
  return job.handled;
}

bool FarscapeWeb::handleEink(int what, const char* query, const char* body, const char* token, char* reply,
                             size_t reply_size, int* status) {
  Job job = {};
  job.eink = what;
  job.query = query;
  job.body = body;
  job.token = token;
  job.reply = reply;
  job.reply_size = reply_size;
  if (!submit(job)) {
    *status = 503;
    snprintf(reply, reply_size, "Busy, try again");
    return true;
  }
  *status = job.status;
  return job.handled;
}

#endif
