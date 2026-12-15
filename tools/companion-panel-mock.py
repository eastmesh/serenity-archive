#!/usr/bin/env python3
"""A pretend Serenity web companion, for working on the pages without a device.

    python3 tools/companion-panel-mock.py [--port 8080]

then open http://127.0.0.1:8080/ and sign in with "password". With --setup-network it
starts with no Wi-Fi saved, as on the open setup network, and answers phones'
connectivity checks the way the captive portal does (landing page at /portal). It serves
src/helpers/web/companion/*.html straight from disk (reload to see edits) and answers
the same /login, /api/command and /api/farscape requests as the firmware, with made-up
contacts and a message heard every few seconds. Not used by the firmware build.
"""
import argparse
import hashlib
import html
import json
import pathlib
import random
import re
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

ROOT = pathlib.Path(__file__).resolve().parent.parent
PAGES = ROOT / "src/helpers/web/companion"
MAX_TEXT_LEN = 160
HISTORY = 400
MAX_CONTACTS = 350

lock = threading.Lock()
dev = {
    "boot": random.randint(1, 2**31),
    "rev": 0,
    "cfg": 0,             # bumped when the channels or settings are saved, by anyone (MyMesh::saveChannels/savePrefs)
    "ctr": 0,             # bumped when the contacts are saved (MyMesh::saveContacts)
    "rd": 0,              # read marks shared by every browser and the device's screen (FarscapeWeb::markRead)
    "reads": {"floor": 0, "c": {}, "d": {}},
    "seq": 0,
    "name": "Serenity Test",
    "key": hashlib.sha256(b"self").hexdigest(),
    "password": "password",
    "token": "",
    "ssid": "HomeNet",
    "setup_allowed": True,
    "ap_always": False,
    "ap_pwd": "",
    "connect_at": 0,      # when a newly saved Wi-Fi counts as connected (a few seconds, as on a device)
    "linger_until": 0,    # the setup network stays up a while for whoever set Wi-Fi up from it
    "setup_network": False,
    "portal_done": set(),
    "tz": 0,
    "channels": [{"i": 0, "name": "Public"}, {"i": 1, "name": "#local"}],
    "manual_add": False,
    "app_connected": False,
    "autoadd_config": 0,
    "autoadd_hops": 0,
    "history": [],
    # the MQTT bridge (FARSCAPE_MQTT_BRIDGE builds: the T-Deck); "unlocked" is the hidden /mqtt page being on
    "mqtt": {"unlocked": False, "enabled": False, "host": "", "port": 1883, "username": "", "password": "",
             "secret": "LVSITANOS", "delay": 500, "source": "sent", "toLora": True},
}
NAMES = ["Alice", "Bob 🚲", "Desk Node", "Hilltop Repeater", "Cafe Room", "Weather Sensor", "Carol"]
TYPES = [1, 1, 1, 2, 3, 4, 1]
CONTACTS = [
    {"key": hashlib.sha256(n.encode()).hexdigest(), "name": n, "type": t,
     "heard": int(time.time()) - random.randint(60, 90000), "direct": random.random() < 0.5, "fav": n == "Alice"}
    for n, t in zip(NAMES, TYPES)
]
CHATTER = ["anyone on?", "heard you 5/5", "@[Serenity Test] are you there?", "testing from the hill",
           "rain on the way", "morning all", "great signal today, three hops to the coast"]


def add(**m):
    dev["seq"] += 1
    dev["rev"] += 1
    m.update(seq=dev["seq"], rev=dev["rev"])
    m.setdefault("ts", int(time.time()))
    m.setdefault("out", False)
    dev["history"].append(m)
    del dev["history"][:-HISTORY]
    return m


def touch(m):
    dev["rev"] += 1
    m["rev"] = dev["rev"]


def mqtt_reply():
    """As MyMesh::handleBridgeApi's GET reply."""
    m = dev["mqtt"]
    connected = m["enabled"] and bool(m["host"]) and wifi_connected()
    state = ("off" if not m["enabled"] else "no broker set" if not m["host"] else "connected" if connected
             else "waiting for Wi-Fi")
    return {"enabled": m["enabled"], "host": m["host"], "port": m["port"], "username": m["username"],
            "password": bool(m["password"]), "secret": "" if m["secret"] == "LVSITANOS" else m["secret"], "delay": m["delay"], "source": m["source"],
            "toLora": m["toLora"], "repeat": False, "topic": "meshcore/bridge/packets", "wifi": wifi_connected(),
            "connected": connected, "state": state, "sent": 12 if connected else 0, "received": 30 if connected else 0,
            "rejected": 0}


