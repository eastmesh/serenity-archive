#include "EinkPage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace eink {

// Old e-reader browsers: prefixed flexbox, no custom properties, no grid, no gap.
const char kStyle[] =
    "*{box-sizing:border-box}"
    "html{background:#fff;color:#000}"
    "body{margin:0 auto;max-width:44em;padding:.6em .8em 2em;font:20px/1.4 Georgia,'Bookerly',serif;-webkit-text-size-adjust:100%}"
    "a{color:#000}"
    "h1{font-size:1.3em;margin:0}"
    "header{border-bottom:3px solid #000;padding-bottom:.3em}"
    ".status{margin:0;font-size:.85em}"
    ".back{display:block;margin-top:.3em;font-weight:bold}"
    ".pager{display:-webkit-box;display:-webkit-flex;display:flex;margin:.6em 0}"
    ".pager a,.pager span{-webkit-box-flex:1;-webkit-flex:1;flex:1;display:block;min-height:2.4em;line-height:2.4em;text-align:center;border:2px solid #000;text-decoration:none;font-weight:bold}"
    ".pager span{border-style:dotted;color:#555;font-weight:normal}"
    ".pager a+a,.pager span+a{margin-left:.4em}"
    ".filter-note{margin:.2em 0;font-size:.85em}"
    "ol{list-style:none;margin:0;padding:0}"
    ".day{margin:1em 0 .3em;padding:.15em .4em;background:#000;color:#fff;font-weight:bold}"
    ".gap{margin:.4em 0;text-align:center;font-size:.8em;font-style:italic}"
    ".gap:before,.gap:after{content:' \xE2\x80\x94 '}"
    ".msg{padding:.45em 0;border-bottom:1px solid #000}"
    ".msg.out{padding-left:.6em;border-left:6px solid #000}"
    ".meta{font-size:.8em;margin-bottom:.15em}"
    ".meta time{font-weight:bold;margin-right:.4em}"
    ".track{display:inline-block;padding:0 .35em;border:2px solid #000}"
    ".track.dm{border-style:dashed}"
    ".track.room{border-style:double;border-width:4px}"
    ".msg p,.quote p{margin:0;word-wrap:break-word;overflow-wrap:break-word}"
    ".reply,.write{display:inline-block;margin-top:.3em;padding:.1em .8em;border:2px solid #000;text-decoration:none;font-size:.85em;font-weight:bold}"
    ".quote{margin:.6em 0;padding:.4em .6em;border-left:6px solid #000}"
    "form label{display:block;font-weight:bold;margin:.6em 0 .2em}"
    "textarea,input{display:block;width:100%;font:inherit;border:2px solid #000;padding:.3em;background:#fff;color:#000}"
    "textarea{min-height:6em}"
    ".hint{font-size:.8em;margin:.2em 0}"
    ".actions{display:-webkit-box;display:-webkit-flex;display:flex;margin:.6em 0}"
    ".actions button,.actions a{-webkit-box-flex:1;-webkit-flex:1;flex:1;display:block;min-height:2.4em;text-align:center;border:2px solid #000;background:#fff;color:#000;font:inherit;line-height:2.4em;font-weight:bold;text-decoration:none}"
    ".actions a{margin-left:.4em;font-weight:normal}"
    ".error{padding:.4em .6em;border:3px solid #000;font-weight:bold}"
    ".delivery{display:block;font-size:.8em;font-style:italic}"
    ".empty{margin:2em 0;text-align:center}"
    ".tracks{margin-top:1.5em;border-top:3px solid #000;padding-top:.4em}"
    ".tracks h2{font-size:1em;margin:.2em 0 .4em}"
    ".tracks ul{list-style:none;margin:0;padding:0}"
    ".tracks li{display:inline-block;vertical-align:top;margin:0 .4em .4em 0}"
    ".tracks a{display:block;min-height:2.2em;line-height:2.2em;padding:0 .6em;border:2px solid #000;text-decoration:none}"
    ".tracks a.on{background:#000;color:#fff}"
    "footer{margin-top:1.2em;font-size:.8em}";

