// The on-device chat for the LilyGo T-Deck (TDECK_DEVICE_UI builds): see helpers/ui/tdeck/UITask.h.
//
// Three tabs (Chats, Contacts, Device) and a conversation view, drawn at the screen's full 320x240
// and driven by the keyboard and trackball. Messages come from the web companion's history
// (FarscapeWeb) and are sent with MyMesh::webSend, so the web page and the device show the same
// conversations. Everything here runs on the main loop.

#if defined(FARSCAPE_WEB) && defined(TDECK_DEVICE_UI)

#include "MyMesh.h"

#include <WiFi.h>
#include <esp_heap_caps.h>
#include <new>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <helpers/ui/tdeck/TextLayout.h>
#include <helpers/web/EinkPage.h>

#ifndef TDECK_SCREEN_TIMEOUT_MS
  #define TDECK_SCREEN_TIMEOUT_MS 60000  // the screen goes dark after this long without a key
#endif

namespace {

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

constexpr uint16_t kBg = rgb(16, 18, 24);
constexpr uint16_t kBar = rgb(30, 34, 44);
constexpr uint16_t kText = rgb(232, 236, 242);
constexpr uint16_t kMuted = rgb(140, 148, 162);
constexpr uint16_t kAccent = rgb(90, 168, 255);
constexpr uint16_t kSelected = rgb(44, 54, 74);
constexpr uint16_t kMine = rgb(34, 78, 150);
constexpr uint16_t kTheirs = rgb(40, 45, 56);
constexpr uint16_t kWarn = rgb(255, 176, 64);
constexpr uint16_t kError = rgb(255, 96, 96);
constexpr uint16_t kGood = rgb(96, 204, 128);

constexpr int W = TDeckDisplay::kWidth;
constexpr int H = TDeckDisplay::kHeight;
constexpr int kHeaderH = 22;
constexpr int kFooterH = 12;
constexpr int kRowH = 38;
constexpr int kListRows = (H - kHeaderH - kFooterH) / kRowH;
constexpr int kLineH = 17;   // a line of FreeSans 9pt
constexpr int kAscent = 13;  // its baseline, below the line's top
constexpr int kSmallH = 10;  // a line of the built-in 6x8 font
constexpr int kPadX = 6;
constexpr int kPadY = 3;
constexpr int kGap = 4;
constexpr int kBubbleW = 250;
constexpr int kScrollStep = 2 * kLineH;
constexpr int kDraftLines = 3;
constexpr int kMaxLines = 24;      // lines of one message
constexpr int kMaxDirect = 48;     // direct conversations in the chat list
constexpr int kMaxReadMarks = 64;
constexpr int kDeviceActions = 4;
constexpr uint32_t kMinSaneEpoch = 1735689600;  // 2025-01-01
constexpr unsigned long kFrameMs = 33;
constexpr unsigned long kWakeIgnoreMs = 300;    // input right after waking the screen only wakes it

const GFXfont* const kBody = &FreeSans9pt7b;
const GFXfont* const kBold = &FreeSansBold9pt7b;
const GFXfont* const kSmall = nullptr;  // the built-in 6x8 font

enum ConvKind : uint8_t { kChannel = 0, kDm = 1, kRoom = 2 };
enum Screen : uint8_t { kChats = 0, kContacts = 1, kDevice = 2, kConvo = 3, kPrompt = 4 };
enum PromptFor : uint8_t { kWifiName, kWifiPassword, kCommand };

struct Conv {
  uint8_t kind;
  uint8_t channel;
  uint8_t key[PUB_KEY_SIZE];
  char name[33];     // screen text
  uint32_t last_seq; // newest message, 0 for none
  uint32_t last_ts;
  uint32_t read_seq; // newest message read here
  uint16_t unread;
  char preview[64];  // screen text
};

struct ContactRow {
  uint8_t key[PUB_KEY_SIZE];
  char name[33];  // screen text
  uint8_t type;
  bool routed;
  uint32_t heard;
};

struct ReadMark {
  uint8_t key[8];
  uint32_t seq;
};

int charWidth(void* ctx, char c) {
  const GFXfont* f = static_cast<const GFXfont*>(ctx);
  if (f == nullptr) return 6;
  if (c == textlayout::kMissing) return 10;
  const uint8_t u = (uint8_t)c;
  if (u < f->first || u > f->last) return 0;
  return f->glyph[u - f->first].xAdvance;
}

int textWidth(const GFXfont* f, const char* s, size_t len = (size_t)-1) {
  return textlayout::textWidth(s, len, charWidth, (void*)f);
}

// Draws screen text with its baseline at y. Returns the x after it.
int drawText(Adafruit_GFX& g, const GFXfont* f, int x, int y, const char* s, uint16_t color, size_t len = (size_t)-1) {
  g.setFont(f);
  g.setTextSize(1);
  for (size_t i = 0; i < len && s[i] != 0; i++) {
    const char c = s[i];
    const int cw = charWidth((void*)f, c);
    if (c == textlayout::kMissing) {
      if (f == nullptr) g.drawRect(x, y - 7, 5, 7, color);
      else g.drawRect(x + 1, y - 10, cw - 3, 10, color);
    } else if (c != ' ') {
      g.drawChar(x, f == nullptr ? y - 7 : y, c, color, color, 1);  // the built-in font draws from its top
    }
    x += cw;
  }
  return x;
}

// Draws text cut to max_w, ending in "..." when it had to be cut.
int drawClipped(Adafruit_GFX& g, const GFXfont* f, int x, int y, const char* s, int max_w, uint16_t color) {
  if (textWidth(f, s) <= max_w) return drawText(g, f, x, y, s, color);
  const int dots = textWidth(f, "...");
  size_t n = 0;
  int w = 0;
  while (s[n] != 0 && w + charWidth((void*)f, s[n]) <= max_w - dots) w += charWidth((void*)f, s[n++]);
  x = drawText(g, f, x, y, s, color, n);
  return drawText(g, f, x, y, "...", color);
}

void drawRight(Adafruit_GFX& g, const GFXfont* f, int right, int y, const char* s, uint16_t color) {
  drawText(g, f, right - textWidth(f, s), y, s, color);
}

void drawCentered(Adafruit_GFX& g, const GFXfont* f, int y, const char* s, uint16_t color) {
  drawText(g, f, (W - textWidth(f, s)) / 2, y, s, color);
}

void screenText(const char* utf8, char* out, size_t cap) {
  textlayout::toScreenText(utf8, out, cap);
}

bool containsNoCase(const char* hay, const char* needle) {
  if (needle[0] == 0) return true;
  for (; *hay != 0; hay++) {
    size_t i = 0;
    while (needle[i] != 0 && hay[i] != 0 && tolower((uint8_t)hay[i]) == tolower((uint8_t)needle[i])) i++;
    if (needle[i] == 0) return true;
  }
  return false;
}

// "12:34" today, "Mon" (or "Mon 12:34") this week, else "3 Dec".
void formatTime(uint32_t t, uint32_t now, int tz, bool with_time, char* out, size_t n) {
  static const char* const kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (t < kMinSaneEpoch) {
    snprintf(out, n, "%s", with_time ? "--:--" : "");
    return;
  }
  const eink::Civil c = eink::civil(t, tz);
  const eink::Civil today = eink::civil(now, tz);
  if (now < kMinSaneEpoch || (c.year == today.year && c.month == today.month && c.day == today.day)) {
    snprintf(out, n, "%02d:%02d", c.hour, c.minute);
  } else if (t + 6 * 86400UL > now && t < now) {
    if (with_time) snprintf(out, n, "%s %02d:%02d", kDays[c.weekday], c.hour, c.minute);
    else snprintf(out, n, "%s", kDays[c.weekday]);
  } else {
    if (with_time) snprintf(out, n, "%d %s %02d:%02d", c.day, kMonths[c.month - 1], c.hour, c.minute);
    else snprintf(out, n, "%d %s", c.day, kMonths[c.month - 1]);
  }
}

void* allocate(size_t bytes) {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (p == nullptr) p = heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
  if (p != nullptr) memset(p, 0, bytes);
  return p;
}

int compareConvs(const void* a, const void* b) {
  const Conv* x = static_cast<const Conv*>(a);
  const Conv* y = static_cast<const Conv*>(b);
  if (x->last_seq != y->last_seq) return x->last_seq > y->last_seq ? -1 : 1;  // newest first
  if (x->kind != y->kind) return x->kind < y->kind ? -1 : 1;                   // then channels in slot order
  return (int)x->channel - (int)y->channel;
}

int compareContacts(const void* a, const void* b) {
  const ContactRow* x = static_cast<const ContactRow*>(a);
  const ContactRow* y = static_cast<const ContactRow*>(b);
  if (x->heard != y->heard) return x->heard > y->heard ? -1 : 1;  // most recently heard first
  return strcasecmp(x->name, y->name);
}

}  // namespace