def mqtt_apply(text):
    """As applyBridgeText: "key=value" lines onto a copy of the settings. Returns (settings, error)."""
    m = dict(dev["mqtt"])
    for line in text.split("\n"):
        line = line.rstrip("\r")
        if "=" not in line:
            continue
        k, v = line.split("=", 1)
        printable = all(ord(c) >= 0x20 and ord(c) != 0x7f for c in v)
        if k == "enabled":
            m["enabled"] = v[:1] == "1"
        elif k == "host":
            if not re.fullmatch(r"[A-Za-z0-9._-]*", v) or len(v) >= 64:
                return None, "use a host name or address only, without http:// or a port"
            m["host"] = v
        elif k == "port":
            n = int(v) if v.isdigit() else 0
            if not 1 <= n <= 65535:
                return None, "use a port from 1 to 65535"
            m["port"] = n
        elif k == "username":
            if len(v.encode()) >= 65 or not printable:
                return None, "username too long"
            m["username"] = v
        elif k == "password":
            if len(v.encode()) >= 96 or not printable:
                return None, "password too long"
            m["password"] = v
        elif k == "secret":
            if len(v.encode()) >= 16 or not printable:
                return None, "use a bridge secret of up to 15 characters"
            m["secret"] = v or "LVSITANOS"  # empty: the default
        elif k == "delay":
            n = int(v) if v.isdigit() else -1
            if not 0 <= n <= 10000:
                return None, "use a delay from 0 to 10000 ms"
            m["delay"] = n
        elif k == "source":
            if v not in ("sent", "heard"):
                return None, "source is sent or heard"
            m["source"] = v
        elif k == "toLora":
            m["toLora"] = v[:1] == "1"
    return m, None


def wifi_connected():
    return bool(dev["ssid"]) and time.time() >= dev["connect_at"]


def setup_network_up():
    if dev["ap_always"]:
        return True
    return dev["setup_allowed"] and (not wifi_connected() or time.time() < dev["linger_until"])


# ---------- the captive portal: what a phone's connectivity check gets back, as WebPanelServer.cpp answers it
APPLE_SUCCESS = "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>"
PROBES = {
    "/hotspot-detect.html": (200, "text/html", APPLE_SUCCESS),
    "/library/test/success.html": (200, "text/html", APPLE_SUCCESS),
    "/generate_204": (204, None, ""),
    "/gen_204": (204, None, ""),
    "/connecttest.txt": (200, "text/plain", "Microsoft Connect Test"),
    "/ncsi.txt": (200, "text/plain", "Microsoft NCSI"),
    "/success.txt": (200, "text/plain", "success\n"),
    "/canonical.html": (200, "text/html",
                        '<meta http-equiv="refresh" content="0;url=https://support.mozilla.org/kb/captive-portal"/>'),
}


def chatter():
    while True:
        time.sleep(random.uniform(4, 9))
        with lock:
            if random.random() < 0.7:
                add(ch=random.choice(dev["channels"])["i"], name=random.choice(["Alice", "Bob 🚲", "Carol"]),
                    text=random.choice(CHATTER))
            else:
                c = random.choice([c for c in CONTACTS if c["type"] == 1])
                add(peer=c["key"], name=c["name"], text=random.choice(CHATTER))
            for m in dev["history"]:  # acks arrive for pending direct messages
                if m.get("st") == "pending" and random.random() < 0.8:
                    m["st"] = "delivered" if random.random() < 0.8 else "unconfirmed"
                    touch(m)


# ---------- the e-reader page (/eink), as src/helpers/web/EinkPage.cpp draws it

EINK_PAGE = 8
QUIET_GAP = 30 * 60
DOT = " · "
WEEKDAYS = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"]
MONTHS = ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
          "November", "December"]


def eink_style():
    src = (ROOT / "src/helpers/web/EinkPage.cpp").read_text()
    block = src[src.index("const char kStyle[] ="):]
    block = block[:block.index(";\n")]
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', block)
    return "".join(parts).encode("latin-1").decode("unicode_escape").encode("latin-1").decode("utf-8")