namespace {

const char* const kWeekdays[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* const kMonths[12] = {"January", "February", "March",     "April",   "May",      "June",
                                 "July",    "August",   "September", "October", "November", "December"};
const char kDot[] = " \xC2\xB7 ";  // " · "

struct Key {
  uint32_t time;
  uint32_t id;
};

bool less(const Key& a, const Key& b) { return a.time < b.time || (a.time == b.time && a.id < b.id); }
Key keyOf(const Entry& e) { return Key{e.time, e.id}; }

struct Query {
  int track;  // -1 for all
  bool before, after;
  Key cursor;
  bool autoUpdate;
  uint32_t reply;
  int write;
};

bool parseCursor(const char* v, Key& k) {
  char* end;
  unsigned long t = strtoul(v, &end, 10);
  if (end == v || *end != '.') return false;
  const char* id = end + 1;
  unsigned long i = strtoul(id, &end, 10);
  if (end == id || *end != 0) return false;
  k.time = (uint32_t)t;
  k.id = (uint32_t)i;
  return true;
}

Query parseQuery(const Source& src, const char* q) {
  Query out = {-1, false, false, {0, 0}, true, 0, -1};
  char v[40];
  if (formValue(q, "c", v, sizeof(v))) out.track = findTrack(src, v);
  if (formValue(q, "before", v, sizeof(v))) out.before = parseCursor(v, out.cursor);
  if (!out.before && formValue(q, "after", v, sizeof(v))) out.after = parseCursor(v, out.cursor);
  if (formValue(q, "auto", v, sizeof(v))) out.autoUpdate = strcmp(v, "0") != 0;
  if (formValue(q, "reply", v, sizeof(v))) out.reply = (uint32_t)strtoul(v, nullptr, 10);
  if (formValue(q, "write", v, sizeof(v))) out.write = findTrack(src, v);
  return out;
}

bool matches(const Entry& e, int track) { return track < 0 || e.track == track; }

// The newest message (by time, then id) below `bound`, or the newest of all without one.
bool newestBelow(const Source& src, int track, const Key* bound, Entry& out) {
  bool found = false;
  Entry e;
  const int n = src.entryCount();
  for (int i = 0; i < n; i++) {
    if (!src.entryAt(i, e) || !matches(e, track)) continue;
    if (bound != nullptr && !less(keyOf(e), *bound)) continue;
    if (!found || less(keyOf(out), keyOf(e))) {
      out = e;
      found = true;
    }
  }
  return found;
}

// The oldest message above `bound`.
bool oldestAbove(const Source& src, int track, const Key& bound, Entry& out) {
  bool found = false;
  Entry e;
  const int n = src.entryCount();
  for (int i = 0; i < n; i++) {
    if (!src.entryAt(i, e) || !matches(e, track)) continue;
    if (!less(bound, keyOf(e))) continue;
    if (!found || less(keyOf(e), keyOf(out))) {
      out = e;
      found = true;
    }
  }
  return found;
}

int countAbove(const Source& src, int track, const Key& bound) {
  int count = 0;
  Entry e;
  const int n = src.entryCount();
  for (int i = 0; i < n; i++) {
    if (src.entryAt(i, e) && matches(e, track) && less(bound, keyOf(e))) count++;
  }
  return count;
}

// The page: up to kPageSize messages, newest first.
struct Page {
  Entry items[kPageSize];
  int count;
  bool earlier;  // older messages exist
  bool latest;   // nothing newer
  bool hasNext;  // the message just after the page
  Entry next;
};

void latestPage(const Source& src, int track, Page& p) {
  p.count = 0;
  Entry e;
  const Key* bound = nullptr;
  Key k;
  while (p.count < kPageSize && newestBelow(src, track, bound, e)) {
    p.items[p.count++] = e;
    k = keyOf(e);
    bound = &k;
  }
}

void pickPage(const Source& src, const Query& q, Page& p) {
  p.count = 0;
  if (q.before) {
    Entry e;
    Key k = q.cursor;
    while (p.count < kPageSize && newestBelow(src, q.track, &k, e)) {
      p.items[p.count++] = e;
      k = keyOf(e);
    }
  } else if (q.after && countAbove(src, q.track, q.cursor) > kPageSize) {
    Entry asc[kPageSize];
    int n = 0;
    Key k = q.cursor;
    Entry e;
    while (n < kPageSize && oldestAbove(src, q.track, k, e)) {
      asc[n++] = e;
      k = keyOf(e);
    }
    for (int i = 0; i < n; i++) p.items[i] = asc[n - 1 - i];
    p.count = n;
  } else {
    latestPage(src, q.track, p);
  }
  Entry e;
  if (p.count > 0) {
    Key oldest = keyOf(p.items[p.count - 1]);
    p.earlier = newestBelow(src, q.track, &oldest, e);
    p.hasNext = oldestAbove(src, q.track, keyOf(p.items[0]), p.next);
  } else {
    p.earlier = false;
    p.hasNext = false;
  }
  p.latest = !p.hasNext;
}

long daysOf(uint32_t t, int tz_minutes) {
  long long s = (long long)t + (long long)tz_minutes * 60;
  long long d = s / 86400;
  if (s % 86400 < 0) d--;
  return (long)d;
}

const char* kindClass(uint8_t k) { return k == kDm ? "dm" : k == kRoom ? "room" : "channel"; }

void trackLabel(Writer& w, const Track& t) {
  if (t.kind != kChannel) {
    w.raw(t.kind == kDm ? "DM" : "Room");
    w.raw(kDot);
  }
  w.esc(t.name, sizeof(t.name));
}

void clock(Writer& w, uint32_t t, int tz) {
  Civil c = civil(t, tz);
  w.two(c.hour);
  w.raw(":");
  w.two(c.minute);
}

void dayHeading(Writer& w, uint32_t t, const Context& ctx) {
  long d = daysOf(t, ctx.tz_minutes), today = daysOf(ctx.now, ctx.tz_minutes);
  if (d == today) {
    w.raw("Today");
    return;
  }
  if (d == today - 1) {
    w.raw("Yesterday");
    return;
  }
  Civil c = civil(t, ctx.tz_minutes);
  w.raw(kWeekdays[c.weekday]);
  w.raw(" ");
  w.num(c.day);
  w.raw(" ");
  w.raw(kMonths[c.month - 1]);
  if (c.year != civil(ctx.now, ctx.tz_minutes).year) {
    w.raw(" ");
    w.num(c.year);
  }
}

void gapText(Writer& w, uint32_t secs) {
  uint32_t d = secs / 86400, h = secs / 3600 % 24, m = secs / 60 % 60;
  if (d > 0) {
    w.num(d); w.raw(" d "); w.num(h); w.raw(" h");
  } else if (h > 0) {
    w.num(h); w.raw(" h "); w.num(m); w.raw(" min");
  } else {
    w.num(m); w.raw(" min");
  }
}

// /eink with the given conversation, page and auto-update setting. `amp` writes & as &amp; (for attributes).
void link(Writer& w, const Source& src, int track, const char* dir, const Key* k, bool autoUpdate, bool amp = true) {
  w.raw("/eink");
  char sep = '?';
  auto next = [&]() {
    if (sep == '?') w.raw("?");
    else w.raw(amp ? "&amp;" : "&");
    sep = '&';
  };
  if (track >= 0) {
    next();
    w.raw("c=");
    w.raw(src.trackAt(track)->id);
  }
  if (dir != nullptr && k != nullptr) {
    next();
    w.raw(dir);
    w.raw("=");
    w.num(k->time);
    w.raw(".");
    w.num(k->id);
  }
  if (!autoUpdate) {
    next();
    w.raw("auto=0");
  }
}

void head(Writer& w, const char* title) {
  w.raw("<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
  w.raw(title);
  w.raw("</title><link rel=\"stylesheet\" href=\"/eink.css\">");
}

int limitFor(const Context& ctx, const Track& t) { return t.kind == kChannel ? ctx.channel_limit : ctx.direct_limit; }

void writeStamp(Writer& w, const Source& src, const Context& ctx, int track) {
  int count = 0, problems = 0;
  uint32_t newest = 0;
  Entry e;
  const int n = src.entryCount();
  for (int i = 0; i < n; i++) {
    if (!src.entryAt(i, e) || !matches(e, track)) continue;
    count++;
    if (e.id > newest) newest = e.id;
    problems += e.problem;
  }
  Civil c = civil(ctx.now, ctx.tz_minutes);
  w.num(count); w.raw("."); w.num(newest); w.raw("."); w.num(problems); w.raw(".");
  w.num(c.year); w.raw("-"); w.num(c.month); w.raw("-"); w.num(c.day);
}

void formPage(Writer& w, const Source& src, const Context& ctx, int track, const Entry* quoted, const char* draft,
              const char* error, bool filtered) {
  const Track& t = *src.trackAt(track);
  head(w, quoted != nullptr ? "Reply" : "Write");
  w.raw("</head><body><header><h1>");
  w.raw(quoted != nullptr ? "Reply in " : "Write in ");
  trackLabel(w, t);
  w.raw("</h1></header>");
  if (quoted != nullptr) {
    w.raw("<div class=\"quote\"><div class=\"meta\"><time>");
    clock(w, quoted->time, ctx.tz_minutes);
    w.raw("</time></div><p>");
    const char* author = quoted->out ? "You" : quoted->author;
    if (author != nullptr && author[0] != 0) {
      w.raw("<b>");
      w.esc(author);
      w.raw(":</b> ");
    }
    w.esc(quoted->text);
    w.raw("</p></div>");
  }
  if (error != nullptr) {
    w.raw("<p class=\"error\">Not sent: ");
    w.esc(error);
    w.raw("</p>");
  }
  const int limit = limitFor(ctx, t);
  w.raw("<form method=\"post\" action=\"/eink\" accept-charset=\"utf-8\"><input type=\"hidden\" name=\"k\" value=\"");
  w.esc(ctx.token != nullptr ? ctx.token : "");
  w.raw("\"><input type=\"hidden\" name=\"to\" value=\"");
  w.raw(t.id);
  w.raw("\">");
  if (quoted != nullptr) {
    w.raw("<input type=\"hidden\" name=\"msg\" value=\"");
    w.num(quoted->id);
    w.raw("\">");
  }
  if (filtered) w.raw("<input type=\"hidden\" name=\"back\" value=\"1\">");
  w.raw("<label for=\"text\">");
  w.raw(quoted != nullptr ? "Your reply" : "Your message");
  w.raw("</label><textarea id=\"text\" name=\"text\" rows=\"4\" maxlength=\"");
  w.num(limit);
  w.raw("\" required>");
  if (draft != nullptr) {
    w.esc(draft);
  } else if (quoted != nullptr && t.kind != kDm && !quoted->out && quoted->author != nullptr && quoted->author[0] != 0) {
    // As on the main page, answering someone in a channel or room starts with their name.
    w.raw("@[");
    w.esc(quoted->author);
    w.raw("] ");
  }
  w.raw("</textarea><p class=\"hint\">Up to ");
  w.num(limit);
  w.raw(" bytes (letters with accents and emoji take more than one).</p>"
        "<div class=\"actions\"><button type=\"submit\">Send</button><a href=\"");
  link(w, src, filtered ? track : -1, nullptr, nullptr, true);
  w.raw("\">Cancel</a></div></form></body></html>");
}

void timeline(Writer& w, const Source& src, const Context& ctx, const Query& q) {
  Page p;
  pickPage(src, q, p);
  const int track = q.track;
  // Keep room for the closing part, whatever the messages take.
  const size_t reserve = 900;

  head(w, "Timeline");
  if (q.autoUpdate && p.latest) {
    // Plain ES3 for old browsers. Reload only when the stamp changes (or the session ended); any
    // other error waits for the next check. The n parameter keeps the browser from using its cache.
    w.raw("<script>(function(){var s=\"");
    writeStamp(w, src, ctx, track);
    w.raw("\",u=\"/eink/stamp");
    if (track >= 0) {
      w.raw("?c=");
      w.raw(src.trackAt(track)->id);
    }
    w.raw("\";function check(){var x;try{x=new XMLHttpRequest();}catch(e){return;}"
          "x.onreadystatechange=function(){if(x.readyState!==4)return;"
          "if((x.status===200&&x.responseText&&x.responseText!==s)||x.status===401){location.replace(\"");
    link(w, src, track, nullptr, nullptr, true, false);
    w.raw("\");return;}setTimeout(check,");
    w.num(kWatchSecs * 1000);
    w.raw(");};x.open(\"GET\",u+(u.indexOf(\"?\")<0?\"?\":\"&\")+\"n=\"+new Date().getTime(),true);x.send(null);}"
          "setTimeout(check,");
    w.num(kWatchSecs * 1000);
    w.raw(");})();</script><noscript><meta http-equiv=\"refresh\" content=\"");
    w.num(kAutoRefreshSecs);
    w.raw("; url=");
    link(w, src, track, nullptr, nullptr, true);
    w.raw("\"></noscript>");
  }
  w.raw("</head><body><header><h1>Serenity timeline</h1><p class=\"status\">");
  w.esc(ctx.device != nullptr ? ctx.device : "");
  w.raw(kDot);
  w.raw("updated ");
  clock(w, ctx.now, ctx.tz_minutes);
  w.raw("</p><a class=\"back\" href=\"/\">Full page</a></header>");

  const Key first = p.count > 0 ? keyOf(p.items[0]) : Key{0, 0};
  const Key last = p.count > 0 ? keyOf(p.items[p.count - 1]) : Key{0, 0};
  auto pager = [&]() {
    w.raw("<nav class=\"pager\">");
    if (p.count > 0 && p.earlier) {
      w.raw("<a href=\"");
      link(w, src, track, "before", &last, q.autoUpdate);
      w.raw("\">\xE2\x97\x80 Earlier</a>");
    } else {
      w.raw("<span>\xE2\x97\x80 Earlier</span>");
    }
    if (p.count > 0 && !p.latest) {
      w.raw("<a href=\"");
      link(w, src, track, "after", &first, q.autoUpdate);
      w.raw("\">Later \xE2\x96\xB6</a><a href=\"");
      link(w, src, track, nullptr, nullptr, q.autoUpdate);
      w.raw("\">Latest \xE2\x96\xB6\xE2\x96\xB6</a>");
    } else {
      w.raw("<a href=\"");
      link(w, src, track, nullptr, nullptr, q.autoUpdate);
      w.raw("\">Refresh</a>");
    }
    w.raw("</nav>");
  };
  pager();

  if (track >= 0) {
    w.raw("<p class=\"filter-note\">Showing only <b>");
    trackLabel(w, *src.trackAt(track));
    w.raw("</b>");
    w.raw(kDot);
    w.raw("<a href=\"");
    link(w, src, -1, nullptr, nullptr, q.autoUpdate);
    w.raw("\">show all</a></p><a class=\"write\" href=\"/eink?write=");
    w.raw(src.trackAt(track)->id);
    w.raw("\">Write a message</a>");
  }

  if (p.count == 0) {
    w.raw("<p class=\"empty\">No messages yet.</p>");
  } else {
    w.raw("<ol>");
    const Entry* prev = p.hasNext ? &p.next : nullptr;
    for (int i = 0; i < p.count; i++) {
      const Entry& e = p.items[i];
      const size_t m = w.mark();
      if (i == 0 || prev == nullptr || daysOf(prev->time, ctx.tz_minutes) != daysOf(e.time, ctx.tz_minutes)) {
        w.raw("<li class=\"day\">");
        dayHeading(w, e.time, ctx);
        w.raw("</li>");
      }
      if (prev != nullptr && prev->time > e.time && prev->time - e.time >= kQuietGap) {
        w.raw("<li class=\"gap\">");
        gapText(w, prev->time - e.time);
        w.raw(" with no messages</li>");
      }
      const Track* t = e.track >= 0 ? src.trackAt(e.track) : nullptr;
      w.raw(e.out ? "<li class=\"msg out\">" : "<li class=\"msg\">");
      w.raw("<div class=\"meta\"><time>");
      clock(w, e.time, ctx.tz_minutes);
      w.raw("</time>");
      if (t != nullptr) {
        w.raw("<span class=\"track ");
        w.raw(kindClass(t->kind));
        w.raw("\">");
        trackLabel(w, *t);
        w.raw("</span>");
      }
      w.raw("</div><p>");
      const char* author = e.out ? "You" : e.author;
      if (author != nullptr && author[0] != 0) {
        w.raw("<b>");
        w.esc(author);
        w.raw(":</b> ");
      }
      w.esc(e.text);
      if (e.problem == kFailed) w.raw("<span class=\"delivery\">Failed</span>");
      if (e.problem == kUnconfirmed) w.raw("<span class=\"delivery\">Not confirmed</span>");
      w.raw("</p>");
      if (t != nullptr) {
        w.raw("<a class=\"reply\" href=\"/eink?reply=");
        w.num(e.id);
        if (track >= 0) w.raw("&amp;back=1");
        w.raw("\">Reply</a>");
      }
      w.raw("</li>");
      if (!w.roomFor(reserve)) {
        w.rewind(m);
        break;
      }
      prev = &p.items[i];
    }
    w.raw("</ol>");
    pager();
  }

  // Conversation filter: channels always, others once they have messages.
  const size_t before_tracks = w.mark();
  w.raw("<section class=\"tracks\"><h2>Conversations</h2><ul><li><a href=\"");
  link(w, src, -1, nullptr, nullptr, q.autoUpdate);
  w.raw(track < 0 ? "\" class=\"on\">All</a></li>" : "\">All</a></li>");
  int shown = 0;
  for (int i = 0; i < src.trackCount(); i++) {
    if (!src.listed(i)) continue;
    const size_t m = w.mark();
    w.raw("<li><a href=\"");
    link(w, src, i, nullptr, nullptr, q.autoUpdate);
    w.raw(i == track ? "\" class=\"on\">" : "\">");
    trackLabel(w, *src.trackAt(i));
    w.raw("</a></li>");
    if (!w.roomFor(500)) {
      w.rewind(m);
      break;
    }
    shown++;
  }
  w.raw("</ul></section>");
  if (shown == 0) w.rewind(before_tracks);

  w.raw("<footer>Tap Reply under a message to answer it. Auto-update: <a href=\"");
  link(w, src, track, q.before ? "before" : q.after ? "after" : nullptr, &q.cursor, !q.autoUpdate);
  w.raw(q.autoUpdate ? "\">on (the latest page shows new messages as they arrive)" " \xC2\xB7 turn off</a>."
                     : "\">off \xC2\xB7 turn on</a>.");
  w.raw(" Times are UTC");
  int tz = ctx.tz_minutes;
  if (tz != 0) {
    w.raw(tz < 0 ? "\xE2\x88\x92" : "+");
    if (tz < 0) tz = -tz;
    w.num(tz / 60);
    if (tz % 60) {
      w.raw(":");
      w.two(tz % 60);
    }
  }
  w.raw("; set the time zone in Settings on the full page.</footer></body></html>");
}

}  // namespace

Writer::Writer(char* buf, size_t cap) : full(false), _buf(buf), _cap(cap), _len(0) {
  if (cap) buf[0] = 0;
}

void Writer::raw(const char* s) { raw(s, strlen(s)); }

void Writer::raw(const char* s, size_t n) {
  if (full || _len + n + 1 > _cap) {
    full = true;
    return;
  }
  memcpy(&_buf[_len], s, n);
  _len += n;
  _buf[_len] = 0;
}

void Writer::esc(const char* s, size_t max_len) {
  for (size_t i = 0; i < max_len && s[i] != 0; i++) {
    switch (s[i]) {
      case '&': raw("&amp;"); break;
      case '<': raw("&lt;"); break;
      case '>': raw("&gt;"); break;
      case '"': raw("&quot;"); break;
      case '\'': raw("&#39;"); break;
      default: raw(&s[i], 1); break;
    }
  }
}

void Writer::num(long v) {
  char t[16];
  snprintf(t, sizeof(t), "%ld", v);
  raw(t);
}

void Writer::two(int v) {
  char t[4] = {(char)('0' + (v / 10) % 10), (char)('0' + v % 10), 0, 0};
  raw(t);
}

void Writer::rewind(size_t m) {
  _len = m;
  full = false;
  if (_cap) _buf[_len] = 0;
}

Civil civil(uint32_t t, int tz_minutes) {
  long long s = (long long)t + (long long)tz_minutes * 60;
  long long z = s / 86400;
  long long secs = s % 86400;
  if (secs < 0) {
    secs += 86400;
    z--;
  }
  Civil c;
  c.weekday = (int)(((z % 7) + 11) % 7);  // 1970-01-01 was a Thursday
  c.hour = (int)(secs / 3600);
  c.minute = (int)(secs / 60 % 60);
  z += 719468;
  const long long era = (z >= 0 ? z : z - 146096) / 146097;
  const long long doe = z - era * 146097;
  const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const long long mp = (5 * doy + 2) / 153;
  c.day = (int)(doy - (153 * mp + 2) / 5 + 1);
  c.month = (int)(mp < 10 ? mp + 3 : mp - 9);
  c.year = (int)(yoe + era * 400 + (c.month <= 2 ? 1 : 0));
  return c;
}

bool formValue(const char* form, const char* key, char* out, size_t out_size) {
  if (form == nullptr || out_size == 0) return false;
  const size_t key_len = strlen(key);
  const char* p = form;
  while (*p != 0) {
    const char* end = strchr(p, '&');
    if (end == nullptr) end = p + strlen(p);
    if ((size_t)(end - p) > key_len && strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
      size_t n = 0;
      for (const char* s = p + key_len + 1; s < end; s++) {
        char c = *s;
        if (c == '+') {
          c = ' ';
        } else if (c == '%' && end - s >= 3) {
          auto hex = [](char h) -> int {
            if (h >= '0' && h <= '9') return h - '0';
            if (h >= 'a' && h <= 'f') return h - 'a' + 10;
            if (h >= 'A' && h <= 'F') return h - 'A' + 10;
            return -1;
          };
          int hi = hex(s[1]), lo = hex(s[2]);
          if (hi < 0 || lo < 0) return false;
          c = (char)(hi * 16 + lo);
          s += 2;
        }
        if (n + 1 >= out_size) return false;
        out[n++] = c;
      }
      out[n] = 0;
      return true;
    }
    if ((size_t)(end - p) == key_len && strncmp(p, key, key_len) == 0) {  // "key" with no value
      out[0] = 0;
      return true;
    }
    p = *end != 0 ? end + 1 : end;
  }
  return false;
}

int findTrack(const Source& src, const char* id) {
  if (id == nullptr || id[0] == 0) return -1;
  for (int i = 0; i < src.trackCount(); i++) {
    if (strcmp(src.trackAt(i)->id, id) == 0) return i;
  }
  return -1;
}

size_t renderPage(const Source& src, const Context& ctx, const char* query, char* buf, size_t cap) {
  Writer w(buf, cap);
  Query q = parseQuery(src, query);
  if (q.reply != 0) {
    Entry e;
    const int n = src.entryCount();
    for (int i = 0; i < n; i++) {
      if (src.entryAt(i, e) && e.id == q.reply && e.track >= 0) {
        char v[4];
        const bool back = formValue(query, "back", v, sizeof(v)) && strcmp(v, "1") == 0;
        formPage(w, src, ctx, e.track, &e, nullptr, nullptr, back);
        return w.len();
      }
    }
  } else if (q.write >= 0) {
    formPage(w, src, ctx, q.write, nullptr, nullptr, nullptr, true);
    return w.len();
  }
  timeline(w, src, ctx, q);
  return w.len();
}

size_t renderForm(const Source& src, const Context& ctx, const char* to, uint32_t msg, bool filtered,
                  const char* draft, const char* error, char* buf, size_t cap) {
  const int track = findTrack(src, to);
  if (track < 0) return 0;
  Writer w(buf, cap);
  Entry e;
  bool quoted = false;
  if (msg != 0) {
    const int n = src.entryCount();
    for (int i = 0; i < n && !quoted; i++) {
      quoted = src.entryAt(i, e) && e.id == msg && e.track == track;
    }
  }
  formPage(w, src, ctx, track, quoted ? &e : nullptr, draft, error, filtered);
  return w.len();
}

size_t renderStamp(const Source& src, const Context& ctx, const char* query, char* buf, size_t cap) {
  Writer w(buf, cap);
  char v[40];
  const int track = formValue(query, "c", v, sizeof(v)) ? findTrack(src, v) : -1;
  writeStamp(w, src, ctx, track);
  return w.len();
}

size_t renderSignIn(const char* error, char* buf, size_t cap) {
  Writer w(buf, cap);
  head(w, "Sign in");
  w.raw("</head><body><header><h1>Serenity</h1><p class=\"status\">E-reader page</p></header>");
  if (error != nullptr) {
    w.raw("<p class=\"error\">");
    w.esc(error);
    w.raw("</p>");
  }
  w.raw("<form method=\"post\" action=\"/eink\"><input type=\"hidden\" name=\"a\" value=\"login\">"
        "<label for=\"p\">Password</label><input id=\"p\" type=\"password\" name=\"password\">"
        "<div class=\"actions\"><button type=\"submit\">Sign in</button></div></form>"
        "<p class=\"hint\">The same password as the full page. Your browser needs cookies turned on.</p></body></html>");
  return w.len();
}

size_t backLink(const char* to, bool filtered, char* buf, size_t cap) {
  Writer w(buf, cap);
  w.raw("/eink");
  if (filtered && to != nullptr && to[0] != 0) {
    w.raw("?c=");
    for (const char* s = to; *s; s++) {
      if ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z')) w.raw(s, 1);
    }
  }
  return w.len();
}

}  // namespace eink
