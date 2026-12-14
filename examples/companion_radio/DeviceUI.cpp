// The on-device chat for the LilyGo T-Deck (TDECK_DEVICE_UI builds): see helpers/ui/tdeck/UITask.h.
//
// Four tabs (Timeline, Chats, Contacts, Device) and a conversation view, drawn at the screen's full 320x240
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

uint16_t mix(uint16_t a, uint16_t b, int a_pct) {
  const int r = (((a >> 11) & 31) * a_pct + ((b >> 11) & 31) * (100 - a_pct)) / 100;
  const int g = (((a >> 5) & 63) * a_pct + ((b >> 5) & 63) * (100 - a_pct)) / 100;
  const int bl = ((a & 31) * a_pct + (b & 31) * (100 - a_pct)) / 100;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

// A conversation's colour on the timeline, from its name, as the web page picks it (hsl(h, 65%, 62%)).
uint16_t trackColour(const char* name) {
  uint32_t h = 0;
  for (const char* p = name; *p != 0; p++) h = h * 31 + (uint8_t)*p;
  const float hue = (float)(h % 360), sat = 0.65f, light = 0.62f;
  const float c = (1 - fabsf(2 * light - 1)) * sat;
  const float x = c * (1 - fabsf(fmodf(hue / 60.0f, 2) - 1));
  const float m = light - c / 2;
  float r = 0, g = 0, b = 0;
  if (hue < 60) { r = c; g = x; } else if (hue < 120) { r = x; g = c; } else if (hue < 180) { g = c; b = x; }
  else if (hue < 240) { g = x; b = c; } else if (hue < 300) { r = x; b = c; } else { r = c; b = x; }
  return rgb((uint8_t)((r + m) * 255), (uint8_t)((g + m) * 255), (uint8_t)((b + m) * 255));
}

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
constexpr int kDeviceActions = 5;
constexpr int kDeviceRowH = 22;
// Timeline
constexpr int kNameW = 66;          // the conversation names on the left
constexpr int kLaneX = kNameW;
constexpr int kLaneW = W - kNameW;
constexpr int kRulerH = 14;
constexpr int kClipH = 12;          // one message on the timeline
constexpr int kClipMaxW = 120;
constexpr int kMaxLevels = 4;       // messages that would overlap stack this many deep
constexpr int kMaxClips = 400;
constexpr int kTimelineBarH = 26;   // the message box under the timeline
constexpr float kLiveAt = 0.85f;    // where "now" sits while following the newest messages
const uint32_t kSpans[] = {60, 120, 300, 600, 900, 1800, 3600, 7200, 10800, 21600, 43200, 86400};
constexpr int kSpanCount = sizeof(kSpans) / sizeof(kSpans[0]);
constexpr uint32_t kMinSpan = 60, kMaxSpan = 86400, kDefaultSpan = 3600;

// Touch: what a tap at a place on the screen does, recorded while drawing.
enum HitKind : uint8_t { kHitTab, kHitRow, kHitTlRow, kHitClip, kHitButton, kHitMenu, kHitDismiss, kHitBlock, kHitToast };
enum Button : int16_t {
  kBtnZoomIn, kBtnZoomOut, kBtnLatest, kBtnMenu, kBtnSend, kBtnBack, kBtnOk, kBtnCancel, kBtnReply, kBtnOpen, kBtnClose
};
struct Hit {
  int16_t x, y, w, h;
  uint8_t kind;
  int16_t arg;
};
constexpr int kMaxHits = 160;
constexpr int kHitsKept = 40;       // left free by the timeline's messages, for what's drawn over them
constexpr int kDragStart = 8;       // pixels a finger moves before a touch is a drag rather than a tap
// Touch calibration: screen x = c[0]*u + c[1]*v + c[2], y = c[3]*u + c[4]*v + c[5] for the controller's (u, v).
const char* const kCalibFile = "/tdeck_touch";
const int16_t kCalX[3] = {30, 290, 30};
const int16_t kCalY[3] = {50, 50, 200};
constexpr uint32_t kMinSaneEpoch = 1735689600;  // 2025-01-01
constexpr unsigned long kFrameMs = 33;
constexpr unsigned long kWakeIgnoreMs = 300;    // input right after waking the screen only wakes it

const GFXfont* const kBody = &FreeSans9pt7b;
const GFXfont* const kBold = &FreeSansBold9pt7b;
const GFXfont* const kSmall = nullptr;  // the built-in 6x8 font

enum ConvKind : uint8_t { kChannel = 0, kDm = 1, kRoom = 2 };
enum Screen : uint8_t { kTimeline = 0, kChats = 1, kContacts = 2, kDevice = 3, kConvo = 4, kPrompt = 5, kCalib = 6 };
constexpr int kTabs = 4;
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

// One message placed on the timeline.
struct Clip {
  int16_t msg;   // history index
  int16_t row;
  int16_t x;
  int16_t w;
  uint8_t level;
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

  Screen screen = kTimeline;
  Screen tab = kTimeline;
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
  int sel[kTabs] = {0, 0, 0, 0};
  int top[kTabs] = {0, 0, 0, 0};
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

  // The timeline: which conversations it shows (indexes into convs, in `visible`), the time shown,
  // the conversation selected for writing, and its message box.
  uint32_t tl_secs = kDefaultSpan;  // how much time the timeline shows
  bool tl_follow = true;    // scroll the rows to the selected one on the next draw
  bool tl_detail = false;   // a message opened from the timeline
  uint32_t tl_detail_seq = 0;
  uint32_t tl_start = 0;
  bool tl_live = true;
  float tl_pan_frac = 0;    // seconds of trackball panning not yet applied to tl_start
  int tl_first = 0;         // first row on screen
  Conv tl_target = {};
  bool has_tl_target = false;
  char tl_draft[MAX_TEXT_LEN + 1] = {0};
  int tl_draft_len = 0;
  bool tl_menu = false;
  int tl_menu_sel = 0;
  Clip* clips = nullptr;
  int16_t tl_row_h[MAX_GROUP_CHANNELS + kMaxDirect] = {};

  // Touch
  TDeckTouch touch;
  Hit hits[kMaxHits];
  int n_hits = 0;
  float cal[6] = {0, 0, 0, 0, 0, 0};
  bool touch_down = false, touch_swallow = false, touch_drag = false, touch_pinch = false;
  int touch_x0 = 0, touch_y0 = 0;
  TDeckTouch::Point touch_raw0 = {0, 0};
  enum DragKind : uint8_t { kDragNone, kDragPan, kDragRows, kDragList, kDragConvo } drag = kDragNone;
  uint32_t drag_t0 = 0;
  int drag_v0 = 0;
  float pinch_d0 = 1;
  uint32_t pinch_span0 = kDefaultSpan;
  uint32_t pinch_mid = 0;
  int calib_step = 0;
  TDeckTouch::Point calib_raw[3] = {};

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
    if (screen == kChats || screen == kContacts) clampSelection(visible_count);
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

  void goTab(int t) {
    rememberSelectedConv();
    tab = screen = (Screen)t;
    filter[0] = 0;
    tl_menu = false;
    tl_detail = false;
    if (screen == kContacts) buildContacts();
    filterList();  // `visible` belongs to the new tab before anything acts on it
  }

  void switchTab(int dir) { goTab(((int)tab + dir + kTabs) % kTabs); }

  int draftLimit(const Conv& c) const {
    if (c.kind == kChannel) return MAX_TEXT_LEN - (int)strlen(mesh->getNodeName()) - 2;
    return MAX_TEXT_LEN;
  }
  int draftLimit() const { return draftLimit(open); }

  // Sends `text` to conversation `c`. Returns true when the text should be cleared.
  bool sendTo(const Conv& c, char* text, int& len) {
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\n')) text[--len] = 0;
    if (len == 0) return false;
    char dest[2 * PUB_KEY_SIZE + 2];
    if (c.kind == kChannel) {
      snprintf(dest, sizeof(dest), "c%d", c.channel);
    } else {
      dest[0] = 'd';
      mesh::Utils::toHex(&dest[1], c.key, PUB_KEY_SIZE);
    }
    int status = 0;
    const char* why = mesh->webSend(dest, text, len, &status);
    if (why != nullptr) {
      char msg[96];
      snprintf(msg, sizeof(msg), "Not sent: %s", why);
      showToast(msg, kError);
    }
    // A direct message that couldn't go out is in the history marked failed; anything else is kept to try again.
    if (why == nullptr || (c.kind != kChannel && status == 503)) {
      text[0] = 0;
      len = 0;
      return true;
    }
    return false;
  }

  void send() {
    if (sendTo(open, draft, draft_len)) scroll = 0;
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

  // ---------- timeline

  static constexpr int kMenuItems = 7;

  // Which conversations the timeline shows, in `visible`: channels in slot order, then direct
  // conversations and rooms, newest first (as on the web page). Keeps the selected one selected.
  void buildTimelineRows() {
    buildChats();
    visible_count = 0;
    for (int ch = 0; ch < MAX_GROUP_CHANNELS; ch++) {
      for (int i = 0; i < conv_count; i++) {
        if (convs[i].kind == kChannel && convs[i].channel == ch) visible[visible_count++] = i;
      }
    }
    for (int i = 0; i < conv_count; i++) {
      if (convs[i].kind != kChannel) visible[visible_count++] = i;
    }
    int& s = sel[kTimeline];
    if (has_tl_target) {
      for (int r = 0; r < visible_count; r++) {
        if (sameConv(convs[visible[r]], tl_target)) {
          s = r;
          break;
        }
      }
    }
    if (s >= visible_count) s = visible_count - 1;
    if (s < 0) s = 0;
    if (visible_count > 0) {
      tl_target = convs[visible[s]];
      has_tl_target = true;
    }
  }

  uint32_t timelineStart(uint32_t now_s) const {
    return tl_live ? now_s - (uint32_t)(tl_secs * kLiveAt) : tl_start;
  }

  void pan(int dir) {
    const uint32_t t = now();
    const uint32_t span = tl_secs;
    tl_start = timelineStart(t) + (dir < 0 ? -(int32_t)(span / 4) : (int32_t)(span / 4));
    // Back at the newest messages: follow them again.
    tl_live = dir > 0 && tl_start + (uint32_t)(span * kLiveAt) >= t;
  }

  // Smooth panning from the trackball: rolled right (positive) moves forward in time.
  void panBy(float px) {
    const uint32_t t = now();
    if (tl_live && px >= 0) {
      tl_pan_frac = 0;
      return;  // already showing the newest
    }
    const float secs = px * (float)tl_secs / kLaneW + tl_pan_frac;
    const int32_t whole = (int32_t)secs;
    tl_pan_frac = secs - (float)whole;
    if (whole == 0) return;
    tl_start = timelineStart(t) + whole;
    tl_live = false;
    if (tl_start + (uint32_t)(tl_secs * kLiveAt) >= t) {
      tl_live = true;  // back at the newest messages: follow them again
      tl_pan_frac = 0;
    }
    dirty = true;
  }

  void setSpan(uint32_t secs, uint32_t mid) {
    secs = secs < kMinSpan ? kMinSpan : secs > kMaxSpan ? kMaxSpan : secs;
    if (!tl_live) tl_start = mid - secs / 2;  // keep the middle where it is
    tl_secs = secs;
  }

  // One step through kSpans.
  void zoom(int dir) {
    uint32_t next = tl_secs;
    if (dir < 0) {
      for (int i = kSpanCount - 1; i >= 0; i--) {
        if (kSpans[i] < tl_secs) {
          next = kSpans[i];
          break;
        }
      }
    } else {
      for (int i = 0; i < kSpanCount; i++) {
        if (kSpans[i] > tl_secs) {
          next = kSpans[i];
          break;
        }
      }
    }
    setSpan(next, tl_start + tl_secs / 2);
  }

  void selectRow(int r, bool follow = true) {
    tl_follow = follow;
    if (visible_count == 0) return;
    if (r < 0) r = 0;
    if (r >= visible_count) r = visible_count - 1;
    sel[kTimeline] = r;
    tl_target = convs[visible[r]];
    has_tl_target = true;
  }

  void runMenu(int item) {
    tl_menu = false;
    switch (item) {
      case 0:
        if (has_tl_target) openConv(tl_target);
        break;
      case 1: zoom(-1); break;
      case 2: zoom(1); break;
      case 3: tl_live = true; break;
      default: goTab(item - 3); break;  // Chats, Contacts, Device
    }
  }

  void handleTimeline(int ev) {
    if (tl_detail) {
      tl_detail = false;
      if (!(ev >= 0x20 && ev < 0x7F)) return;
      replyToDetail(false);  // typing answers the message that's open
    }
    if (tl_menu) {
      if (ev == TDeckInput::kUp) tl_menu_sel = (tl_menu_sel + kMenuItems - 1) % kMenuItems;
      else if (ev == TDeckInput::kDown) tl_menu_sel = (tl_menu_sel + 1) % kMenuItems;
      else if (ev == TDeckInput::kClick || ev == TDeckInput::kEnter || ev == TDeckInput::kRight) runMenu(tl_menu_sel);
      else if (ev == TDeckInput::kLeft || ev == TDeckInput::kBackspace) tl_menu = false;
      else if (ev == '+' || ev == '=') runMenu(1);
      else if (ev == '-' || ev == '_') runMenu(2);
      return;
    }
    if (ev == TDeckInput::kUp) {
      selectRow(sel[kTimeline] - 1);
    } else if (ev == TDeckInput::kDown) {
      selectRow(sel[kTimeline] + 1);
    } else if (ev == TDeckInput::kLeft) {
      pan(-1);
    } else if (ev == TDeckInput::kRight) {
      pan(1);
    } else if (ev == TDeckInput::kClick || ev == TDeckInput::kEnter) {
      if (tl_draft_len > 0 && has_tl_target) {
        if (sendTo(tl_target, tl_draft, tl_draft_len)) tl_live = true;
      } else {
        tl_menu = true;
        tl_menu_sel = 0;
      }
    } else if (ev == TDeckInput::kBackspace) {
      if (tl_draft_len > 0) tl_draft[--tl_draft_len] = 0;
    } else if (tl_draft_len == 0 && (ev == '+' || ev == '=')) {
      zoom(-1);
    } else if (tl_draft_len == 0 && (ev == '-' || ev == '_')) {
      zoom(1);
    } else if (ev >= 0x20 && ev < 0x7F && has_tl_target) {
      if (tl_draft_len < draftLimit(tl_target)) {
        tl_draft[tl_draft_len++] = (char)ev;
        tl_draft[tl_draft_len] = 0;
      } else {
        showToast("That's as long as one message can be", kWarn, 1500);
      }
    }
  }

  // ---------- touch

  void addHit(int x, int y, int w, int h, uint8_t kind, int arg) {
    if (n_hits >= kMaxHits) return;
    hits[n_hits++] = Hit{(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, kind, (int16_t)arg};
  }

  // The last thing drawn at (x, y), allowing a few pixels around small targets.
  const Hit* hitAt(int x, int y) const {
    for (int pass = 0; pass < 2; pass++) {
      const int slack = pass == 0 ? 0 : 4;
      for (int i = n_hits - 1; i >= 0; i--) {
        const Hit& h = hits[i];
        if (x >= h.x - slack && x < h.x + h.w + slack && y >= h.y - slack && y < h.y + h.h + slack) return &h;
      }
    }
    return nullptr;
  }

  void drawButton(Adafruit_GFX& g, int x, int y, int w, int h, const char* label, int id, bool primary = false) {
    g.fillRoundRect(x, y, w, h, 4, primary ? kAccent : kSelected);
    drawText(g, kSmall, x + (w - textWidth(kSmall, label)) / 2, y + h / 2 + 4, label, primary ? kBg : kText);
    addHit(x, y, w, h, kHitButton, id);
  }

  void defaultCalibration() {
    // The controller reports the panel upright (240 x 320); the screen is turned to landscape. With
    // the panel at rotation 3 (LilyGo's own examples' landscape) x follows the long axis and y runs
    // against the short one; rotation 1 is the same turned round.
#if defined(DISPLAY_ROTATION) && DISPLAY_ROTATION == 1
    const float c[6] = {0, -1, W - 1, 1, 0, 0};
#else
    const float c[6] = {0, 1, 0, -1, 0, H - 1};
#endif
    memcpy(cal, c, sizeof(cal));
  }

  void loadCalibration() {
    defaultCalibration();
#if defined(ESP32)
    File f = SPIFFS.open(kCalibFile, "r");
    if (!f) return;
    char buf[160];
    const size_t n = f.readBytes(buf, sizeof(buf) - 1);
    f.close();
    buf[n] = 0;
    float c[6];
    if (sscanf(buf, "%f %f %f %f %f %f", &c[0], &c[1], &c[2], &c[3], &c[4], &c[5]) == 6) memcpy(cal, c, sizeof(cal));
#endif
  }

  bool saveCalibration() {
#if defined(ESP32)
    File f = SPIFFS.open(kCalibFile, "w");
    if (!f) return false;
    f.printf("%.6f %.6f %.3f %.6f %.6f %.3f\n", cal[0], cal[1], cal[2], cal[3], cal[4], cal[5]);
    f.close();
#endif
    return true;
  }

  void mapPoint(const TDeckTouch::Point& p, int& x, int& y) const {
    x = (int)lroundf(cal[0] * p.x + cal[1] * p.y + cal[2]);
    y = (int)lroundf(cal[3] * p.x + cal[4] * p.y + cal[5]);
  }

  void startCalibration() {
    calib_step = 0;
    screen = kCalib;
  }

  // Three taps on known places give the map from the controller to the screen (it may be turned or mirrored).
  void calibrationTap() {
    calib_raw[calib_step++] = touch_raw0;
    if (calib_step < 3) return;
    screen = tab;
    const float u0 = calib_raw[0].x, v0 = calib_raw[0].y, u1 = calib_raw[1].x, v1 = calib_raw[1].y,
                u2 = calib_raw[2].x, v2 = calib_raw[2].y;
    const float det = u0 * (v1 - v2) - v0 * (u1 - u2) + (u1 * v2 - u2 * v1);
    if (fabsf(det) < 100) {
      showToast("Those taps were too close together: try again", kError);
      return;
    }
    float c[6];
    for (int axis = 0; axis < 2; axis++) {
      const int16_t* t = axis == 0 ? kCalX : kCalY;
      const float x0 = t[0], x1 = t[1], x2 = t[2];
      c[3 * axis + 0] = (x0 * (v1 - v2) - v0 * (x1 - x2) + (x1 * v2 - x2 * v1)) / det;
      c[3 * axis + 1] = (u0 * (x1 - x2) - x0 * (u1 - u2) + (u1 * x2 - u2 * x1)) / det;
      c[3 * axis + 2] = (u0 * (v1 * x2 - v2 * x1) - v0 * (u1 * x2 - u2 * x1) + x0 * (u1 * v2 - u2 * v1)) / det;
    }
    memcpy(cal, c, sizeof(cal));
    showToast(saveCalibration() ? "Touch screen calibrated" : "Calibrated, but it couldn't be saved",
              saveCalibration() ? kGood : kWarn);
  }

  // Finds a message in the history by its id.
  const FarscapeMsg* findMessage(uint32_t seq) const {
    FarscapeWeb& web = mesh->farscape;
    for (int i = web.historyCount() - 1; i >= 0; i--) {
      const FarscapeMsg* m = web.historyAt(i);
      if (m->seq == seq) return m->kind == FarscapeMsg::DELETED ? nullptr : m;
      if (m->seq < seq) break;
    }
    return nullptr;
  }

  // The timeline row of a message's conversation, or -1.
  int rowOf(const FarscapeMsg* m) const {
    for (int r = 0; r < visible_count; r++) {
      if (inConv(convs[visible[r]], m)) return r;
    }
    return -1;
  }

  // Chooses the open message's conversation to write to; in a channel or room, starts with @[name].
  void replyToDetail(bool open_chat) {
    tl_detail = false;
    const FarscapeMsg* m = findMessage(tl_detail_seq);
    if (m == nullptr) return;
    const int r = rowOf(m);
    if (r < 0) return;
    selectRow(r);
    if (open_chat) {
      openConv(tl_target);
      return;
    }
    if (!m->out && tl_target.kind != kDm && m->name[0] != 0 && tl_draft_len == 0) {
      char mention[48];
      snprintf(mention, sizeof(mention), "@[%s] ", m->name);
      const int n = (int)strlen(mention);
      if (n < draftLimit(tl_target)) {
        memcpy(tl_draft, mention, n + 1);
        tl_draft_len = n;
      }
    }
  }

  void pressButton(int id) {
    switch (id) {
      case kBtnZoomIn: zoom(-1); break;
      case kBtnZoomOut: zoom(1); break;
      case kBtnLatest:
        if (screen == kConvo) scroll = 0;
        else tl_live = true;
        break;
      case kBtnMenu:
        tl_menu = true;
        tl_menu_sel = 0;
        break;
      case kBtnSend:
        if (screen == kConvo) send();
        else if (screen == kTimeline && has_tl_target && sendTo(tl_target, tl_draft, tl_draft_len)) tl_live = true;
        break;
      case kBtnBack: handleConvo(TDeckInput::kLeft); break;
      case kBtnOk: finishPrompt(); break;
      case kBtnCancel: screen = tab; break;
      case kBtnReply: replyToDetail(false); break;
      case kBtnOpen: replyToDetail(true); break;
      case kBtnClose: tl_detail = false; break;
    }
  }

  void tap(int x, int y) {
    if (screen == kCalib) {
      calibrationTap();
      return;
    }
    const Hit* h = hitAt(x, y);
    if (h == nullptr) return;
    switch (h->kind) {
      case kHitToast: toast[0] = 0; break;
      case kHitTab: goTab(h->arg); break;
      case kHitRow:
        sel[tab] = h->arg;
        if (screen != kDevice) rememberSelectedConv();
        handleTab(TDeckInput::kClick);
        break;
      case kHitTlRow:
        // Tapping the name of the row already chosen opens it; otherwise a tap chooses the row.
        if (h->arg == sel[kTimeline] && x < kNameW && has_tl_target) openConv(tl_target);
        else selectRow(h->arg, false);
        break;
      case kHitClip: {
        const Clip& cl = clips[h->arg];
        const FarscapeMsg* m = mesh->farscape.historyAt(cl.msg);
        if (m == nullptr) break;
        tl_detail_seq = m->seq;
        tl_detail = true;
        selectRow(cl.row, false);
        break;
      }
      case kHitMenu: runMenu(h->arg); break;
      case kHitDismiss:
        tl_menu = false;
        tl_detail = false;
        break;
      case kHitButton: pressButton(h->arg); break;
      default: break;
    }
  }

  void dragBegin(int x, int y, bool horizontal) {
    (void)x;
    drag = kDragNone;
    if (screen == kTimeline && !tl_menu && !tl_detail && y >= kHeaderH && y < H - kTimelineBarH) {
      if (horizontal) {
        drag = kDragPan;
        drag_t0 = timelineStart(now());
      } else if (y >= kHeaderH + kRulerH) {
        drag = kDragRows;
        drag_v0 = tl_first;
      }
    } else if ((screen == kChats || screen == kContacts) && !horizontal && y >= kHeaderH && y < H - kFooterH) {
      drag = kDragList;
      drag_v0 = top[tab];
    } else if (screen == kConvo && !horizontal && y >= kHeaderH) {
      drag = kDragConvo;
      drag_v0 = scroll;
    }
  }

  void dragMove(int dx, int dy) {
    switch (drag) {
      case kDragPan:
        tl_live = false;
        tl_start = drag_t0 - (int32_t)((int64_t)dx * tl_secs / kLaneW);
        break;
      case kDragRows: {
        // Rows follow the finger, a whole row at a time.
        int first = drag_v0, off = -dy;
        while (off > 0 && first < visible_count - 1 && off >= tl_row_h[first] / 2) off -= tl_row_h[first++];
        while (off < 0 && first > 0 && -off >= tl_row_h[first - 1] / 2) off += tl_row_h[--first];
        tl_first = first;
        tl_follow = false;
        break;
      }
      case kDragList: {
        int t = drag_v0 - dy / (kRowH / 2) / 2;
        const int max_top = visible_count > kListRows ? visible_count - kListRows : 0;
        t = t < 0 ? 0 : t > max_top ? max_top : t;
        top[tab] = t;
        if (sel[tab] < t) sel[tab] = t;
        if (sel[tab] > t + kListRows - 1) sel[tab] = t + kListRows - 1;
        if (screen == kChats) rememberSelectedConv();
        break;
      }
      case kDragConvo: scroll = drag_v0 + dy > 0 ? drag_v0 + dy : 0; break;
      default: break;
    }
  }

  void dragEnd() {
    if (drag == kDragPan) tl_live = tl_start + (uint32_t)(tl_secs * kLiveAt) >= now();
    drag = kDragNone;
  }

  // Called every loop with the fingers on the screen, in the controller's coordinates.
  void handleTouch(const TDeckTouch::Point* raw, int n) {
    if (n > 0) last_input = millis();
    if (!touch_down) {
      if (n == 0) return;
      touch_down = true;
      touch_drag = touch_pinch = false;
      touch_swallow = !display->backlightOn();  // a touch that wakes the screen does nothing else
      if (touch_swallow) {
        wake();
        return;
      }
      touch_raw0 = raw[0];
      mapPoint(raw[0], touch_x0, touch_y0);
      return;
    }
    if (n == 0) {
      touch_down = false;
      if (touch_swallow) return;
      if (touch_drag) dragEnd();
      else if (!touch_pinch) tap(touch_x0, touch_y0);
      dirty = true;
      return;
    }
    if (touch_swallow) return;
    int x, y;
    mapPoint(raw[0], x, y);
    if (n >= 2 && screen == kTimeline && !tl_menu && !tl_detail) {
      // Two fingers on the timeline: pinch to show more or less time, around the middle.
      int x2, y2;
      mapPoint(raw[1], x2, y2);
      const float d = sqrtf((float)(x - x2) * (x - x2) + (float)(y - y2) * (y - y2)) + 1;
      if (!touch_pinch) {
        if (touch_drag) dragEnd();
        touch_pinch = true;
        pinch_d0 = d;
        pinch_span0 = tl_secs;
        pinch_mid = timelineStart(now()) + tl_secs / 2;
      } else {
        setSpan((uint32_t)(pinch_span0 * pinch_d0 / d), pinch_mid);
      }
      dirty = true;
      return;
    }
    if (touch_pinch) return;  // until every finger is off
    const int dx = x - touch_x0, dy = y - touch_y0;
    if (!touch_drag && (abs(dx) > kDragStart || abs(dy) > kDragStart)) {
      touch_drag = true;
      dragBegin(touch_x0, touch_y0, abs(dx) > abs(dy));
    }
    if (touch_drag) {
      dragMove(dx, dy);
      dirty = true;
    }
  }

  // ---------- input

  void handle(int ev) {
    switch (screen) {
      case kTimeline: handleTimeline(ev); break;
      case kChats:
      case kContacts:
      case kDevice: handleTab(ev); break;
      case kConvo: handleConvo(ev); break;
      case kPrompt: handlePrompt(ev); break;
      case kCalib:
        if (ev == TDeckInput::kLeft || ev == TDeckInput::kBackspace) screen = tab;
        break;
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
        else if (s == 3) startPrompt(kCommand);
        else startCalibration();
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
    // The open tab in bold, the others small.
    static const char* const kNames[kTabs] = {"Timeline", "Chats", "Contacts", "Device"};
    int x = 6;
    for (int i = 0; i < kTabs; i++) {
      const bool active = i == (int)tab;
      const GFXfont* f = active ? kBold : kSmall;
      const int w = textWidth(f, kNames[i]);
      drawText(g, f, x, active ? 16 : 14, kNames[i], active ? kText : kMuted);
      if (active) g.fillRect(x, kHeaderH - 3, w, 3, kAccent);
      const int tab_x = x;
      x += w;
      if (i == kChats) {
        const int unread = totalUnread();
        if (unread > 0) {
          char n[8];
          snprintf(n, sizeof(n), unread > 99 ? "99+" : "%d", unread);
          const int bw = textWidth(kSmall, n) + 6;
          g.fillRoundRect(x + 3, 5, bw, 12, 6, kAccent);
          drawText(g, kSmall, x + 6, 14, n, kBg);
          x += bw + 3;
        }
      }
      addHit(tab_x - 4, 0, x - tab_x + 8, kHeaderH, kHitTab, i);
      x += 8;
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

  // The label a message has on the timeline: "You: ...", "Name: ..." in channels and rooms, else its text.
  void clipLabel(const Conv& c, const FarscapeMsg* m, char* out, size_t cap) {
    char raw[sizeof(m->name) + 48];
    if (m->out) snprintf(raw, sizeof(raw), "You: %.40s", m->text);
    else if (c.kind != kDm && m->name[0] != 0) snprintf(raw, sizeof(raw), "%s: %.40s", m->name, m->text);
    else snprintf(raw, sizeof(raw), "%.40s", m->text);
    screenText(raw, out, cap);
    for (char* p = out; *p != 0; p++) {
      if (*p == '\n') *p = ' ';
    }
  }

  void drawRuler(Adafruit_GFX& g, int y, uint32_t start, uint32_t span, float pps, int rows_bottom) {
    g.fillRect(0, y, W, kRulerH, kBar);
    const int tz = mesh->farscape.tzMinutes();
    static const uint32_t kSteps[] = {10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 10800, 21600, 43200, 86400};
    uint32_t step = 86400;
    for (uint32_t st : kSteps) {
      if (st * pps >= 48) {
        step = st;
        break;
      }
    }
    const int32_t off = tz * 60;
    const int64_t local_start = (int64_t)start + off;
    for (int64_t lt = ((local_start + step - 1) / step) * step; lt < local_start + (int64_t)span; lt += step) {
      const uint32_t t = (uint32_t)(lt - off);
      const int x = kLaneX + (int)((t - start) * pps);
      g.drawFastVLine(x, y + kRulerH, rows_bottom - y - kRulerH, kBar);
      g.drawFastVLine(x, y + kRulerH - 3, 3, kMuted);
      const eink::Civil c = eink::civil(t, tz);
      char label[12];
      if (c.hour == 0 && c.minute == 0) {
        static const char* const kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        snprintf(label, sizeof(label), "%s %d", kDays[c.weekday], c.day);
      } else {
        snprintf(label, sizeof(label), "%02d:%02d", c.hour, c.minute);
      }
      const int lx = x - textWidth(kSmall, label) / 2;
      if (lx > kLaneX + 1 && lx + textWidth(kSmall, label) < W) drawText(g, kSmall, lx, y + 9, label, kMuted);
    }
    // The span, and whether it follows the newest messages.
    char sp[12];
    if (span < 3600) snprintf(sp, sizeof(sp), "%um", (unsigned)((span + 30) / 60));
    else if (span < 36000) snprintf(sp, sizeof(sp), "%.1fh", span / 3600.0f);
    else snprintf(sp, sizeof(sp), "%uh", (unsigned)((span + 1800) / 3600));
    g.fillRect(0, y, kNameW, kRulerH, kBar);
    drawText(g, kSmall, 6, y + 10, sp, kText);
    drawText(g, kSmall, 6 + textWidth(kSmall, sp) + 6, y + 10, tl_live ? "live" : "past", tl_live ? kGood : kWarn);
    g.drawFastVLine(kNameW - 1, y, kRulerH, kSelected);
  }

  void drawTimeline(Adafruit_GFX& g) {
    buildTimelineRows();
    const int rows_top = kHeaderH + kRulerH;
    const int rows_bottom = H - kTimelineBarH;
    const uint32_t t = now();
    const uint32_t span = tl_secs;
    const uint32_t start = timelineStart(t);
    const uint32_t end = start + span;
    const float pps = (float)kLaneW / span;
    const int rows = visible_count;

    // Where each conversation's row is, by channel slot and by key.
    int16_t channel_row[MAX_GROUP_CHANNELS];
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) channel_row[i] = -1;
    int first_direct = rows;
    for (int r = 0; r < rows; r++) {
      const Conv& c = convs[visible[r]];
      if (c.kind == kChannel) channel_row[c.channel] = r;
      else if (first_direct == rows) first_direct = r;
    }

    // The messages that reach into view, newest first, up to kMaxClips.
    FarscapeWeb& web = mesh->farscape;
    int n_clips = 0;
    for (int i = web.historyCount() - 1; i >= 0 && n_clips < kMaxClips; i--) {
      const FarscapeMsg* m = web.historyAt(i);
      if (m->ts > end || m->ts + span < start) continue;
      int row = -1;
      if (m->kind == FarscapeMsg::CHANNEL) {
        if (m->channel < MAX_GROUP_CHANNELS) row = channel_row[m->channel];
      } else if (m->kind == FarscapeMsg::DIRECT) {
        for (int r = first_direct; r < rows; r++) {
          if (memcmp(convs[visible[r]].key, m->peer, PUB_KEY_SIZE) == 0) {
            row = r;
            break;
          }
        }
      }
      if (row < 0) continue;
      Clip& cl = clips[n_clips++];
      cl.msg = i;
      cl.row = row;
    }

    // Place them, oldest first; one that would overlap another goes below it, as on the web page.
    int16_t right[MAX_GROUP_CHANNELS + kMaxDirect][kMaxLevels];
    uint8_t levels[MAX_GROUP_CHANNELS + kMaxDirect];
    for (int r = 0; r < rows; r++) {
      levels[r] = 1;
      for (int l = 0; l < kMaxLevels; l++) right[r][l] = -32000;
    }
    char label[64];
    for (int k = n_clips - 1; k >= 0; k--) {
      Clip& cl = clips[k];
      const FarscapeMsg* m = web.historyAt(cl.msg);
      clipLabel(convs[visible[cl.row]], m, label, sizeof(label));
      const int w = textWidth(kSmall, label) + 8;
      cl.w = w < kClipMaxW ? w : kClipMaxW;
      int x = kLaneX + (int)(((int64_t)m->ts - (int64_t)start) * pps);
      if (x + cl.w > W - 2 && x < W) x = W - 2 - cl.w > kLaneX ? W - 2 - cl.w : kLaneX;  // keep the newest in view
      if (x < -1000) x = -1000;
      cl.x = x;
      int lvl = -1, best = 0;
      for (int l = 0; l < kMaxLevels; l++) {
        if (right[cl.row][l] + 3 <= x) {
          lvl = l;
          break;
        }
        if (right[cl.row][l] < right[cl.row][best]) best = l;
      }
      if (lvl < 0) lvl = best;
      cl.level = lvl;
      right[cl.row][lvl] = x + cl.w;
      if (lvl + 1 > levels[cl.row]) levels[cl.row] = lvl + 1;
    }
    for (int r = 0; r < rows; r++) tl_row_h[r] = 4 + levels[r] * kClipH;

    // Scroll the rows so the selected one is on screen (unless a finger moved them).
    const int s = sel[kTimeline];
    if (tl_first >= rows) tl_first = rows > 0 ? rows - 1 : 0;
    if (tl_follow && s < tl_first) tl_first = s;
    while (tl_follow) {
      int h = 0;
      for (int r = tl_first; r <= s && r < rows; r++) h += tl_row_h[r];
      if (h <= rows_bottom - rows_top || tl_first >= s) break;
      tl_first++;
    }
    if (tl_first < 0) tl_first = 0;

    // Rows: lanes with their messages, then the names over the left edge.
    int y = rows_top;
    for (int r = tl_first; r < rows && y < rows_bottom; r++) {
      const Conv& c = convs[visible[r]];
      const int h = tl_row_h[r];
      const uint16_t colour = trackColour(c.name);
      if (r == s) g.fillRect(kLaneX, y, kLaneW, h, mix(colour, kBg, 10));
      g.drawFastHLine(0, y + h - 1, W, kBar);
      addHit(0, y, W, (y + h < rows_bottom ? h : rows_bottom - y), kHitTlRow, r);
      y += h;
    }
    drawRuler(g, kHeaderH, start, span, pps, y < rows_bottom ? y : rows_bottom);
    if (t >= start && t <= end) {
      const int nx = kLaneX + (int)((t - start) * pps);
      g.drawFastVLine(nx, rows_top, (y < rows_bottom ? y : rows_bottom) - rows_top, kAccent);
    }
    for (int k = n_clips - 1; k >= 0; k--) {
      const Clip& cl = clips[k];
      if (cl.row < tl_first || cl.x + cl.w < kLaneX + 12) continue;  // off screen, or only a sliver showing
      int ry = rows_top;
      for (int r = tl_first; r < cl.row; r++) ry += tl_row_h[r];
      if (ry >= rows_bottom) continue;
      const Conv& c = convs[visible[cl.row]];
      const FarscapeMsg* m = web.historyAt(cl.msg);
      const uint16_t colour = trackColour(c.name);
      const int cy = ry + 2 + cl.level * kClipH;
      const uint16_t fill = m->out ? kMine : mix(colour, kBg, 28);
      g.fillRect(cl.x, cy, cl.w, kClipH - 1, fill);
      g.fillRect(cl.x, cy, 2, kClipH - 1, m->status == FarscapeMsg::FAILED ? kError : colour);
      if (m->status == FarscapeMsg::FAILED) g.drawRect(cl.x, cy, cl.w, kClipH - 1, kError);
      // A message that started before the left edge shows its text from the edge.
      const int tx = cl.x > kLaneX ? cl.x : kLaneX;
      if (n_hits < kMaxHits - kHitsKept && cy + kClipH <= rows_bottom) {
        addHit(tx, cy, cl.x + cl.w - tx, kClipH - 1, kHitClip, k);
      }
      if (cl.x + cl.w - tx - 6 >= 18) {
        clipLabel(c, m, label, sizeof(label));
        drawClipped(g, kSmall, tx + 4, cy + 8, label, cl.x + cl.w - tx - 6, kText);
      }
    }
    y = rows_top;
    for (int r = tl_first; r < rows && y < rows_bottom; r++) {
      const Conv& c = convs[visible[r]];
      const int h = tl_row_h[r];
      const uint16_t colour = trackColour(c.name);
      g.fillRect(0, y, kNameW, h, r == s ? kSelected : kBg);
      g.fillRect(0, y, 3, h - 1, colour);
      drawClipped(g, kSmall, 7, y + 10, c.name, kNameW - 14, r == s ? kText : colour);
      if (c.unread > 0) g.fillCircle(kNameW - 6, y + 7, 2, kAccent);  // unread
      g.drawFastVLine(kNameW - 1, y, h, kSelected);
      y += h;
    }
    if (rows == 0) drawEmpty(g, "No conversations yet", "Add channels from the web page");
    if (t < kMinSaneEpoch) {
      drawEmpty(g, "The clock isn't set yet", "It's set from network time once Wi-Fi works");
    }

    addHit(0, kHeaderH, kNameW, kRulerH, kHitButton, kBtnLatest);  // the span: back to the newest
    drawTabs(g);
    drawTimelineBar(g);
    if (tl_menu) drawTimelineMenu(g);
    if (tl_detail) drawDetail(g);
  }

  // A message opened by tapping it: all of it, with Reply and Open.
  void drawDetail(Adafruit_GFX& g) {
    const FarscapeMsg* m = findMessage(tl_detail_seq);
    if (m == nullptr) {
      tl_detail = false;
      return;
    }
    const int r = rowOf(m);
    const Conv* c = r >= 0 ? &convs[visible[r]] : nullptr;
    addHit(0, 0, W, H, kHitDismiss, 0);
    screenText(m->text, text, sizeof(text));
    const int box_w = W - 24;
    int n = textlayout::wrap(text, box_w - 16, charWidth, (void*)kBody, lines, kMaxLines);
    if (n > 6) n = 6;
    const int box_h = 8 + kSmallH + kSmallH + 4 + n * kLineH + 6 + 22 + 8;
    const int bx = 12, by = (H - box_h) / 2 + 6;
    g.fillRoundRect(bx, by, box_w, box_h, 6, kBar);
    g.drawRoundRect(bx, by, box_w, box_h, 6, c != nullptr ? trackColour(c->name) : kAccent);
    addHit(bx, by, box_w, box_h, kHitBlock, 0);
    int y = by + 8 + 8;
    char when[24], line[96], who[40];
    formatTime(m->ts, now(), mesh->farscape.tzMinutes(), true, when, sizeof(when));
    snprintf(line, sizeof(line), "%s  %s", c != nullptr ? c->name : "", when);
    drawClipped(g, kSmall, bx + 8, y, line, box_w - 16, c != nullptr ? trackColour(c->name) : kMuted);
    y += kSmallH;
    if (m->out) {
      const char* st = m->status == FarscapeMsg::FAILED        ? "You, failed"
                       : m->status == FarscapeMsg::UNCONFIRMED ? "You, not confirmed"
                       : m->status == FarscapeMsg::DELIVERED   ? "You, delivered"
                       : m->status == FarscapeMsg::PENDING     ? "You, sending"
                                                               : "You";
      drawText(g, kSmall, bx + 8, y, st, m->status == FarscapeMsg::FAILED ? kError : kAccent);
    } else {
      screenText(m->name[0] ? m->name : (c != nullptr ? c->name : ""), who, sizeof(who));
      drawText(g, kSmall, bx + 8, y, who, kAccent);
    }
    y += 4;
    for (int i = 0; i < n; i++) {
      drawText(g, kBody, bx + 8, y + kAscent, &text[lines[i].start], kText, lines[i].len);
      y += kLineH;
    }
    const int btn_y = by + box_h - 8 - 22;
    drawButton(g, bx + 8, btn_y, 70, 22, "Reply", kBtnReply, true);
    drawButton(g, bx + 84, btn_y, 90, 22, "Open chat", kBtnOpen);
    drawButton(g, bx + box_w - 8 - 60, btn_y, 60, 22, "Close", kBtnClose);
  }

  void drawTimelineBar(Adafruit_GFX& g) {
    const int top_y = H - kTimelineBarH;
    g.fillRect(0, top_y, W, kTimelineBarH, kBar);
    g.drawFastHLine(0, top_y, W, kSelected);
    if (!has_tl_target) {
      drawText(g, kSmall, 8, top_y + 16, "Nothing to write to yet", kMuted);
      return;
    }
    const uint16_t colour = trackColour(tl_target.name);
    if (tl_draft_len == 0) {
      // Buttons on the right: zoom out, zoom in, back to the newest, the menu.
      int bx = W - 4 - 38;
      drawButton(g, bx, top_y + 3, 38, 20, "Menu", kBtnMenu);
      bx -= 3 + 32;
      drawButton(g, bx, top_y + 3, 32, 20, "Now", kBtnLatest, tl_live);
      bx -= 3 + 24;
      drawButton(g, bx, top_y + 3, 24, 20, "+", kBtnZoomIn);
      bx -= 3 + 24;
      drawButton(g, bx, top_y + 3, 24, 20, "-", kBtnZoomOut);
      int x = drawText(g, kSmall, 8, top_y + 11, "To ", kMuted);
      drawClipped(g, kSmall, x, top_y + 11, tl_target.name, bx - 6 - x, colour);
      drawClipped(g, kSmall, 8, top_y + 22, "Type, or tap a message", bx - 14, kMuted);
      return;
    }
    char name[16];
    StrHelper::strncpy(name, tl_target.name, sizeof(name));
    int x = drawText(g, kSmall, 6, top_y + 16, name, colour);
    x = drawText(g, kSmall, x, top_y + 16, ":", colour) + 4;
    char left[8];
    const int remaining = draftLimit(tl_target) - tl_draft_len;
    snprintf(left, sizeof(left), "%d", remaining);
    drawButton(g, W - 4 - 44, top_y + 3, 44, 20, "Send", kBtnSend, true);
    const int right = W - 4 - 44 - 6 - textWidth(kSmall, left);
    drawText(g, kSmall, right, top_y + 16, left, remaining < 10 ? kWarn : kMuted);
    // The end of the message, as much as fits.
    const char* shown = tl_draft;
    while (*shown != 0 && textWidth(kBody, shown) > right - 10 - x) shown++;
    int cx = drawText(g, kBody, x, top_y + 18, shown, kText);
    for (int i = tl_draft_len - 1; i >= 0 && tl_draft[i] == ' '; i--) cx += charWidth((void*)kBody, ' ');
    g.fillRect(cx + 1, top_y + 6, 2, kLineH - 4, kAccent);
  }

  void drawTimelineMenu(Adafruit_GFX& g) {
    char open_label[48], name[24];
    StrHelper::strncpy(name, has_tl_target ? tl_target.name : "", sizeof(name));
    snprintf(open_label, sizeof(open_label), "Open %s", name);
    const char* items[kMenuItems] = {open_label, "Zoom in  (+)", "Zoom out  (-)", "Back to the newest",
                                     "Chats", "Contacts", "Device"};
    const int row_h = 20;
    const int w = 200, h = kMenuItems * row_h + 8;
    const int x = (W - w) / 2, y = (H - h) / 2 + 4;
    addHit(0, 0, W, H, kHitDismiss, 0);
    g.fillRoundRect(x, y, w, h, 6, kBar);
    g.drawRoundRect(x, y, w, h, 6, kAccent);
    addHit(x, y, w, h, kHitBlock, 0);
    for (int i = 0; i < kMenuItems; i++) {
      const int ry = y + 4 + i * row_h;
      addHit(x, ry, w, row_h, kHitMenu, i);
      if (i == tl_menu_sel) g.fillRect(x + 3, ry, w - 6, row_h, kSelected);
      if (i == 4) g.drawFastHLine(x + 8, ry, w - 16, kSelected);
      drawClipped(g, kBody, x + 10, ry + 15, items[i], w - 20, kText);
    }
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
      addHit(0, y, W, kRowH, kHitRow, vi);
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
    drawFooter(g, "Tap or click to open  < >: tabs  Type: search");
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
      addHit(0, y, W, kRowH, kHitRow, vi);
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
    drawFooter(g, "Tap or click to message  < >: tabs  Type: search");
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
                                                         "Wi-Fi network", "Run a command",
                                                         "Calibrate the touch screen"};
    const int top_y = H - kFooterH - kDeviceActions * kDeviceRowH;
    for (int i = 0; i < kDeviceActions; i++) {
      const int ry = top_y + i * kDeviceRowH;
      if (i == sel[kDevice]) g.fillRect(0, ry, W, kDeviceRowH, kSelected);
      addHit(0, ry, W, kDeviceRowH, kHitRow, i);
      drawText(g, kBody, 12, ry + 16, kActions[i], kText);
      if (i == 2) {
        screenText(net.getWifiSSID()[0] ? net.getWifiSSID() : "not set", s, sizeof(s));
        char clipped[24];
        StrHelper::strncpy(clipped, s, sizeof(clipped));
        drawRight(g, kSmall, W - 10, ry + 14, clipped, kMuted);
      }
    }
    drawTabs(g);
    // What input the device found, to tell a missing part from a fault in the screen.
    char hint[64];
    snprintf(hint, sizeof(hint), "Touch: %s   Keyboard: %s", touch.found() ? "ready" : "not found",
             input.hasKeyboard() ? "ready" : "not heard yet");
    drawFooter(g, hint);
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
      addHit(W - 62, area_bottom - 16, 56, 13, kHitButton, kBtnLatest);
    }
  }

  void drawConvo(Adafruit_GFX& g) {
    // The message box: as many lines as the draft needs, up to kDraftLines.
    const int counter_w = 26 + 50;  // the bytes left, and Send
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
    addHit(0, 0, 150, kHeaderH, kHitButton, kBtnBack);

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
    drawRight(g, kSmall, W - 56, box_top + 14, left, remaining < 10 ? kWarn : kMuted);
    if (draft_len > 0) drawButton(g, W - 50, box_top + 3, 44, 19, "Send", kBtnSend, true);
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
      char s[64], line[112];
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
    drawButton(g, W - 6 - 80, box_y + kLineH + 20, 80, 24, "OK", kBtnOk, true);
    drawButton(g, W - 6 - 80 - 8 - 80, box_y + kLineH + 20, 80, 24, "Cancel", kBtnCancel);
    drawText(g, kSmall, 8, H - 2, "Enter: OK   Backspace on empty, or <: cancel", kMuted);
  }

  void drawCalibration(Adafruit_GFX& g) {
    g.fillRect(0, 0, W, kHeaderH, kBar);
    drawText(g, kBold, 8, 16, "Calibrate the touch screen", kText);
    char line[48];
    snprintf(line, sizeof(line), "Tap the middle of the cross (%d of 3)", calib_step + 1);
    drawCentered(g, kSmall, 125, line, kText);
    drawCentered(g, kSmall, 140, "Roll the trackball left to cancel", kMuted);
    const int x = kCalX[calib_step], y = kCalY[calib_step];
    g.drawFastHLine(x - 10, y, 21, kAccent);
    g.drawFastVLine(x, y - 10, 21, kAccent);
    g.drawCircle(x, y, 5, kAccent);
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
    addHit(10, y, W - 20, h, kHitToast, 0);  // tap to dismiss
  }

  void render() {
    Adafruit_GFX& g = display->gfx();
    n_hits = 0;
    g.fillScreen(kBg);
    g.setTextWrap(false);
    switch (screen) {
      case kTimeline: drawTimeline(g); break;
      case kChats: drawChats(g); break;
      case kContacts: drawContacts(g); break;
      case kDevice: drawDevice(g); break;
      case kConvo: drawConvo(g); break;
      case kPrompt: drawPrompt(g); break;
      case kCalib: drawCalibration(g); break;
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
    sig = sig * 31 + (touch.found() ? 1 : 0) + (input.hasKeyboard() ? 2 : 0);
    if (screen == kTimeline && tl_live) sig = sig * 31 + t / (tl_secs / kLaneW + 1);  // follow the clock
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
  s->clips = static_cast<Clip*>(allocate(sizeof(Clip) * kMaxClips));
  if (s->convs == nullptr || s->contacts == nullptr || s->visible == nullptr || s->msg_idx == nullptr ||
      s->clips == nullptr) {
    Adafruit_GFX& g = _display->gfx();
    g.fillScreen(kBg);
    drawCentered(g, kBody, 120, "Not enough memory for the screen", kError);
    _display->flush();
    return;
  }
  s->input.begin(Wire);
  s->touch.begin(Wire);
  s->loadCalibration();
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
  const bool watching = _display->backlightOn() &&
                        ((s.screen == kTimeline && s.tl_live && !s.tl_menu) ||
                         (s.screen == kConvo && s.open.kind != kChannel &&
                          memcmp(s.open.key, from.id.pub_key, PUB_KEY_SIZE) == 0));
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
  const bool watching = _display->backlightOn() &&
                        ((s.screen == kTimeline && s.tl_live && !s.tl_menu) ||
                         (s.screen == kConvo && s.open.kind == kChannel && strcmp(s.open.name, name) == 0));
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

  // On the Timeline, rolling sideways slides through time; elsewhere it changes tab.
  s.input.setPanning(s.screen == kTimeline && !s.tl_menu && !s.tl_detail);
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
  {
    const float px = s.input.takePan();
    if (px != 0 && !_display->backlightOn()) {
      s.wake();
      s.ignore_until = millis() + kWakeIgnoreMs;
    } else if (px != 0 && (long)(millis() - s.ignore_until) >= 0) {
      s.last_input = millis();
      s.panBy(px);
    }
  }
  {
    TDeckTouch::Point raw[2];
    s.handleTouch(raw, s.touch.read(raw, 2));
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