def tz_text(m):
    return ("-" if m < 0 else "+") + "%d:%02d" % (abs(m) // 60, abs(m) % 60)


def civil(t, tz):
    lt = time.gmtime(t + tz * 60)
    return lt


def days_of(t, tz):
    return (t + tz * 60) // 86400


def esc(s):
    return html.escape(s, quote=True).replace("&#x27;", "&#39;")


def eink_tracks():
    """Every channel, then the contacts with messages, newest first (at most 32)."""
    tracks = [{"kind": "channel", "id": "c%d" % c["i"], "name": c["name"], "ch": c["i"]} for c in dev["channels"]]
    seen = []
    for m in reversed(dev["history"]):
        if m.get("del") or "peer" not in m or m["peer"] in seen or len(seen) >= 32:
            continue
        seen.append(m["peer"])
        c = next((c for c in CONTACTS if c["key"] == m["peer"]), None)
        tracks.append({"kind": "room" if c and c["type"] == 3 else "dm", "id": "d" + m["peer"][:16],
                       "name": c["name"] if c else m.get("name", ""), "peer": m["peer"]})
    return tracks


def eink_entries(tracks):
    out = []
    for m in dev["history"]:
        if m.get("del"):
            continue
        if "ch" in m:
            t = next((i for i, t in enumerate(tracks) if t.get("ch") == m["ch"]), -1)
        else:
            t = next((i for i, t in enumerate(tracks) if t.get("peer") == m["peer"]), -1)
        problem = 2 if m.get("st") == "failed" else 1 if m.get("st") == "unconfirmed" else 0
        out.append({"id": m["seq"], "time": m["ts"], "track": t, "out": m.get("out", False), "problem": problem,
                    "author": m.get("name", ""), "text": m.get("text", "")})
    return out


def track_label(t):
    return ("" if t["kind"] == "channel" else ("DM" if t["kind"] == "dm" else "Room") + DOT) + esc(t["name"])


def eink_link(tracks, track, dir=None, key=None, auto=True, amp="&amp;"):
    parts = []
    if track >= 0:
        parts.append("c=" + tracks[track]["id"])
    if dir and key:
        parts.append("%s=%d.%d" % (dir, key[0], key[1]))
    if not auto:
        parts.append("auto=0")
    return "/eink" + ("?" + amp.join(parts) if parts else "")


def find_track(tracks, tid):
    return next((i for i, t in enumerate(tracks) if t["id"] == tid), -1)


def eink_head(title):
    return ('<!DOCTYPE html><html lang="en"><head><meta charset="utf-8">'
            '<meta name="viewport" content="width=device-width,initial-scale=1"><title>%s</title>'
            '<link rel="stylesheet" href="/eink.css">' % title)


def eink_stamp(entries, track, now, tz):
    shown = [e for e in entries if track < 0 or e["track"] == track]
    lt = civil(now, tz)
    return "%d.%d.%d.%d-%d-%d" % (len(shown), max([e["id"] for e in shown] or [0]), sum(e["problem"] for e in shown),
                                  lt.tm_year, lt.tm_mon, lt.tm_mday)


def clock(t, tz):
    lt = civil(t, tz)
    return "%02d:%02d" % (lt.tm_hour, lt.tm_min)


def day_heading(t, now, tz):
    d, today = days_of(t, tz), days_of(now, tz)
    if d == today:
        return "Today"
    if d == today - 1:
        return "Yesterday"
    lt = civil(t, tz)
    out = "%s %d %s" % (WEEKDAYS[(lt.tm_wday + 1) % 7], lt.tm_mday, MONTHS[lt.tm_mon - 1])
    return out + (" %d" % lt.tm_year if lt.tm_year != civil(now, tz).tm_year else "")


def gap_text(secs):
    d, h, m = secs // 86400, secs // 3600 % 24, secs // 60 % 60
    return "%d d %d h" % (d, h) if d else "%d h %d min" % (h, m) if h else "%d min" % m


def eink_form(tracks, entries, track, quoted, draft, error, filtered):
    t = tracks[track]
    limit = MAX_TEXT_LEN - len(dev["name"].encode()) - 2 if t["kind"] == "channel" else MAX_TEXT_LEN
    h = eink_head("Reply" if quoted else "Write")
    h += "</head><body><header><h1>%s%s</h1></header>" % ("Reply in " if quoted else "Write in ", track_label(t))
    if quoted:
        author = "You" if quoted["out"] else quoted["author"]
        h += '<div class="quote"><div class="meta"><time>%s</time></div><p>' % clock(quoted["time"], dev["tz"])
        h += ("<b>%s:</b> " % esc(author) if author else "") + esc(quoted["text"]) + "</p></div>"
    if error:
        h += '<p class="error">Not sent: %s</p>' % esc(error)
    h += ('<form method="post" action="/eink" accept-charset="utf-8"><input type="hidden" name="k" value="%s">'
          '<input type="hidden" name="to" value="%s">' % (esc(dev["token"]), t["id"]))
    if quoted:
        h += '<input type="hidden" name="msg" value="%d">' % quoted["id"]
    if filtered:
        h += '<input type="hidden" name="back" value="1">'
    mention = ""
    if draft is None and quoted and t["kind"] != "dm" and not quoted["out"] and quoted["author"]:
        mention = "@[%s] " % esc(quoted["author"])
    h += ('<label for="text">%s</label><textarea id="text" name="text" rows="4" maxlength="%d" required>%s</textarea>'
          '<p class="hint">Up to %d bytes (letters with accents and emoji take more than one).</p>'
          '<div class="actions"><button type="submit">Send</button><a href="%s">Cancel</a></div></form></body></html>'
          % ("Your reply" if quoted else "Your message", limit, esc(draft) if draft is not None else mention, limit,
             eink_link(tracks, track if filtered else -1)))
    return h


def eink_page(query):
    tracks = eink_tracks()
    entries = eink_entries(tracks)
    now, tz = int(time.time()), dev["tz"]
    q = {k: v[0] for k, v in parse_qs(query, keep_blank_values=True).items()}
    if "reply" in q:
        e = next((e for e in entries if str(e["id"]) == q["reply"] and e["track"] >= 0), None)
        if e:
            return eink_form(tracks, entries, e["track"], e, None, None, q.get("back") == "1")
    if "write" in q and find_track(tracks, q["write"]) >= 0:
        return eink_form(tracks, entries, find_track(tracks, q["write"]), None, None, None, True)
    track = find_track(tracks, q.get("c", ""))
    auto = q.get("auto", "1") != "0"
    cursor = None
    m = re.fullmatch(r"(\d+)\.(\d+)", q.get("before", "") or q.get("after", ""))
    if m:
        cursor = (int(m.group(1)), int(m.group(2)))
    before = cursor if q.get("before") and cursor else None
    after = cursor if not before and q.get("after") and cursor else None
    shown = sorted((e for e in entries if track < 0 or e["track"] == track), key=lambda e: (e["time"], e["id"]))
    key = lambda e: (e["time"], e["id"])
    if before:
        end = len([e for e in shown if key(e) < before])
        frm, to = max(0, end - EINK_PAGE), end
    elif after and len([e for e in shown if key(e) > after]) > EINK_PAGE:
        begin = len([e for e in shown if key(e) <= after])
        frm, to = begin, begin + EINK_PAGE
    else:
        frm, to = max(0, len(shown) - EINK_PAGE), len(shown)
    page = shown[frm:to]
    latest = to == len(shown)
    h = eink_head("Timeline")
    if auto and latest:
        u = "/eink/stamp" + ("?c=" + tracks[track]["id"] if track >= 0 else "")
        h += ('<script>(function(){var s="%s",u="%s";function check(){var x;try{x=new XMLHttpRequest();}catch(e){return;}'
              'x.onreadystatechange=function(){if(x.readyState!==4)return;'
              'if((x.status===200&&x.responseText&&x.responseText!==s)||x.status===401){location.replace("%s");return;}'
              'setTimeout(check,10000);};x.open("GET",u+(u.indexOf("?")<0?"?":"&")+"n="+new Date().getTime(),true);'
              'x.send(null);}setTimeout(check,10000);})();</script><noscript><meta http-equiv="refresh" content="60; url=%s">'
              '</noscript>' % (eink_stamp(entries, track, now, tz), u, eink_link(tracks, track, amp="&"),
                               eink_link(tracks, track)))
    h += ('</head><body><header><h1>Serenity timeline</h1><p class="status">%s%supdated %s</p>'
          '<a class="back" href="/">Full page</a></header>' % (esc(dev["name"]), DOT, clock(now, tz)))

    def pager():
        p = '<nav class="pager">'
        p += ('<a href="%s">◀ Earlier</a>' % eink_link(tracks, track, "before", key(page[0]), auto)
              if page and frm > 0 else "<span>◀ Earlier</span>")
        if page and not latest:
            p += '<a href="%s">Later ▶</a><a href="%s">Latest ▶▶</a>' % (
                eink_link(tracks, track, "after", key(page[-1]), auto), eink_link(tracks, track, auto=auto))
        else:
            p += '<a href="%s">Refresh</a>' % eink_link(tracks, track, auto=auto)
        return p + "</nav>"

    h += pager()
    if track >= 0:
        h += ('<p class="filter-note">Showing only <b>%s</b>%s<a href="%s">show all</a></p>'
              '<a class="write" href="/eink?write=%s">Write a message</a>'
              % (track_label(tracks[track]), DOT, eink_link(tracks, -1, auto=auto), tracks[track]["id"]))
    if not page:
        h += '<p class="empty">No messages yet.</p>'
    else:
        h += "<ol>"
        prev = shown[to] if to < len(shown) else None
        for i, e in enumerate(reversed(page)):
            if i == 0 or prev is None or days_of(prev["time"], tz) != days_of(e["time"], tz):
                h += '<li class="day">%s</li>' % day_heading(e["time"], now, tz)
            if prev and prev["time"] > e["time"] and prev["time"] - e["time"] >= QUIET_GAP:
                h += '<li class="gap">%s with no messages</li>' % gap_text(prev["time"] - e["time"])
            t = tracks[e["track"]] if e["track"] >= 0 else None
            h += '<li class="msg%s"><div class="meta"><time>%s</time>' % (" out" if e["out"] else "", clock(e["time"], tz))
            if t:
                h += '<span class="track %s">%s</span>' % (t["kind"], track_label(t))
            author = "You" if e["out"] else e["author"]
            h += "</div><p>" + ("<b>%s:</b> " % esc(author) if author else "") + esc(e["text"])
            h += {2: '<span class="delivery">Failed</span>', 1: '<span class="delivery">Not confirmed</span>'}.get(
                e["problem"], "")
            h += "</p>"
            if t:
                h += '<a class="reply" href="/eink?reply=%d%s">Reply</a>' % (e["id"], "&amp;back=1" if track >= 0 else "")
            h += "</li>"
            prev = e
        h += "</ol>" + pager()
    if tracks:
        h += '<section class="tracks"><h2>Conversations</h2><ul><li><a href="%s"%s>All</a></li>' % (
            eink_link(tracks, -1, auto=auto), ' class="on"' if track < 0 else "")
        for i, t in enumerate(tracks):
            h += '<li><a href="%s"%s>%s</a></li>' % (eink_link(tracks, i, auto=auto), ' class="on"' if i == track else "",
                                                     track_label(t))
        h += "</ul></section>"
    pos = ("before", before) if before else ("after", after) if after else (None, None)
    h += '<footer>Tap Reply under a message to answer it. Auto-update: <a href="%s">%s</a>.' % (
        eink_link(tracks, track, pos[0], pos[1], not auto),
        "on (the latest page shows new messages as they arrive) · turn off" if auto else "off · turn on")
    tzs = "" if tz == 0 else ("−" if tz < 0 else "+") + str(abs(tz) // 60) + (":%02d" % (abs(tz) % 60) if tz % 60 else "")
    h += " Times are UTC%s; set the time zone in Settings on the full page.</footer></body></html>" % tzs
    return h


def eink_sign_in(error=None):
    return (eink_head("Sign in") + '</head><body><header><h1>Serenity</h1><p class="status">E-reader page</p></header>'
            + ('<p class="error">%s</p>' % esc(error) if error else "")
            + '<form method="post" action="/eink"><input type="hidden" name="a" value="login">'
              '<label for="p">Password</label><input id="p" type="password" name="password">'
              '<div class="actions"><button type="submit">Sign in</button></div></form>'
              '<p class="hint">The same password as the full page. Your browser needs cookies turned on.</p></body></html>')


def eink_post(form):
    """A posted reply: returns (address to go to, None) or (None, the form again)."""
    f = {k: v[0] for k, v in parse_qs(form, keep_blank_values=True).items()}
    tracks = eink_tracks()
    track = find_track(tracks, f.get("to", ""))
    if track < 0:
        return "/eink", None
    filtered = f.get("back") == "1"
    text = f.get("text", "").replace("\r", "").rstrip(" \n")
    t = tracks[track]
    limit = MAX_TEXT_LEN - len(dev["name"].encode()) - 2 if t["kind"] == "channel" else MAX_TEXT_LEN
    why = None
    if not text:
        why = "write something first"
    elif len(text.encode()) > limit:
        why = "text too long for one channel message" if t["kind"] == "channel" else "text too long for one message"
    if why is None:
        if t["kind"] == "channel":
            add(ch=t["ch"], name=dev["name"], text=text, out=True)
        else:
            c = next((c for c in CONTACTS if c["key"] == t["peer"]), None)
            if not c:
                why = "no such contact"
            else:
                add(peer=c["key"], name=c["name"], text=text, out=True, st="pending")
    if why is None:
        return ("/eink?c=" + t["id"] if filtered else "/eink"), None
    entries = eink_entries(tracks)
    msg = f.get("msg", "")
    quoted = next((e for e in entries if str(e["id"]) == msg and e["track"] == track), None)
    return None, eink_form(tracks, entries, track, quoted, text, why, filtered)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def send(self, code, body, ctype="application/json; charset=utf-8"):
        data = body if isinstance(body, bytes) else (body if isinstance(body, str) else json.dumps(body)).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def authed(self):
        return dev["token"] and self.headers.get("X-Auth-Token") == dev["token"]

    def cookie_authed(self):
        m = re.search(r"(?:^|;\s*)farscape=([^;]*)", self.headers.get("Cookie") or "")
        return bool(dev["token"]) and m is not None and m.group(1) == dev["token"]

    def redirect(self, where, cookie=None):
        self.send_response(303)
        self.send_header("Location", where)
        if cookie:
            self.send_header("Set-Cookie", cookie)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def portal_answer(self, path):
        """As WebPanelServer::answerPortalRequest: True when answered. The mock has no setup
        network, so any Host other than its own address (127.0.0.1, localhost) counts as
        another site's while --setup-network is on and the setup network is up."""
        if not dev["setup_network"] or not setup_network_up():
            return False
        host = (self.headers.get("Host") or "").split(":")[0].lower()
        own = self.server.server_address[0]
        if not host or host in (own, "localhost") or host.endswith(".local"):
            return False
        port = self.server.server_address[1]
        if self.client_address[0] in dev["portal_done"]:
            apple = host.endswith("apple.com") or host.endswith("appleiphonecell.com")
            probe = PROBES.get(path) or (PROBES["/hotspot-detect.html"] if apple else None)
            if probe:
                code, ctype, text = probe
                if code == 204:
                    self.send_response(204)
                    self.send_header("Cache-Control", "no-store")
                    self.end_headers()
                else:
                    self.send(code, text.encode(), ctype)
                return True
            where = "http://%s:%d/" % (own, port)
        else:
            where = "http://%s:%d/portal" % (own, port)
        self.send_response(302)
        self.send_header("Location", where)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", "0")
        self.end_headers()
        return True

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def do_GET(self):
        url = urlparse(self.path)
        if url.path == "/" and self.portal_answer(url.path):
            return
        if url.path == "/":
            return self.send(200, (PAGES / "login.html").read_bytes(), "text/html; charset=utf-8")
        if url.path == "/portal":
            return self.send(200, (PAGES / "portal.html").read_bytes(), "text/html; charset=utf-8")
        if url.path == "/app":
            return self.send(200, (PAGES / "app.html").read_bytes(), "text/html; charset=utf-8")
        if url.path == "/mqtt":
            if not dev["mqtt"]["unlocked"]:
                return self.send(404, b"Not found", "text/plain")
            return self.send(200, (PAGES / "mqtt.html").read_bytes(), "text/html; charset=utf-8")
        if url.path == "/favicon.ico":
            return self.send(404, b"", "text/plain")
        if url.path == "/api/farscape":
            return self.api(False, parse_qs(url.query), b"")
        if url.path == "/eink.css":
            return self.send(200, eink_style(), "text/css; charset=utf-8")
        if url.path == "/eink":
            if not self.cookie_authed():
                return self.send(200, eink_sign_in(), "text/html; charset=utf-8")
            with lock:
                return self.send(200, eink_page(url.query), "text/html; charset=utf-8")
        if url.path == "/eink/stamp":
            if not self.cookie_authed():
                return self.send(401, b"Unauthorized", "text/plain")
            with lock:
                tracks = eink_tracks()
                c = parse_qs(url.query).get("c", [""])[0]
                return self.send(200, eink_stamp(eink_entries(tracks), find_track(tracks, c), int(time.time()),
                                                 dev["tz"]), "text/plain; charset=utf-8")
        if self.portal_answer(url.path):
            return
        self.send(404, b"Not found", "text/plain")

    def do_POST(self):
        url = urlparse(self.path)
        body = self.body()
        if url.path == "/portal":
            if dev["setup_network"] and setup_network_up():
                dev["portal_done"].add(self.client_address[0])
            return self.redirect("/portal?done=1")
        if url.path == "/login":
            if body.decode() != dev["password"]:
                return self.send(401, b"Bad password", "text/plain")
            if not dev["token"]:
                dev["token"] = "%032X" % random.getrandbits(128)
            return self.send(200, dev["token"].encode(), "text/plain")
        if url.path == "/eink":
            form = body.decode("utf-8", "replace")
            f = {k: v[0] for k, v in parse_qs(form, keep_blank_values=True).items()}
            if f.get("a") == "login":
                if f.get("password") != dev["password"]:
                    return self.send(200, eink_sign_in("Wrong password"), "text/html; charset=utf-8")
                if not dev["token"]:
                    dev["token"] = "%032X" % random.getrandbits(128)
                return self.redirect("/eink", "farscape=%s; Path=/; HttpOnly; SameSite=Strict" % dev["token"])
            if not self.cookie_authed() or f.get("k") != dev["token"]:
                return self.send(200, eink_sign_in("Sign in again to send."), "text/html; charset=utf-8")
            with lock:
                where, page = eink_post(form)
            return self.redirect(where) if where else self.send(200, page, "text/html; charset=utf-8")
        if url.path == "/mock/app-rename":
            # mock only: a MeshCore app renames the first contact (CMD_ADD_UPDATE_CONTACT), with no sign-in
            with lock:
                CONTACTS[0]["name"] = body.decode() or "Renamed"
                dev["ctr"] += 1
            return self.send(200, {"ok": True})
        if url.path == "/mock/app-channel":
            # mock only: a MeshCore app sets a channel (CMD_SET_CHANNEL), with no sign-in, for checking the page picks it up
            with lock:
                used = {c["i"] for c in dev["channels"]}
                i = next(i for i in range(40) if i not in used)
                dev["channels"].append({"i": i, "name": body.decode() or "#from-app"})
                dev["cfg"] += 1
            return self.send(200, {"ok": True, "i": i})
        if url.path == "/mock/mqtt-unlock":
            # mock only: the T-Deck's hidden Device row (type "skippy" there), ?on=0 or 1, with no sign-in
            on = parse_qs(url.query).get("on", ["1"])[0] == "1"
            with lock:
                dev["mqtt"]["unlocked"] = on
                if not on:
                    dev["mqtt"]["enabled"] = False
            return self.send(200, {"ok": True})
        if not self.authed():
            return self.send(401, b"Unauthorized", "text/plain")
        if url.path == "/api/command":
            return self.send(200, self.cli(body.decode()).encode(), "text/plain")
        if url.path == "/api/farscape":
            return self.api(True, parse_qs(url.query), body)
        if url.path == "/api/firmware-update":
            return self.send(200, b"OK", "text/plain")
        self.send(404, b"Not found", "text/plain")

    def cli(self, cmd):
        with lock:
            if cmd.startswith("set "):
                dev["cfg"] += 1
            if cmd.startswith("set name "):
                dev["name"] = cmd[9:][:31]
                return "OK"
            if cmd.startswith("set wifi.ssid "):
                was_up = setup_network_up()
                dev["ssid"] = cmd[14:]
                dev["connect_at"] = time.time() + 4
                # as on a device: the setup network stays a few minutes for whoever is on it
                dev["linger_until"] = time.time() + 300 if was_up else 0
                return "OK - connecting to " + dev["ssid"]
            if cmd.startswith("set wifi.pwd"):
                return "OK"
            if cmd == "set wifi.clear":
                dev["ssid"] = ""
                return "OK - Wi-Fi forgotten"
            if cmd == "set setup.ap always":
                if len(dev["ap_pwd"]) < 8:
                    return "Err - set setup.ap.pwd first (8 to 63 characters)"
                dev["ap_always"] = True
                dev["setup_allowed"] = True
                return "OK - the device's network stays on"
            if cmd in ("set setup.ap on", "set setup.ap off"):
                dev["setup_allowed"] = cmd.endswith("on")
                dev["ap_always"] = False
                return "OK"
            if cmd.startswith("set setup.ap.pwd"):
                pwd = cmd[17:]
                if not pwd and dev["ap_always"]:
                    return "Err - turn off always first (set setup.ap on)"
                if pwd and not (8 <= len(pwd) <= 63 and all(0x20 <= ord(c) <= 0x7E for c in pwd)):
                    return "Err - use 8 to 63 characters (letters, digits, symbols)"
                dev["ap_pwd"] = pwd
                return "OK"
            if cmd == "get web.tz":
                return "> UTC" + tz_text(dev["tz"])
            if cmd.startswith("set web.tz "):
                m = re.fullmatch(r"([+-]?)(\d+)(?::(\d\d))?", cmd[11:])
                minutes = None
                if m:
                    minutes = (int(m.group(2)) * 60 + int(m.group(3) or 0)) * (-1 if m.group(1) == "-" else 1)
                if minutes is None or int(m.group(3) or 0) % 15 or int(m.group(3) or 0) >= 60 or not -720 <= minutes <= 840:
                    return "Err - use hours from UTC, like +10, -5 or +5:30"
                dev["tz"] = minutes
                return "OK"
            if cmd.startswith("set web.password "):
                pwd = cmd[17:]
                if not 4 <= len(pwd) <= 32:
                    return "Err - use 4 to 32 characters"
                dev["password"] = pwd
                return "OK - sign in again with the new password"
            if cmd == "reboot":
                dev["boot"] = random.randint(1, 2**31)
                dev["history"].clear()
                dev["rev"] = dev["seq"] = 0
                return "OK"
        return "Unknown command"

    def api(self, post, q, body):
        if not self.authed():
            return self.send(401, b"Unauthorized", "text/plain")
        op = q.get("op", [""])[0]
        arg = lambda k, d=None: q.get(k, [d])[0]
        with lock:
            if not post and op == "state":
                connected = wifi_connected()
                return self.send(200, {
                    "boot": dev["boot"], "rev": dev["rev"], "cfg": dev["cfg"], "name": dev["name"], "key": dev["key"],
                    "time": int(time.time()), "version": "v1.19.0-mock",
                    "radio": {"freq": 915.0, "bw": 250.0, "sf": 10, "cr": 5, "tx": 22},
                    "wifi": {"ssid": dev["ssid"], "connected": connected, "ip": "192.168.1.50" if connected else "",
                             "setupNetwork": setup_network_up(),
                             "setupNetworkAllowed": dev["setup_allowed"], "apName": "Serenity-" + dev["key"][:4].upper(),
                             "apAlways": dev["ap_always"], "apPassword": len(dev["ap_pwd"]) >= 8},
                    "tz": dev["tz"],
                    "defaultPassword": dev["password"] == "password", "historySize": HISTORY,
                    "limits": {"direct": MAX_TEXT_LEN, "channel": MAX_TEXT_LEN - len(dev["name"].encode()) - 2},
                    "contacts": len(CONTACTS), "maxContacts": MAX_CONTACTS, "appConnected": dev["app_connected"],
                    "autoAdd": {"manual": dev["manual_add"], "config": dev["autoadd_config"],
                                "hops": dev["autoadd_hops"]},
                    "mqtt": {"unlocked": dev["mqtt"]["unlocked"]},
                    "channels": dev["channels"]})
            if not post and op == "contacts":
                off = int(arg("offset", 0))
                items = CONTACTS[off:off + 4]  # small pages, to exercise paging
                nxt = off + 4 if off + 4 < len(CONTACTS) else None
                return self.send(200, {"total": len(CONTACTS), "items": items, "next": nxt})
            if not post and op == "messages":
                since = int(arg("since", 0))
                items = sorted((({"seq": m["seq"], "rev": m["rev"], "del": True} if m.get("del") else m)
                                for m in dev["history"] if m["rev"] > since), key=lambda m: m["rev"])
                more = len(items) > 25
                items = items[:25]
                cursor = items[-1]["rev"] if items else since
                return self.send(200, {"boot": dev["boot"], "rev": dev["rev"], "cfg": dev["cfg"],
                                       "contacts": len(CONTACTS), "ctr": dev["ctr"], "rd": dev["rd"],
                                       "items": items, "cursor": cursor, "more": more})
            if not post and op == "reads":
                return self.send(200, dict(dev["reads"], rev=dev["rd"]))
            if post and op == "read":
                to, seq = arg("to", ""), int(arg("seq", "0") or 0)
                if not to or seq <= 0:
                    return self.send(400, {"error": "missing conversation or seq"})
                if seq <= dev["seq"]:
                    marks, k = (dev["reads"]["c"], to[1:]) if to[0] == "c" else (dev["reads"]["d"], to[1:17])
                    if marks.get(k, 0) < seq:
                        marks[k] = seq
                        dev["rd"] += 1
                return self.send(200, {"ok": True, "rd": dev["rd"]})
            if post and op == "send":
                to = arg("to", "")
                text = body.decode("utf-8")
                if to.startswith("c"):
                    limit = MAX_TEXT_LEN - len(dev["name"].encode()) - 2
                    if len(body) > limit:
                        return self.send(400, {"error": "text too long for one channel message"})
                    add(ch=int(to[1:]), name=dev["name"], text=text, out=True)
                else:
                    c = next((c for c in CONTACTS if c["key"] == to[1:]), None)
                    if not c:
                        return self.send(404, {"error": "no such contact"})
                    if len(body) > MAX_TEXT_LEN:
                        return self.send(400, {"error": "text too long for one message"})
                    add(peer=c["key"], name=c["name"], text=text, out=True, st="pending")
                return self.send(200, {"ok": True})
            if post and op == "channel-add":
                name = body.decode().split("\n")[0]
                used = {c["i"] for c in dev["channels"]}
                i = next(i for i in range(40) if i not in used)
                dev["channels"].append({"i": i, "name": name})
                dev["cfg"] += 1
                return self.send(200, {"ok": True, "i": i})
            if post and op == "channel-remove":
                i = int(arg("i", -1))
                dev["channels"] = [c for c in dev["channels"] if c["i"] != i]
                dev["cfg"] += 1
                return self.send(200, {"ok": True})
            if post and op == "contact-add":
                key, typ, name = (arg("key") or "").lower(), arg("type", "0"), body.decode("utf-8", "replace")
                if len(key) != 64 or any(ch not in "0123456789abcdef" for ch in key):
                    return self.send(400, {"error": "public key must be 64 hex digits"})
                if typ not in ("1", "2", "3", "4"):
                    return self.send(400, {"error": "type must be 1 to 4"})
                if not 1 <= len(body) <= 31 or any(ord(ch) < 0x20 for ch in name):
                    return self.send(400, {"error": "name must be 1 to 31 bytes of UTF-8"})
                if key == "0" * 64 or key == dev["key"]:
                    return self.send(400, {"error": "that public key can't be added"})
                if any(c["key"] == key for c in CONTACTS):
                    return self.send(409, {"error": "already in your contacts"})
                if len(CONTACTS) >= MAX_CONTACTS:
                    return self.send(409, {"error": "the contact list is full"})
                CONTACTS.append({"key": key, "name": name, "type": int(typ), "heard": 0, "direct": False, "fav": False})
                dev["ctr"] += 1
                return self.send(200, {"ok": True})
            if post and op == "contact-remove":
                key = (arg("key") or "").lower()
                if not any(c["key"] == key for c in CONTACTS):
                    return self.send(404, {"error": "no such contact"})
                CONTACTS[:] = [c for c in CONTACTS if c["key"] != key]
                dev["ctr"] += 1
                return self.send(200, {"ok": True})
            if post and op == "history-clear":
                to = arg("to", "")
                if to.startswith("c") and to[1:].isdigit():
                    match = lambda m: m.get("ch") == int(to[1:])
                elif to.startswith("d") and len(to) == 65:
                    match = lambda m: m.get("peer") == to[1:].lower()
                else:
                    return self.send(400, {"error": "bad conversation"})
                n = 0
                for m in dev["history"]:
                    if not m.get("del") and match(m):
                        for k in [k for k in m if k not in ("seq", "rev", "ts", "out")]:
                            del m[k]
                        m["del"] = True
                        touch(m)
                        n += 1
                return self.send(200, {"ok": True, "cleared": n})
            if post and op == "autoadd":
                try:
                    manual = arg("manual")
                    config = int(arg("config", dev["autoadd_config"]))
                    hops = int(arg("hops", dev["autoadd_hops"]))
                except ValueError:
                    return self.send(400, {"error": "bad settings"})
                if manual is None:
                    return self.send(400, {"error": "missing settings"})
                if not (0 <= config <= 31 and 0 <= hops <= 64):
                    return self.send(400, {"error": "bad settings"})
                dev["manual_add"] = manual == "1"
                dev["autoadd_config"], dev["autoadd_hops"] = config, hops
                dev["cfg"] += 1
                return self.send(200, {"ok": True})
            if post and op == "mqtt-unlock":
                if arg("on") is None:
                    return self.send(400, {"error": "missing on"})
                dev["mqtt"]["unlocked"] = arg("on") == "1"
                if not dev["mqtt"]["unlocked"]:
                    dev["mqtt"]["enabled"] = False
                return self.send(200, {"ok": True})
            if op == "mqtt":
                if not dev["mqtt"]["unlocked"]:
                    return self.send(404, {"error": "not found"})
                if not post:
                    return self.send(200, mqtt_reply())
                m, why = mqtt_apply(body.decode("utf-8", "replace"))
                if why is None and m["enabled"] and not m["host"]:
                    why = "set the broker's host first"
                if why is not None:
                    return self.send(400, {"error": why})
                dev["mqtt"] = m
                return self.send(200, {"ok": True})
            if post and op in ("advert", "clock"):
                return self.send(200, {"ok": True})
        self.send(404, b"Unknown op", "text/plain")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--quiet", action="store_true", help="no made-up traffic")
    ap.add_argument("--seed", type=int, help="repeatable made-up data (for screenshots)")
    ap.add_argument("--app-connected", action="store_true", help="report a MeshCore app as connected")
    ap.add_argument("--mqtt", action="store_true",
                    help="start with the hidden MQTT bridge page (/mqtt) on, as after typing skippy on a T-Deck")
    ap.add_argument("--setup-network", action="store_true",
                    help="start with no Wi-Fi saved, on the setup network, with its captive portal")
    args = ap.parse_args()
    dev["app_connected"] = args.app_connected
    dev["mqtt"]["unlocked"] = args.mqtt
    if args.setup_network:
        dev["setup_network"] = True
        dev["ssid"] = ""
    if args.seed is not None:
        random.seed(args.seed)
        for c in CONTACTS:
            c["heard"] = int(time.time()) - random.randint(60, 90000)
    with lock:
        for i in range(12):
            add(ch=0, name=random.choice(["Alice", "Bob 🚲", "Carol"]), text=random.choice(CHATTER),
                ts=int(time.time()) - 3600 * (12 - i))
        add(peer=CONTACTS[0]["key"], name="Alice", text="hi from Alice", ts=int(time.time()) - 600)
    if not args.quiet:
        threading.Thread(target=chatter, daemon=True).start()
    print(f"Serenity companion mock on http://127.0.0.1:{args.port}/ (password: password)")
    ThreadingHTTPServer(("127.0.0.1", args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