struct UITask::State {
  MyMesh* mesh = nullptr;
  TDeckDisplay* display = nullptr;
  mesh::MainBoard* board = nullptr;
  TDeckInput input;

  Screen screen = kChats;
  Screen tab = kChats;
  bool dirty = true;
  unsigned long last_render = 0;
  unsigned long last_input = 0;
  unsigned long ignore_until = 0;
  unsigned long next_status = 0;
  unsigned long next_battery = 0;
  unsigned long contacts_built = 0;
  uint32_t status_sig = 0;
  uint16_t battery_mv = 0;

  // Lists. `visible` holds the indexes shown after the search filter.
  Conv* convs = nullptr;
  int conv_count = 0;
  ContactRow* contacts = nullptr;
  int contact_count = 0;
  int16_t* visible = nullptr;
  int visible_count = 0;
  int sel[3] = {0, 0, 0};
  int top[3] = {0, 0, 0};
  Conv sel_conv = {};  // the selected chat, kept selected when the list reorders
  bool has_sel_conv = false;
  char filter[24] = {0};

  uint32_t channel_read[MAX_GROUP_CHANNELS] = {};
  ReadMark dm_read[kMaxReadMarks] = {};
  int dm_read_next = 0;

  // The open conversation.
  Conv open = {};
  bool has_open = false;
  int scroll = 0;  // pixels scrolled up from the newest message
  int16_t* msg_idx = nullptr;
  char draft[MAX_TEXT_LEN + 1] = {0};
  int draft_len = 0;

  PromptFor prompt_for = kCommand;
  char prompt[64] = {0};
  int prompt_len = 0;
  char wifi_name[33] = {0};

  char toast[160] = {0};
  uint16_t toast_color = kText;
  unsigned long toast_until = 0;

  // Scratch space for laying out one message.
  char text[3 * MAX_TEXT_LEN + 8];
  textlayout::Line lines[kMaxLines];

  // ---------- read marks

  uint32_t readMark(const Conv& c) const {
    if (c.kind == kChannel) return c.channel < MAX_GROUP_CHANNELS ? channel_read[c.channel] : 0;
    for (int i = 0; i < kMaxReadMarks; i++) {
      if (dm_read[i].seq != 0 && memcmp(dm_read[i].key, c.key, sizeof(dm_read[i].key)) == 0) return dm_read[i].seq;
    }
    return 0;
  }

  void markRead(const Conv& c, uint32_t seq) {
    if (c.kind == kChannel) {
      if (c.channel < MAX_GROUP_CHANNELS && channel_read[c.channel] < seq) channel_read[c.channel] = seq;
      return;
    }
    for (int i = 0; i < kMaxReadMarks; i++) {
      if (dm_read[i].seq != 0 && memcmp(dm_read[i].key, c.key, sizeof(dm_read[i].key)) == 0) {
        if (dm_read[i].seq < seq) dm_read[i].seq = seq;
        return;
      }
    }
    ReadMark& m = dm_read[dm_read_next];
    dm_read_next = (dm_read_next + 1) % kMaxReadMarks;
    memcpy(m.key, c.key, sizeof(m.key));
    m.seq = seq;
  }

  // ---------- conversations

  static bool sameConv(const Conv& a, const Conv& b) {
    if ((a.kind == kChannel) != (b.kind == kChannel)) return false;
    return a.kind == kChannel ? a.channel == b.channel : memcmp(a.key, b.key, PUB_KEY_SIZE) == 0;
  }

  static bool inConv(const Conv& c, const FarscapeMsg* m) {
    if (m->kind == FarscapeMsg::CHANNEL) return c.kind == kChannel && m->channel == c.channel;
    if (m->kind == FarscapeMsg::DIRECT) return c.kind != kChannel && memcmp(m->peer, c.key, PUB_KEY_SIZE) == 0;
    return false;
  }

  void setPreview(Conv& c, const FarscapeMsg* m) {
    char raw[sizeof(m->name) + MAX_TEXT_LEN + 8];
    if (m->out) snprintf(raw, sizeof(raw), "You: %s", m->text);
    else if (c.kind != kDm && m->name[0] != 0) snprintf(raw, sizeof(raw), "%s: %s", m->name, m->text);
    else snprintf(raw, sizeof(raw), "%s", m->text);
    screenText(raw, c.preview, sizeof(c.preview));
    for (char* p = c.preview; *p != 0; p++) {
      if (*p == '\n') *p = ' ';
    }
  }

  // Every channel, and the direct conversations in the history, newest first.
  void buildChats() {
    FarscapeWeb& web = mesh->farscape;
    const int cap = MAX_GROUP_CHANNELS + kMaxDirect;
    int n = 0;
    int16_t channel_conv[MAX_GROUP_CHANNELS];
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
      channel_conv[i] = -1;
      ChannelDetails ch;
      if (!mesh->getChannel(i, ch) || ch.name[0] == 0) continue;
      Conv& c = convs[n];
      memset(&c, 0, sizeof(c));
      c.kind = kChannel;
      c.channel = i;
      screenText(ch.name, c.name, sizeof(c.name));
      c.read_seq = readMark(c);
      channel_conv[i] = n++;
    }
    const int first_direct = n;
    for (int i = web.historyCount() - 1; i >= 0; i--) {
      const FarscapeMsg* m = web.historyAt(i);
      int ci = -1;
      if (m->kind == FarscapeMsg::CHANNEL) {
        if (m->channel < MAX_GROUP_CHANNELS) ci = channel_conv[m->channel];
      } else if (m->kind == FarscapeMsg::DIRECT) {
        for (int k = first_direct; k < n; k++) {
          if (memcmp(convs[k].key, m->peer, PUB_KEY_SIZE) == 0) {
            ci = k;
            break;
          }
        }
        if (ci < 0 && n < cap) {
          Conv& c = convs[n];
          memset(&c, 0, sizeof(c));
          memcpy(c.key, m->peer, PUB_KEY_SIZE);
          ContactInfo* contact = mesh->lookupContactByPubKey(m->peer, PUB_KEY_SIZE);
          c.kind = contact != nullptr && contact->type == ADV_TYPE_ROOM ? kRoom : kDm;
          screenText(contact != nullptr ? contact->name : m->name, c.name, sizeof(c.name));
          c.read_seq = readMark(c);
          ci = n++;
        }
      }
      if (ci < 0) continue;
      Conv& c = convs[ci];
      if (c.last_seq == 0) {
        c.last_seq = m->seq;
        c.last_ts = m->ts;
        setPreview(c, m);
      }
      if (!m->out && m->seq > c.read_seq) c.unread++;
    }
    qsort(convs, n, sizeof(Conv), compareConvs);
    conv_count = n;
  }

  // Companions and room servers, most recently heard first.
  void buildContacts() {
    int n = 0;
    ContactInfo c;
    const int total = mesh->getNumContacts();
    for (int i = 0; i < total && n < MAX_CONTACTS; i++) {
      if (!mesh->getContactByIdx(i, c)) continue;
      if (c.type != ADV_TYPE_CHAT && c.type != ADV_TYPE_ROOM) continue;
      ContactRow& r = contacts[n++];
      memcpy(r.key, c.id.pub_key, PUB_KEY_SIZE);
      screenText(c.name, r.name, sizeof(r.name));
      r.type = c.type;
      r.routed = c.out_path_len != OUT_PATH_UNKNOWN;
      r.heard = c.last_advert_timestamp;
    }
    qsort(contacts, n, sizeof(ContactRow), compareContacts);
    contact_count = n;
    contacts_built = millis();
  }

  int totalUnread() const {
    int n = 0;
    for (int i = 0; i < conv_count; i++) n += convs[i].unread;
    return n;
  }

  // Fills `visible` for the current tab, and keeps the selection in range and on screen.
  void filterList() {
    visible_count = 0;
    if (screen == kChats) {
      int keep = -1;
      for (int i = 0; i < conv_count; i++) {
        if (!containsNoCase(convs[i].name, filter)) continue;
        if (has_sel_conv && keep < 0 && sameConv(convs[i], sel_conv)) keep = visible_count;
        visible[visible_count++] = i;
      }
      if (keep >= 0) sel[kChats] = keep;
    } else if (screen == kContacts) {
      for (int i = 0; i < contact_count; i++) {
        if (containsNoCase(contacts[i].name, filter)) visible[visible_count++] = i;
      }
    }
    clampSelection(visible_count);
  }

  void clampSelection(int count) {
    int& s = sel[tab];
    int& t = top[tab];
    if (s >= count) s = count - 1;
    if (s < 0) s = 0;
    if (s < t) t = s;
    if (s >= t + kListRows) t = s - kListRows + 1;
    if (t < 0) t = 0;
  }

  void rememberSelectedConv() {
    if (screen == kChats && sel[kChats] < visible_count) {
      sel_conv = convs[visible[sel[kChats]]];
      has_sel_conv = true;
    }
  }

  // ---------- actions

  void showToast(const char* text, uint16_t color, unsigned long ms = 3000) {
    screenText(text, toast, sizeof(toast));
    toast_color = color;
    toast_until = millis() + ms;
    dirty = true;
  }

  void wake() {
    last_input = millis();
    if (!display->backlightOn()) {
      display->setBacklight(true);
      dirty = true;
    }
  }

  void openConv(const Conv& c) {
    if (!has_open || !sameConv(c, open)) {
      draft[0] = 0;
      draft_len = 0;
    }
    open = c;
    has_open = true;
    scroll = 0;
    screen = kConvo;
  }

  void switchTab(int dir) {
    rememberSelectedConv();
    int t = ((int)tab + dir + 3) % 3;
    tab = screen = (Screen)t;
    filter[0] = 0;
    if (screen == kContacts) buildContacts();
  }

  int draftLimit() const {
    if (open.kind == kChannel) return MAX_TEXT_LEN - (int)strlen(mesh->getNodeName()) - 2;
    return MAX_TEXT_LEN;
  }

  void send() {
    while (draft_len > 0 && (draft[draft_len - 1] == ' ' || draft[draft_len - 1] == '\n')) draft[--draft_len] = 0;
    if (draft_len == 0) return;
    char dest[2 * PUB_KEY_SIZE + 2];
    if (open.kind == kChannel) {
      snprintf(dest, sizeof(dest), "c%d", open.channel);
    } else {
      dest[0] = 'd';
      mesh::Utils::toHex(&dest[1], open.key, PUB_KEY_SIZE);
    }
    int status = 0;
    const char* why = mesh->webSend(dest, draft, draft_len, &status);
    // A direct message that couldn't go out is in the history marked failed; anything else is kept to try again.
    if (why == nullptr || (open.kind != kChannel && status == 503)) {
      draft[0] = 0;
      draft_len = 0;
      scroll = 0;
    }
    if (why != nullptr) {
      char msg[96];
      snprintf(msg, sizeof(msg), "Not sent: %s", why);
      showToast(msg, kError);
    }
  }

  void sendAdvert(bool flood) {
    char reply[96];
    int status = 0;
    mesh->handleWebApi(true, "advert", flood ? "flood=1" : "flood=0", "", 0, reply, sizeof(reply), &status);
    if (status == 200) showToast(flood ? "Advert sent across the mesh" : "Advert sent to nearby nodes", kGood);
    else showToast("Radio busy, try again", kError);
  }

  void startPrompt(PromptFor what) {
    prompt_for = what;
    prompt_len = 0;
    prompt[0] = 0;
    if (what == kWifiName) {
      StrHelper::strncpy(prompt, mesh->farscape.network().getWifiSSID(), sizeof(prompt));
      prompt_len = strlen(prompt);
    }
    screen = kPrompt;
  }

  void finishPrompt() {
    NetworkService& net = mesh->farscape.network();
    if (prompt_for == kWifiName) {
      if (prompt_len == 0) {
        net.setWifiSSID("");
        net.setWifiPassword("");
        showToast("Wi-Fi forgotten", kText);
        screen = tab;
        return;
      }
      StrHelper::strncpy(wifi_name, prompt, sizeof(wifi_name));
      startPrompt(kWifiPassword);
      return;
    }
    if (prompt_for == kWifiPassword) {
      net.setWifiPassword(prompt);
      net.setWifiSSID(wifi_name);
      char msg[64];
      snprintf(msg, sizeof(msg), "Connecting to %s...", wifi_name);
      showToast(msg, kText);
      screen = tab;
      return;
    }
    if (prompt_len > 0) {
      char reply[192];
      mesh->runCli(prompt, reply, sizeof(reply));
      showToast(reply[0] != 0 ? reply : "OK", kText, 6000);
    }
    screen = tab;
  }

  // ---------- input

  void handle(int ev) {
    switch (screen) {
      case kChats:
      case kContacts:
      case kDevice: handleTab(ev); break;
      case kConvo: handleConvo(ev); break;
      case kPrompt: handlePrompt(ev); break;
    }
    dirty = true;
  }

  void handleTab(int ev) {
    const int count = screen == kDevice ? kDeviceActions : visible_count;
    int& s = sel[tab];
    if (ev == TDeckInput::kLeft) {
      switchTab(-1);
    } else if (ev == TDeckInput::kRight) {
      switchTab(1);
    } else if (ev == TDeckInput::kUp) {
      if (s > 0) s--;
      if (screen != kDevice) clampSelection(count);
      rememberSelectedConv();
    } else if (ev == TDeckInput::kDown) {
      if (s < count - 1) s++;
      if (screen != kDevice) clampSelection(count);
      rememberSelectedConv();
    } else if (ev == TDeckInput::kClick || ev == TDeckInput::kEnter) {
      if (screen == kChats && s < visible_count) {
        rememberSelectedConv();
        openConv(convs[visible[s]]);
      } else if (screen == kContacts && s < visible_count) {
        const ContactRow& r = contacts[visible[s]];
        Conv c;
        memset(&c, 0, sizeof(c));
        c.kind = r.type == ADV_TYPE_ROOM ? kRoom : kDm;
        memcpy(c.key, r.key, PUB_KEY_SIZE);
        memcpy(c.name, r.name, sizeof(c.name));
        openConv(c);
      } else if (screen == kDevice) {
        if (s == 0) sendAdvert(false);
        else if (s == 1) sendAdvert(true);
        else if (s == 2) startPrompt(kWifiName);
        else startPrompt(kCommand);
      }
    } else if (screen != kDevice && ev == TDeckInput::kBackspace) {
      const size_t n = strlen(filter);
      if (n > 0) filter[n - 1] = 0;
      sel[tab] = top[tab] = 0;
    } else if (screen != kDevice && ev >= 0x20 && ev < 0x7F) {
      const size_t n = strlen(filter);
      if (n + 1 < sizeof(filter)) {
        filter[n] = (char)ev;
        filter[n + 1] = 0;
      }
      sel[tab] = top[tab] = 0;
      has_sel_conv = false;
    }
  }

  void handleConvo(int ev) {
    if (ev == TDeckInput::kLeft || (ev == TDeckInput::kBackspace && draft_len == 0)) {
      screen = tab;
      if (tab == kContacts) buildContacts();
    } else if (ev == TDeckInput::kBackspace) {
      draft[--draft_len] = 0;
    } else if (ev == TDeckInput::kEnter || ev == TDeckInput::kClick) {
      send();
    } else if (ev == TDeckInput::kUp) {
      scroll += kScrollStep;  // limited when drawn
    } else if (ev == TDeckInput::kDown) {
      scroll = scroll > kScrollStep ? scroll - kScrollStep : 0;
    } else if (ev == TDeckInput::kRight) {
      scroll = 0;
    } else if (ev >= 0x20 && ev < 0x7F) {
      if (draft_len < draftLimit()) {
        draft[draft_len++] = (char)ev;
        draft[draft_len] = 0;
        scroll = 0;
      } else {
        showToast("That's as long as one message can be", kWarn, 1500);
      }
    }
  }

  void handlePrompt(int ev) {
    if (ev == TDeckInput::kLeft || (ev == TDeckInput::kBackspace && prompt_len == 0)) {
      screen = tab;
    } else if (ev == TDeckInput::kBackspace) {
      prompt[--prompt_len] = 0;
    } else if (ev == TDeckInput::kEnter || ev == TDeckInput::kClick) {
      finishPrompt();
    } else if (ev >= 0x20 && ev < 0x7F && prompt_len + 1 < (int)sizeof(prompt)) {
      prompt[prompt_len++] = (char)ev;
      prompt[prompt_len] = 0;
    }
  }

  // ---------- drawing

  uint32_t now() const { return mesh->getRTCClock()->getCurrentTime(); }

  void drawStatus(Adafruit_GFX& g) {
    char s[32];
    int x = W - 4;
    if (battery_mv > 1000) {
      int pct = ((int)battery_mv - 3300) * 100 / (4150 - 3300);
      pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
      snprintf(s, sizeof(s), "%d%%", pct);
      drawRight(g, kSmall, x, 14, s, pct <= 15 ? kError : kMuted);
      x -= textWidth(kSmall, s) + 8;
    }
    const uint32_t t = now();
    if (t >= kMinSaneEpoch) {
      const eink::Civil c = eink::civil(t, mesh->farscape.tzMinutes());
      snprintf(s, sizeof(s), "%02d:%02d", c.hour, c.minute);
      drawRight(g, kSmall, x, 14, s, kText);
      x -= textWidth(kSmall, s) + 8;
    }
    NetworkService& net = mesh->farscape.network();
    if (net.isWifiConnected()) {
      for (int i = 0; i < 3; i++) g.fillRect(x - 10 + i * 4, 14 - 4 - i * 3, 3, 4 + i * 3, kGood);  // signal bars
    } else if (net.isSetupApActive()) {
      drawRight(g, kSmall, x, 14, "AP", kWarn);
    }
  }

  void drawTabs(Adafruit_GFX& g) {
    g.fillRect(0, 0, W, kHeaderH, kBar);
    static const char* const kNames[] = {"Chats", "Contacts", "Device"};
    int x = 8;
    for (int i = 0; i < 3; i++) {
      const bool active = i == (int)tab;
      const int w = textWidth(kBold, kNames[i]);
      drawText(g, kBold, x, 16, kNames[i], active ? kText : kMuted);
      if (active) g.fillRect(x, kHeaderH - 3, w, 3, kAccent);
      x += w;
      if (i == kChats) {
        const int unread = totalUnread();
        if (unread > 0) {
          char n[8];
          snprintf(n, sizeof(n), unread > 99 ? "99+" : "%d", unread);
          const int bw = textWidth(kSmall, n) + 8;
          g.fillRoundRect(x + 4, 5, bw, 12, 6, kAccent);
          drawText(g, kSmall, x + 8, 14, n, kBg);
          x += bw + 4;
        }
      }
      x += 12;
    }
    drawStatus(g);
  }

  void drawFooter(Adafruit_GFX& g, const char* hint) {
    g.fillRect(0, H - kFooterH, W, kFooterH, kBar);
    if (filter[0] != 0 && screen != kDevice) {
      char s[48];
      snprintf(s, sizeof(s), "Search: %s_", filter);
      drawText(g, kSmall, 6, H - 2, s, kAccent);
      drawRight(g, kSmall, W - 6, H - 2, "Backspace: clear", kMuted);
    } else {
      drawText(g, kSmall, 6, H - 2, hint, kMuted);
    }
  }

  void drawEmpty(Adafruit_GFX& g, const char* line1, const char* line2) {
    drawCentered(g, kBody, 110, line1, kText);
    if (line2 != nullptr) drawCentered(g, kSmall, 132, line2, kMuted);
  }

  void drawChats(Adafruit_GFX& g) {
    buildChats();
    filterList();
    if (visible_count == 0) {
      drawEmpty(g, filter[0] ? "No chats match" : "No chats yet", filter[0] ? nullptr : "Add channels from the web page");
    }
    const uint32_t t = now();
    const int tz = mesh->farscape.tzMinutes();
    for (int r = 0; r < kListRows && top[kChats] + r < visible_count; r++) {
      const int vi = top[kChats] + r;
      const Conv& c = convs[visible[vi]];
      const int y = kHeaderH + r * kRowH;
      if (vi == sel[kChats]) g.fillRect(0, y, W, kRowH, kSelected);
      char when[16];
      formatTime(c.last_ts, t, tz, false, when, sizeof(when));
      if (c.last_seq == 0) when[0] = 0;
      const int when_w = textWidth(kSmall, when);
      int x = drawClipped(g, kBold, 8, y + 16, c.name, W - 24 - when_w - (c.kind == kRoom ? 40 : 0), kText);
      if (c.kind == kRoom) drawText(g, kSmall, x + 6, y + 15, "room", kMuted);
      drawRight(g, kSmall, W - 8, y + 14, when, kMuted);
      int badge_w = 0;
      if (c.unread > 0) {
        char n[8];
        snprintf(n, sizeof(n), c.unread > 99 ? "99+" : "%u", (unsigned)c.unread);
        badge_w = textWidth(kSmall, n) + 10;
        g.fillRoundRect(W - 8 - badge_w, y + 21, badge_w, 13, 6, kAccent);
        drawText(g, kSmall, W - 3 - badge_w, y + 31, n, kBg);
        badge_w += 6;
      }
      drawClipped(g, kBody, 8, y + 32, c.last_seq != 0 ? c.preview : "No messages yet", W - 16 - badge_w,
                  c.unread > 0 ? kText : kMuted);
      g.drawFastHLine(8, y + kRowH - 1, W - 16, kBar);
    }
    drawTabs(g);
    drawFooter(g, "Ball: choose  Click: open  < >: tabs  Type: search");
  }

  void drawContacts(Adafruit_GFX& g) {
    if (millis() - contacts_built > 5000) buildContacts();
    filterList();
    if (visible_count == 0) {
      if (filter[0] != 0) drawEmpty(g, "No contacts match", nullptr);
      else drawEmpty(g, "No contacts yet", "Send an advert from Device so others can find you");
    }
    const uint32_t t = now();
    for (int r = 0; r < kListRows && top[kContacts] + r < visible_count; r++) {
      const int vi = top[kContacts] + r;
      const ContactRow& c = contacts[visible[vi]];
      const int y = kHeaderH + r * kRowH;
      if (vi == sel[kContacts]) g.fillRect(0, y, W, kRowH, kSelected);
      drawClipped(g, kBold, 8, y + 16, c.name, W - 16, kText);
      char line[64];
      char heard[24] = "";
      if (c.heard >= kMinSaneEpoch && t >= c.heard) {
        const uint32_t ago = t - c.heard;
        if (ago < 3600) snprintf(heard, sizeof(heard), ", heard %lum ago", (unsigned long)(ago / 60));
        else if (ago < 86400) snprintf(heard, sizeof(heard), ", heard %luh ago", (unsigned long)(ago / 3600));
        else snprintf(heard, sizeof(heard), ", heard %lud ago", (unsigned long)(ago / 86400));
      }
      snprintf(line, sizeof(line), "%s, %s%s", c.type == ADV_TYPE_ROOM ? "Room server" : "Companion",
               c.routed ? "direct route" : "flood", heard);
      drawText(g, kSmall, 8, y + 30, line, kMuted);
      g.drawFastHLine(8, y + kRowH - 1, W - 16, kBar);
    }
    drawTabs(g);
    drawFooter(g, "Ball: choose  Click: chat  < >: tabs  Type: search");
  }

  void drawInfo(Adafruit_GFX& g, int y, const char* label, const char* value, uint16_t color) {
    drawText(g, kSmall, 8, y, label, kMuted);
    char v[64];
    screenText(value, v, sizeof(v));
    drawClipped(g, kSmall, 74, y, v, W - 82, color);
  }

  void drawDevice(Adafruit_GFX& g) {
    NetworkService& net = mesh->farscape.network();
    NodePrefs* prefs = mesh->getNodePrefs();
    char s[96];
    int y = kHeaderH + 14;
    drawInfo(g, y, "Name", prefs->node_name, kText);
    y += 13;
    if (net.isWifiConnected()) {
      snprintf(s, sizeof(s), "http://%s/", WiFi.localIP().toString().c_str());
      drawInfo(g, y, "Web page", s, kAccent);
    } else if (net.isSetupApActive()) {
      snprintf(s, sizeof(s), "join %s, open http://192.168.4.1/", net.getSetupApSsid());
      drawInfo(g, y, "Web page", s, kWarn);
    } else {
      drawInfo(g, y, "Web page", "waiting for Wi-Fi", kMuted);
    }
    y += 13;
    if (net.getWifiSSID()[0] == 0) snprintf(s, sizeof(s), "not set up");
    else snprintf(s, sizeof(s), "%s, %s", net.getWifiSSID(), net.isWifiConnected() ? "connected" : "connecting");
    drawInfo(g, y, "Wi-Fi", s, net.isWifiConnected() ? kText : kMuted);
    y += 13;
    snprintf(s, sizeof(s), "%.3f MHz  BW%g  SF%u  CR%u  %d dBm", prefs->freq, prefs->bw, (unsigned)prefs->sf,
             (unsigned)prefs->cr, (int)prefs->tx_power_dbm);
    drawInfo(g, y, "Radio", s, kText);
    y += 13;
    snprintf(s, sizeof(s), "%.2f V, %d contacts, %d messages", battery_mv / 1000.0f, mesh->getNumContacts(),
             mesh->farscape.historyCount());
    drawInfo(g, y, "Status", s, kText);
    y += 13;
    if (mesh->farscape.isDefaultPassword()) {
      drawText(g, kSmall, 8, y, "The web password is still \"password\": change it", kWarn);
      drawText(g, kSmall, 8, y + 10, "in Settings on the web page.", kWarn);
    }

    static const char* const kActions[kDeviceActions] = {"Send advert (nearby)", "Send advert (whole mesh)",
                                                         "Wi-Fi network", "Run a command"};
    const int top_y = kHeaderH + 96;
    for (int i = 0; i < kDeviceActions; i++) {
      const int ry = top_y + i * 26;
      if (i == sel[kDevice]) g.fillRect(0, ry, W, 26, kSelected);
      drawText(g, kBody, 12, ry + 18, kActions[i], kText);
      if (i == 2) {
        screenText(net.getWifiSSID()[0] ? net.getWifiSSID() : "not set", s, sizeof(s));
        char clipped[24];
        StrHelper::strncpy(clipped, s, sizeof(clipped));
        drawRight(g, kSmall, W - 10, ry + 16, clipped, kMuted);
      }
    }
    drawTabs(g);
    drawFooter(g, "Ball: choose  Click: run  < >: tabs");
  }

  // Lays out one message into text/lines. Returns its bubble's size.
  void layoutMessage(const FarscapeMsg* m, int* n_lines, int* w, int* h, char* meta, size_t meta_cap,
                     int* meta_split, uint16_t* status_color) {
    screenText(m->text, text, sizeof(text));
    int n = textlayout::wrap(text, kBubbleW - 2 * kPadX, charWidth, (void*)kBody, lines, kMaxLines);
    if (n == 0) {
      lines[0].start = 0;
      lines[0].len = 0;
      n = 1;
    }
    int text_w = 0;
    for (int i = 0; i < n; i++) {
      const int lw = textWidth(kBody, &text[lines[i].start], lines[i].len);
      if (lw > text_w) text_w = lw;
    }
    // Meta line: [author  ]time[  status]; meta_split marks where the author ends.
    char author[40] = "";
    if (!m->out && open.kind != kDm && m->name[0] != 0) {
      screenText(m->name, author, sizeof(author));
      const size_t al = strlen(author);
      if (al + 2 < sizeof(author)) memcpy(&author[al], "  ", 3);
    }
    char when[24];
    formatTime(m->ts, now(), mesh->farscape.tzMinutes(), true, when, sizeof(when));
    const char* status = "";
    *status_color = kMuted;
    if (m->out) {
      switch (m->status) {
        case FarscapeMsg::PENDING: status = "  sending"; break;
        case FarscapeMsg::DELIVERED: status = "  delivered"; *status_color = kGood; break;
        case FarscapeMsg::UNCONFIRMED: status = "  not confirmed"; *status_color = kWarn; break;
        case FarscapeMsg::FAILED: status = "  failed"; *status_color = kError; break;
        default: status = m->kind == FarscapeMsg::CHANNEL ? "  sent" : ""; break;
      }
    }
    *meta_split = strlen(author);
    snprintf(meta, meta_cap, "%s%s%s", author, when, status);
    const int meta_w = textWidth(kSmall, meta);
    *n_lines = n;
    *w = (text_w > meta_w ? text_w : meta_w) + 2 * kPadX;
    if (*w > kBubbleW) *w = kBubbleW;
    *h = kPadY + kSmallH + n * kLineH + kPadY;
  }

  void drawMessages(Adafruit_GFX& g, int area_top, int area_bottom) {
    FarscapeWeb& web = mesh->farscape;
    int count = 0;
    uint32_t newest = 0;
    for (int i = 0; i < web.historyCount(); i++) {
      const FarscapeMsg* m = web.historyAt(i);
      if (!inConv(open, m)) continue;
      msg_idx[count++] = i;
      newest = m->seq;
    }
    if (newest != 0) markRead(open, newest);
    if (count == 0) {
      drawCentered(g, kBody, (area_top + area_bottom) / 2, "No messages yet", kMuted);
      drawCentered(g, kSmall, (area_top + area_bottom) / 2 + 18, "Type below and press Enter to send", kMuted);
      return;
    }
    for (int pass = 0; pass < 2; pass++) {
      int y = area_bottom - kGap + scroll;  // bottom of the next bubble up
      bool reached_oldest = true;
      for (int k = count - 1; k >= 0; k--) {
        if (y < area_top) {
          reached_oldest = false;
          break;
        }
        const FarscapeMsg* m = web.historyAt(msg_idx[k]);
        int n, w, h, split;
        uint16_t status_color;
        char meta[96];
        layoutMessage(m, &n, &w, &h, meta, sizeof(meta), &split, &status_color);
        y -= h;
        if (pass == 1 && y < area_bottom && y + h > area_top) {
          const int x = m->out ? W - 6 - w : 6;
          g.fillRoundRect(x, y, w, h, 6, m->out ? kMine : kTheirs);
          int mx = x + kPadX;
          const int my = y + kPadY + 8;
          mx = drawText(g, kSmall, mx, my, meta, kAccent, split);
          const char* rest = meta + split;
          const char* status = strstr(rest, "  ");
          const size_t when_len = status != nullptr ? (size_t)(status - rest) : strlen(rest);
          mx = drawText(g, kSmall, mx, my, rest, m->out ? rgb(190, 205, 230) : kMuted, when_len);
          if (status != nullptr) drawText(g, kSmall, mx, my, status, status_color);
          for (int i = 0; i < n; i++) {
            drawText(g, kBody, x + kPadX, y + kPadY + kSmallH + i * kLineH + kAscent, &text[lines[i].start], kText,
                     lines[i].len);
          }
        }
        y -= kGap;
      }
      if (pass == 0) {
        // Scrolled past the oldest message: pull back so it sits at the top.
        if (reached_oldest && y + kGap > area_top && scroll > 0) {
          scroll -= (y + kGap) - area_top;
          if (scroll < 0) scroll = 0;
        }
      }
    }
    if (scroll > 0) {
      g.fillRoundRect(W - 62, area_bottom - 16, 56, 13, 6, kAccent);
      drawText(g, kSmall, W - 58, area_bottom - 6, "> latest", kBg);
    }
  }

  void drawConvo(Adafruit_GFX& g) {
    // The message box: as many lines as the draft needs, up to kDraftLines.
    const int counter_w = 26;
    const int box_text_w = W - 2 * 8 - counter_w;
    textlayout::Line draft_lines[16];
    int n = textlayout::wrap(draft, box_text_w, charWidth, (void*)kBody, draft_lines, 16);
    // A trailing space or line break still needs room for the cursor.
    const int shown = n < 1 ? 1 : n > kDraftLines ? kDraftLines : n;
    const int box_h = shown * kLineH + 8;
    const int box_top = H - box_h;

    drawMessages(g, kHeaderH, box_top);

    // Header
    g.fillRect(0, 0, W, kHeaderH, kBar);
    int x = drawText(g, kBold, 6, 16, "<", kMuted);
    const char* kind = open.kind == kChannel ? "channel" : open.kind == kRoom ? "room" : "direct";
    x = drawClipped(g, kBold, x + 6, 16, open.name, W - 150, kText);
    drawText(g, kSmall, x + 6, 15, kind, kMuted);
    drawStatus(g);

    // Message box
    g.fillRect(0, box_top, W, box_h, kBar);
    g.drawFastHLine(0, box_top, W, kSelected);
    if (draft_len == 0) {
      drawText(g, kBody, 8, box_top + 4 + kAscent, "Message", kMuted);
      g.fillRect(8, box_top + 6, 2, kLineH - 4, kAccent);
    } else {
      const int first = n > kDraftLines ? n - kDraftLines : 0;
      int cx = 8, cy = box_top + 4;
      for (int i = first; i < n; i++) {
        const int ly = box_top + 4 + (i - first) * kLineH;
        cx = drawText(g, kBody, 8, ly + kAscent, &draft[draft_lines[i].start], kText, draft_lines[i].len);
        cy = ly;
      }
      // Spaces at the end aren't drawn, but the cursor goes after them.
      for (int i = draft_len - 1; i >= 0 && draft[i] == ' '; i--) cx += charWidth((void*)kBody, ' ');
      if (cx > W - 8 - counter_w) cx = W - 8 - counter_w;
      g.fillRect(cx + 1, cy + 2, 2, kLineH - 4, kAccent);
    }
    char left[8];
    const int remaining = draftLimit() - draft_len;
    snprintf(left, sizeof(left), "%d", remaining);
    drawRight(g, kSmall, W - 6, box_top + 14, left, remaining < 10 ? kWarn : kMuted);
  }

  void drawPrompt(Adafruit_GFX& g) {
    g.fillRect(0, 0, W, kHeaderH, kBar);
    const char* title = prompt_for == kWifiName       ? "Wi-Fi network"
                        : prompt_for == kWifiPassword ? "Wi-Fi password"
                                                      : "Run a command";
    drawText(g, kBold, 8, 16, title, kText);
    drawStatus(g);
    int y = kHeaderH + 24;
    if (prompt_for == kWifiName) {
      drawText(g, kSmall, 8, y, "The name of the network to join. Leave it empty", kMuted);
      drawText(g, kSmall, 8, y + 11, "to forget the saved network.", kMuted);
    } else if (prompt_for == kWifiPassword) {
      char s[64], line[80];
      screenText(wifi_name, s, sizeof(s));
      snprintf(line, sizeof(line), "Password for %s (empty for an open network).", s);
      drawClipped(g, kSmall, 8, y, line, W - 16, kMuted);
    } else {
      drawText(g, kSmall, 8, y, "A command for the device, as on the web page's", kMuted);
      drawText(g, kSmall, 8, y + 11, "console: for example  get wifi.status  or  reboot", kMuted);
    }
    const int box_y = kHeaderH + 60;
    g.fillRoundRect(6, box_y, W - 12, kLineH + 10, 4, kBar);
    g.drawRoundRect(6, box_y, W - 12, kLineH + 10, 4, kAccent);
    // Show the end of what was typed when it's wider than the box.
    const char* shown = prompt;
    while (textWidth(kBody, shown) > W - 30 && *shown != 0) shown++;
    const int cx = drawText(g, kBody, 12, box_y + 5 + kAscent, shown, kText);
    g.fillRect(cx + 1, box_y + 7, 2, kLineH - 4, kAccent);
    drawText(g, kSmall, 8, H - 2, "Enter: OK   Backspace on empty, or <: cancel", kMuted);
  }

  void drawToast(Adafruit_GFX& g) {
    if (toast[0] == 0) return;
    textlayout::Line tl[4];
    const int n = textlayout::wrap(toast, W - 36, charWidth, (void*)kSmall, tl, 4);
    if (n == 0) return;
    const int h = n * kSmallH + 10;
    const int y = (screen == kConvo ? kHeaderH + 6 : H - kFooterH - h - 6);
    g.fillRoundRect(10, y, W - 20, h, 6, kBar);
    g.drawRoundRect(10, y, W - 20, h, 6, toast_color);
    for (int i = 0; i < n; i++) {
      drawText(g, kSmall, 18, y + 5 + 8 + i * kSmallH, &toast[tl[i].start], toast_color, tl[i].len);
    }
  }

  void render() {
    Adafruit_GFX& g = display->gfx();
    g.fillScreen(kBg);
    g.setTextWrap(false);
    switch (screen) {
      case kChats: drawChats(g); break;
      case kContacts: drawContacts(g); break;
      case kDevice: drawDevice(g); break;
      case kConvo: drawConvo(g); break;
      case kPrompt: drawPrompt(g); break;
    }
    drawToast(g);
    display->flush();
    last_render = millis();
    dirty = false;
  }

  // A summary of what the screen shows besides the current page, to redraw when it changes.
  uint32_t statusSignature() {
    NetworkService& net = mesh->farscape.network();
    const uint32_t t = now();
    uint32_t sig = t / 60;
    sig = sig * 31 + battery_mv / 50;
    sig = sig * 31 + (net.isWifiConnected() ? 1 : 0) + (net.isSetupApActive() ? 2 : 0);
    sig = sig * 31 + mesh->farscape.latestRev();
    sig = sig * 31 + mesh->getNumContacts();
    return sig;
  }
};

UITask::UITask(mesh::MainBoard* board, DisplayDriver* display)
    : AbstractUITask(board), _display(static_cast<TDeckDisplay*>(display)), _s(nullptr) {}

void UITask::begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs,
                   MultiSerialInterface* serial, BaseChatMesh* mesh, uint32_t ble_pin, const char* ver,
                   const char* build_date) {
  (void)sensors;
  (void)node_prefs;
  (void)ble_pin;
  (void)ver;
  (void)build_date;
  _interfaceManager = serial;
  if (display != nullptr) _display = static_cast<TDeckDisplay*>(display);
  if (_display == nullptr) return;

  void* mem = allocate(sizeof(State));
  if (mem == nullptr) return;
  State* s = new (mem) State();
  s->mesh = static_cast<MyMesh*>(mesh);
  s->display = _display;
  s->board = _board;
  const int history = s->mesh->farscape.historyCapacity() > 0 ? s->mesh->farscape.historyCapacity() : 1;
  const int list_cap = MAX_CONTACTS > MAX_GROUP_CHANNELS + kMaxDirect ? MAX_CONTACTS : MAX_GROUP_CHANNELS + kMaxDirect;
  s->convs = static_cast<Conv*>(allocate(sizeof(Conv) * (MAX_GROUP_CHANNELS + kMaxDirect)));
  s->contacts = static_cast<ContactRow*>(allocate(sizeof(ContactRow) * MAX_CONTACTS));
  s->visible = static_cast<int16_t*>(allocate(sizeof(int16_t) * list_cap));
  s->msg_idx = static_cast<int16_t*>(allocate(sizeof(int16_t) * history));
  if (s->convs == nullptr || s->contacts == nullptr || s->visible == nullptr || s->msg_idx == nullptr) {
    Adafruit_GFX& g = _display->gfx();
    g.fillScreen(kBg);
    drawCentered(g, kBody, 120, "Not enough memory for the screen", kError);
    _display->flush();
    return;
  }
  s->input.begin(Wire);
  s->last_input = millis();
  s->battery_mv = _board->getBattMilliVolts();
  s->next_battery = millis() + 10000;
  _s = s;
}

void UITask::onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp,
                           const char* text) {
  (void)pkt;
  (void)txt_type;
  (void)sender_timestamp;
  if (_s == nullptr) return;
  State& s = *_s;
  const bool watching = s.screen == kConvo && s.open.kind != kChannel &&
                        memcmp(s.open.key, from.id.pub_key, PUB_KEY_SIZE) == 0 && _display->backlightOn();
  if (!watching) {
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: %s", from.name, text);
    s.showToast(msg, kAccent, 4000);
  }
  s.wake();
  s.dirty = true;
}

void UITask::onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& channel_details, const char* text) {
  (void)pkt;
  if (_s == nullptr) return;
  State& s = *_s;
  char name[33];
  screenText(channel_details.name, name, sizeof(name));
  const bool watching = s.screen == kConvo && s.open.kind == kChannel && strcmp(s.open.name, name) == 0 &&
                        _display->backlightOn();
  if (!watching) {
    char msg[200];
    snprintf(msg, sizeof(msg), "%s  %s", channel_details.name, text);
    s.showToast(msg, kAccent, 4000);
  }
  s.wake();
  s.dirty = true;
}

void UITask::notify(UIEventType t) {
  (void)t;
  if (_s != nullptr) _s->dirty = true;
}

void UITask::loop() {
  if (_s == nullptr) return;
  State& s = *_s;
  const unsigned long now_ms = millis();

  for (int ev = s.input.read(); ev != TDeckInput::kNone; ev = s.input.read()) {
    if (!_display->backlightOn()) {
      s.wake();
      s.ignore_until = millis() + kWakeIgnoreMs;
      continue;
    }
    s.last_input = millis();
    if ((long)(millis() - s.ignore_until) < 0) continue;
    s.handle(ev);
  }

  if (_display->backlightOn() && now_ms - s.last_input > TDECK_SCREEN_TIMEOUT_MS) {
    _display->setBacklight(false);
  }
  if (s.toast[0] != 0 && (long)(now_ms - s.toast_until) >= 0) {
    s.toast[0] = 0;
    s.dirty = true;
  }
  if ((long)(now_ms - s.next_battery) >= 0) {
    s.battery_mv = _board->getBattMilliVolts();
    s.next_battery = now_ms + 10000;
  }
  if ((long)(now_ms - s.next_status) >= 0) {
    s.next_status = now_ms + 1000;
    const uint32_t sig = s.statusSignature();
    if (sig != s.status_sig) {
      s.status_sig = sig;
      s.dirty = true;
    }
  }
  if (s.dirty && _display->backlightOn() && now_ms - s.last_render >= kFrameMs) {
    s.render();
  }
}

#endif
