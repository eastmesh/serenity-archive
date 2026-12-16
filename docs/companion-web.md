# Serenity Web Companion

The `*_companion_radio_web` builds are MeshCore companion radios with a chat page built in. The radio joins your Wi-Fi, or opens its own setup network when it can't, and any browser on that network can open it to read and send messages. No app or computer needs to stay connected.

It runs on ESP32 boards: ESP32, ESP32-S3, ESP32-C3 and ESP32-C6. nRF52 and RP2040 boards have no Wi-Fi, so they can't run it. See [Supported boards](#supported-boards) for the build to use.

The device keeps its message history in flash, so it's still there after a restart (as much as fits: all of it on most boards, fewer messages where the flash is small). Each browser also keeps its own copy of the last 1,500 messages it has seen.

![The chat page in dark mode: recent chats, channels and the radio's companions on the left, a channel's messages and the composer on the right](./_assets/companion_web_chat_dark.png)

*Screenshots on this page come from the page's test server, with made-up names and messages.*

## Get the firmware

There are no prebuilt releases yet. Build and flash it over USB with [uv](https://docs.astral.sh/uv/getting-started/installation/), from the repository folder:

```bash
uv sync
uv run pio run -e heltec_v4_companion_radio_web -t upload
```

Use your board's build from [Supported boards](#supported-boards) in place of `heltec_v4_companion_radio_web`, and add `--upload-port <port>` if more than one serial device is connected. The first build downloads the ESP32 toolchain, which takes a few minutes. See [Build and Flash](./local-builds.md) for more.

Once the device runs this firmware, install later builds from **Settings → Firmware** with `.pio/build/<build>/firmware.bin`.

## Supported boards

None of these builds has been tested on hardware yet. They all compile, except the three marked: those need an e-ink display library that couldn't be downloaded when the list was made. Boards with PSRAM keep 2,000 messages on the device and boards without keep 160. Boards marked *no screen* have no display support in this firmware.

| Board | Build | Chip | History on the device | Notes |
| --- | --- | --- | --- | --- |
| DakeFPV 2.4G Nano Pro (ExpressLRS receiver) | `DakeFPV_2_4G_Nano_Pro_companion_radio_web` | ESP32-C3 | 160 | no screen; 2.4 GHz |
| DFRobot LoRaWAN ESP32-S3 | `DFRobot_LoRaWAN_ESP32S3_companion_radio_web` | ESP32-S3 | 160 |  |
| Ebyte EoRa-S3 | `Ebyte_EoRa-S3_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Generic ESP32 + E22 module | `Generic_E22_sx1262_companion_radio_web`<br>`Generic_E22_sx1268_companion_radio_web` | ESP32 | 160 | no screen |
| Heltec CT62 | `Heltec_ct62_companion_radio_web` | ESP32-C3 | 160 |  |
| Heltec RC32 | `heltec_rc32_companion_radio_web`<br>`heltec_rc32_without_display_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Heltec V2 | `Heltec_v2_companion_radio_web` | ESP32 | 160 |  |
| Heltec V3 | `Heltec_v3_companion_radio_web` | ESP32-S3 | 160 |  |
| Heltec V4 (OLED or TFT) | `heltec_v4_companion_radio_web`<br>`heltec_v4_tft_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Heltec V4 R8 (OLED or TFT) | `heltec_v4_r8_companion_radio_web`<br>`heltec_v4_r8_tft_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Heltec Vision Master E213 | `Heltec_E213_companion_radio_web` | ESP32-S3 | 2,000 | build not checked yet |
| Heltec Vision Master E290 | `Heltec_E290_companion_radio_web` | ESP32-S3 | 2,000 | build not checked yet |
| Heltec Vision Master T190 | `Heltec_T190_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Heltec Wireless Paper | `Heltec_Wireless_Paper_companion_radio_web` | ESP32-S3 | 160 | build not checked yet |
| Heltec Wireless Stick Lite V3 | `Heltec_WSL3_companion_radio_web` | ESP32-S3 | 160 |  |
| Heltec Wireless Tracker | `Heltec_Wireless_Tracker_companion_radio_web` | ESP32-S3 | 160 |  |
| Heltec Wireless Tracker V2 | `heltec_tracker_v2_companion_radio_web` | ESP32-S3 | 160 |  |
| LilyGo T-Beam (SX1262 or SX1276) | `Tbeam_SX1262_companion_radio_web`<br>`Tbeam_SX1276_companion_radio_web` | ESP32 | 2,000 |  |
| LilyGo T-Beam 1W | `LilyGo_TBeam_1W_companion_radio_web` | ESP32-S3 | 2,000 |  |
| LilyGo T-Beam Supreme | `T_Beam_S3_Supreme_SX1262_companion_radio_web` | ESP32-S3 | 2,000 |  |
| LilyGo T-Deck and T-Deck Plus (SX1262) | `LilyGo_TDeck_companion_radio_web` | ESP32-S3 | 2,000 | with [chat on the device](#chat-on-the-t-deck) |
| LilyGo T-ETH Elite | `LilyGo_TETH_Elite_sx1262_companion_radio_web` | ESP32-S3 | 2,000 |  |
| LilyGo T-LoRa C6 | `LilyGo_Tlora_C6_companion_radio_web` | ESP32-C6 | 160 |  |
| LilyGo T-LoRa V2.1-1.6 | `LilyGo_TLora_V2_1_1_6_companion_radio_web` | ESP32 | 160 |  |
| LilyGo T3-S3 (SX1262 or SX1276) | `LilyGo_T3S3_sx1262_companion_radio_web`<br>`LilyGo_T3S3_sx1276_companion_radio_web` | ESP32-S3 | 2,000 |  |
| M5Stack Unit C6L | `M5Stack_Unit_C6L_companion_radio_web` | ESP32-C6 | 160 |  |
| Meshadventurer (SX1262 or SX1268) | `Meshadventurer_sx1262_companion_radio_web`<br>`Meshadventurer_sx1268_companion_radio_web` | ESP32 | 160 |  |
| Meshimi | `Meshimi_companion_radio_web` | ESP32-C6 | 160 |  |
| Meshnology W12 | `meshnology_w12_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Nibble Screen Connect | `nibble_screen_connect_companion_radio_web` | ESP32-S3 | 160 |  |
| Nibble Zero Connect | `nibble_zero_connect_companion_radio_web` | ESP32-S3 | 160 |  |
| RAK3112 | `RAK_3112_companion_radio_web` | ESP32-S3 | 160 |  |
| Station G2 | `Station_G2_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Station G3 (ESP32) | `Station_G3_ESP32_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Tenstar ESP32-C3 (SX1262 or SX1268) | `Tenstar_C3_sx1262_companion_radio_web`<br>`Tenstar_C3_sx1268_companion_radio_web` | ESP32-C3 | 160 | no screen |
| ThinkNode M2 | `ThinkNode_M2_companion_radio_web` | ESP32-S3 | 160 |  |
| ThinkNode M5 | `ThinkNode_M5_companion_radio_web` | ESP32-S3 | 160 |  |
| ThinkNode M7 | `ThinkNode_M7_companion_radio_web` | ESP32-S3 | 2,000 |  |
| ThinkNode M9 | `ThinkNode_M9_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Unified ESP32-C3 LR1121 (ExpressLRS receiver) | `unified_esp32c3_lr1121_rx_companion_radio_web` | ESP32-C3 | 160 | no screen; 2.4 GHz |
| Waveshare ESP32-S3 LR1121 | `Waveshare_S3_LR1121_companion_radio_web` | ESP32-S3 | 2,000 |  |
| WHY2025 badge | `WHY2025_badge_companion_radio_web` | ESP32-C6 | 160 |  |
| Xiao ESP32-C3 | `Xiao_C3_companion_radio_web` | ESP32-C3 | 160 |  |
| Xiao ESP32-C6 | `Xiao_C6_companion_radio_web` | ESP32-C6 | 160 |  |
| Xiao ESP32-S3 | `Xiao_S3_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Xiao ESP32-S3 + LoRa2021F33 (2.4 GHz) | `Xiao_S3_LoRa2021F33-2G4_companion_radio_web` | ESP32-S3 | 2,000 |  |
| Xiao ESP32-S3 + Wio-SX1262 | `Xiao_S3_WIO_companion_radio_web` | ESP32-S3 | 2,000 |  |

## First setup

1. Flash the build and power the radio.
2. With no Wi-Fi saved, it opens an open network called **Serenity-XXXX** (`XXXX` is the start of its public key). Join it.
3. Most phones, tablets and laptops then show a sign-in window with the radio's landing page (see [The setup network's sign-in page](#the-setup-networks-sign-in-page)). Tap **Sign in and set up Wi-Fi**. If nothing pops up, open `http://192.168.4.1/`.
4. Sign in with the password **password**.
5. In **Settings → Wi-Fi**, enter your network name and password and press **Save and connect**. The page waits for the device to join, then shows its address on your network, such as `http://192.168.1.50/`, with a bar at the top to copy it. The setup network stays up a few minutes for anyone still on it, then closes.
6. Join your network again and open that address. You can also find it from your router, or open `http://meshcore_<name>.local/` where your system supports `.local` names. `<name>` is the device name with anything other than letters, digits, `-` and `_` removed.
7. Change the web password in **Settings → Web password**. The page reminds you until you do.

If the saved Wi-Fi can't be reached for a minute, the setup network opens again so you can fix it. Turn that off with **Open a setup network when Wi-Fi can't connect** in Settings, or `set setup.ap off` from the CLI.

### The setup network's sign-in page

While the open setup network is up, the device answers every name lookup on it with its own address, so a phone's "is there internet?" check reaches the radio, and the phone shows its sign-in window ("Sign in to network" on Android) with the landing page. Any web address typed on the setup network also leads there.

- The landing page links to the sign-in for Wi-Fi setup, and gives the address to open for chatting, with a **Copy** button.
- The sign-in window is a cut-down browser: an iPhone or iPad forgets your sign-in when it closes, and it may close when you switch apps. Setting up Wi-Fi works there; for chatting, open `http://192.168.4.1/` in Safari, Chrome or another browser. In Safari, **Share → Add to Home Screen** makes it one tap next time.
- **Done** tells the device that this phone is finished: from then on, its check is told the network works, so it stays on the setup network without asking again. The device remembers that by the phone's address until the setup network closes.
- The network kept on with a password (below) doesn't do this, so phones aren't asked every time they join it.

### Keeping the device's own network on

The device can keep its **Serenity-XXXX** network up all the time, alongside your Wi-Fi, so a phone, e-reader or games console can reach the radio wherever it is, with or without your Wi-Fi. In **Settings → Wi-Fi → The device's own network**, tick **Keep it on, even when Wi-Fi works**, choose a password (8 to 63 characters) and press **Save**. From the CLI: `set setup.ap.pwd <password>`, then `set setup.ap always`.

- While it's kept on, the network needs that password. It uses WPA/WPA2, so devices that only know WPA (a PSP, for example) can join as well as current ones. When it isn't kept on, the setup network stays open as before.
- On it, the device is at `http://192.168.4.1/`. Devices on it can reach the radio but not your Wi-Fi or the internet.
- The radio has one Wi-Fi radio, so its network uses your Wi-Fi's channel. If your router changes channel, devices on the radio's network drop off for a moment.
- While someone is on the radio's network and your Wi-Fi isn't connected, the device tries your Wi-Fi every five minutes rather than constantly, since each try can drop them.
- Turn it off by unticking the box, or `set setup.ap on`. If you've forgotten its password, `get setup.ap` and `set setup.ap on` work from the serial rescue console.

## Using it

- **Chats** has a side panel, as in Farscape's Chat, with four sections: **Recent chats** (the ten newest conversations, with their last message, time and unread count), **Channels**, **DMs** (every companion the radio knows) and **Rooms** (room servers). Each companion and room shows its route, when it was last heard and a dot that is green when it was heard in the last hour and yellow within a day. Pick any of them to read it and write in the box at the bottom, so you can start a chat with a contact you haven't messaged yet. Enter sends; Shift+Enter starts a new line. Repeaters and sensors can't be chatted with, so they're only on the Contacts tab.
- The search box filters every section. Tap a section's heading to fold it; the page remembers which are folded. **✓✓** marks every chat as read. New contacts the radio hears appear within about half a minute.
- The box shows how many bytes are left in the message. Longer messages are split between words and the parts are sent five seconds apart.
- Tap a message for **Reply** (starts your message with `@[name]`), **Copy**, and **Send again** for a direct message that failed or wasn't confirmed.
- **＋** (new chat) adds a contact or a channel:
    - **Add a contact** takes a 64-character public key (spaces and colons are ignored), a `meshcore://contact/add` link, a contact card (`meshcore://` and the hex of a signed advert, as the MeshCore app's Share contact gives) or a share code written as `<public key:type:name>` (type 1 companion, 2 repeater, 3 room server, 4 sensor), as in Farscape. For a bare key, give the name and type. The contact is saved on the radio, with no route until it's heard (messages go by flood until then). A companion or room server opens as a chat; a repeater or sensor is shown on the Contacts tab.
    - **Add a channel** takes `#name` for a hashtag channel, or a name and the 32-digit hex secret for a private one.
- Press and hold a chat, channel or contact in the list (or right-click it), or use **⋯** in a chat's header, for its menu:
    - **Delete message history** removes the conversation's messages from the device and from every browser showing the page, after asking.
    - **Remove contact** (or channel, room server, repeater or sensor) removes it from the radio. Its messages stay until you delete them.
- **Timeline** shows every channel and conversation as a row, with each message placed at the time it was sent, as in Farscape's timeline. Drag sideways (or scroll sideways on a trackpad) to move through time, and set how much time is shown with **Span**, from 1 minute to 24 hours; pinch on a trackpad or Ctrl+scroll zooms too. **Latest** keeps the newest messages in view. Tap a message to see all of it with its time, and tap a row's name (or an empty part of the row) to choose where the box at the bottom sends. Farscape's playback, track colours, hiding, reordering, groups and row heights are left out.
- **Contacts** lists everything the radio knows, including repeaters and sensors. **Message** opens a direct conversation with a companion or room server, and **⋯** (or holding the row) opens the same menu as in Chats. Room servers need a sign-in from a MeshCore app before they send posts.
- **Settings** has the device name, adverts, Wi-Fi (and keeping the device's own network on), the e-reader page's time zone, contacts, the web password, firmware updates (use `firmware.bin`, not the merged file) and restart.
- **Settings → Contacts** shows how many contacts the radio holds and sets which nodes it saves when it hears them advertise (MeshCore's auto-add settings, the same ones the MeshCore app sets):
    - **Only save the kinds of node ticked below**: off, the radio saves every node it hears. On, it saves only the ticked kinds: companions, repeaters, room servers and sensors.
    - **Save nodes heard**: at any distance, only directly, or up to a number of hops away.
    - **When the list is full, replace the oldest contact that isn't a favourite**: off, new nodes aren't saved once the list is full.

    Contacts you add with **＋** are saved whatever these say, as long as there's room.

## E-reader page

`http://<device>/eink` is a plain black-and-white page for e-readers and old browsers (a Kindle, a PSP), working the same as Farscape's Kindle view. Browsers too old for the full page are sent there from the sign-in page, and the sign-in page links to it.

- It signs in with the web password and remembers it with a cookie, so the browser needs cookies on. It shares the full page's session.
- The newest messages come first, eight to a page, with large **Earlier**, **Later** and **Latest** buttons, day headings and markers for quiet gaps. Conversation types are shown by border: solid for a channel, dashed for a DM, double for a room. **Not confirmed** and **Failed** show under your direct messages.
- Tap a conversation at the bottom to show only that one; it then has **Write a message**.
- Each message has **Reply**, which opens a plain form quoting it. In a channel or room the reply starts with `@[name]`. If it can't be sent (too long, or the radio is busy) the form comes back with the reason and your text.
- The latest page checks for new messages every 10 seconds and redraws only when something changed, so e-ink doesn't flash in between. Older pages never move while you read them. Turn this off from the footer; browsers without JavaScript refresh the latest page once a minute instead.
- Times are in 24-hour format, in the time zone set in **Settings → E-reader page** (or `set web.tz`). It's a fixed offset, so change it when the clocks change.

![The e-reader page: black-and-white messages, newest first, with Earlier and Refresh buttons, conversation borders and a Reply button under each](./_assets/companion_web_eink.png)

![Timeline: a row per conversation against a 12-hour ruler, with an opened message showing its time](./_assets/companion_web_timeline.png)

![Contacts, with each contact's type, route and when it was last heard](./_assets/companion_web_contacts.png)

![Settings: Wi-Fi with the device's own network kept on, and the e-reader page's time zone](./_assets/companion_web_settings.png)

Direct messages are marked **Not confirmed** when no acknowledgement arrives and **Failed** when they couldn't be sent. A missing acknowledgement doesn't prove the message wasn't received.

The device's clock is set from network time while it's on your Wi-Fi. On the setup network, the page gives it your browser's time instead.

## Chat on the T-Deck

Use `LilyGo_TDeck_companion_radio_web` for both the original T-Deck and T-Deck Plus with an SX1262. Choose a radio preset that matches your module (433, 868 or 915 MHz), antenna and local network before transmitting. Boards without a radio cannot run this mesh build. T-Deck V2 and Pro use different hardware.

The original works without GPS or with a Grove UART NMEA receiver. The Plus uses that UART for its built-in GPS, so leave Grove free. At startup the firmware checks for GPS data and tries 38,400, 9,600 and 115,200 baud when data arrives. See [LilyGO’s hardware guide](https://github.com/Xinyuan-LilyGO/LilyGoLib/blob/master/docs/hardware/lilygo-t-deck.md).

If the screen shows **SX1262 startup failed**, the radio failed both startup attempts. Connect USB, open the serial monitor at 115200 baud and reset the board. Include the number after `ERROR: radio init failed:` and the board model and band when reporting the problem.

The T-Deck build lets you chat on the T-Deck itself, with its touch screen, keyboard and trackball, without a phone or browser. It uses the same message history, contacts and channels as the web page, which works alongside it: a message sent from either shows up on both.

The screen has four tabs along the top, **Timeline**, **Chats**, **Contacts** and **Device**, with the clock, battery and Wi-Fi state on the right. It starts on the Timeline.

- **Timeline** works as on the web page: every channel and conversation is a row, with each message placed at the time it was sent, the time along the top and a line at now. Channels come first in slot order, then direct conversations and rooms, newest first. The selected row is the one you write to.
    - Roll the trackball up or down to choose a row, and left or right to slide back or forward through time. A slow roll moves one row or a little time at a time and a quicker one goes further, but rows from a quick roll are handed out a row or two a frame rather than all at once, and sliding through time has a top speed, so a hard roll doesn't jump; a quick sideways flick glides on for a moment. Each roll keeps to the direction it started in, so a slightly crooked roll up doesn't also slide sideways. Moving forward back to the newest messages follows them again: the top left shows **live** while it does, and a **now** button when it doesn't; tap it (or **Now** at the bottom) to go back to now. While it's live, a small roll back doesn't leave now, so the view stays put until you mean to look back.
    - Press **+** or **-** (typed with Alt or Sym, as the keys show) to show less or more time, from 1 minute to 24 hours, or use the menu below. It starts at an hour. While you're typing a message, **+** and **-** go into the message instead.
    - Type to write to the selected row, and press Enter (or the trackball) to send. The box at the bottom shows who it goes to and how many bytes are left.
    - With nothing typed, the trackball (or Enter) opens a menu: open the selected conversation to read its messages in full, read its messages in big bubbles, write in a big bubble, zoom in or out, go back to the newest, or go to another tab.
    - **Big bubble**, as in Farscape: tap a message (or choose **Read in big bubbles**) to show it on its own in the largest type that fits, with where it is in its conversation (**3 of 12**). Roll the trackball, swipe it sideways or use **<** and **>** to step through the conversation's messages. **Reply**, the trackball, Enter or simply typing turns it into a big reply bubble: a large text box in the colours of a message you send, starting with `@[name]` in a channel or room. Enter or **Send** sends it; **Back**, Backspace on an empty box or tapping outside it goes back with the draft kept. **Write in a big bubble** in the menu writes to the selected row the same way.
    - Messages that would overlap stack below each other, up to four deep. A dot by a name means it has unread messages.
    - **By touch:** tap a row to choose it, and tap the name of the chosen row to open its conversation. Tap a message to open it in the big bubble. Drag sideways to move through time, up or down to scroll the rows, and pinch to zoom. The buttons at the bottom zoom out (**-**) and in (**+**), go back to the newest (**Now**) and open the menu; while you're typing, a **Send** button takes their place.
- **Quick settings:** hold the trackball down for half a second on any screen, or tap the clock and battery at the top right, for screen brightness, the keyboard light, turning the screen off and the rest of Settings. Roll to choose, roll sideways (or tap **-** and **+**) to change, and hold the trackball again, press Backspace or tap outside to close. A short click acts when the trackball is let go.
- Elsewhere, tap a tab to go to it and tap anything in a list to open it, or roll the trackball left or right to change tab (one tab a roll) (left from Chats goes back to the Timeline), up or down to move through a list, and press it (or Enter) to open what's selected.
- **Chats** lists every channel and each direct conversation or room server in the history, newest first, with the last message and an unread count. The Chats tab shows the total unread.
- **Contacts** lists every contact the radio holds, as the page and the apps do: favourites (marked **\***) first, then the most recently heard, each with its type, route and when it was last heard. Opening a companion or room server starts a direct conversation; repeaters and sensors can't be messaged.
- In either list, typing searches by name; Backspace removes letters from the search. Drag the list to scroll it.
- In a conversation, type and press Enter (or the trackball) to send. The number by the message box is how many bytes are left. Roll up to read earlier messages and right to jump back to the newest; roll left, or press Backspace with the box empty, to go back. Drag the messages to scroll, tap **Send** to send and the arrow at the top left to go back. Your direct messages show **sending**, **delivered**, **not confirmed** or **failed**.
- **Device** shows the device name, the web page's address (or the setup network to join), Wi-Fi, radio settings, battery and counts. From there you can send an advert to nearby nodes or across the mesh, set up Wi-Fi (network name, then password; an empty name forgets the network), run any [CLI](#cli) command, such as `get wifi.status` or `reboot`, and open **Settings**.
- **Settings** (tap a setting, or roll to it and click, to change it; rolling sideways steps a value up or down; Backspace goes back; it's kept on the device). The list scrolls:
    - **Radio preset**: the MeshCore community's suggested radio settings, as the MeshCore apps list them (frequency, spreading factor, bandwidth and coding rate, and the path hash size where the preset sets one). The one in use is marked. Choose one and click or tap it again to set the radio; it changes straight away. Settings made another way show as **Custom**.
    - **Text size**: Normal, Large or Extra large. The Timeline's rows and messages, the Chats and Contacts lists and conversations grow; the tabs, buttons and Device screen keep their size.
    - **Brightness**: the screen's backlight, in eight steps.
    - **Keyboard light**: off, low, medium or high. It goes off with the screen and comes back with it. It needs keyboard firmware that takes the command, as LilyGo's has since 2023; Alt+B on the keyboard also turns it on and off.
    - **Screen turns off after**: 30 seconds to 10 minutes, or never (a minute to start with).
    - **Wake for new messages** and **New message pop-ups**: whether a new message lights the screen, and whether it shows at the bottom.
    - **Clock**: 24-hour or 12-hour times, everywhere on the screen.
    - **Time zone**: hours from UTC. Click to type it (like `+10`, `-5` or `+5:30`), or roll sideways to step half an hour. The web page and the e-reader page use the same setting (`set web.tz`).
    - **Date and time**: set the clock by typing the local date and time (like `2026-12-14 09:30`), for when there's no Wi-Fi. With Wi-Fi the clock comes from the network, and a MeshCore app or the web page also sets it when they connect.
    - **Trackball speed**: slow, normal or fast.
    - **Touch screen**: off ignores touches (the trackball and keyboard still work). **Calibrate the touch screen** is here too.
    - **Reset settings** (click twice) puts these back, apart from the radio.
- New messages light the screen and show for a few seconds at the bottom (not on the Timeline while it follows the newest messages, where they appear in their row); Settings can turn either off. Tap one to dismiss it. The screen goes dark after a minute without a key or touch (Settings changes how long); any key, touch or trackball move wakes it without acting on it.
- Text is drawn smoothed in DejaVu Serif (rendered into the firmware by `tools/build-tdeck-fonts.py`). The fonts only have plain letters, digits and punctuation. Accented letters are shown without their accents, and emoji and other scripts show as a small box. Typing is limited to what the keyboard gives (Alt and Sym for digits and symbols).
- If taps land in the wrong place (or the screen is the other way round), choose **Device**, **Settings**, then **Calibrate the touch screen** with the trackball, and tap the middle of each of the three crosses. The result is kept on the device. Touch hasn't been tried on hardware yet, so this is the fix if it's off. The bottom of the Device tab says whether the touch screen and keyboard were found.
- There's no sound. After a restart the messages kept from before count as read.

## MeshCore apps

The MeshCore apps can still connect over Wi-Fi on port 5000, as with MeshCore's own Wi-Fi companion firmware. Messages they send and receive also appear in the web page's history. A message is removed from the device's queue once an app collects it, but stays in the web history.

Contacts, channels and settings are stored once on the radio, so the page, the T-Deck's screen and the apps share them, and a change made in one reaches the others:

- A contact added or removed on the page shows up in a connected app straight away.
- A channel added or removed on the page is sent to a connected app the way the radio answers an app asking for that channel, and changes to the name, radio settings (including a T-Deck radio preset) and automatic contact saving are sent the way the radio describes itself when an app connects. MeshCore's companion protocol has no notice made for these, so how an app shows them is up to the app: MeshCore Open shows new channels and settings straight away but keeps listing a removed channel until it reconnects. Reconnecting the app always brings it up to date.
- Channels, settings and contacts changed in an app show on the page within a few seconds, and on the T-Deck's screen within a second.
- What has been read is kept on the radio too, so every browser and the T-Deck's screen show the same unread counts: reading a chat in one clears it in the others within a few seconds. The MeshCore apps keep their own unread counts.

Messages work differently. Each app keeps its own message list, and the companion protocol only hands an app the messages the radio receives, so:

- messages received while an app is connected or collected later reach the app, the page and the T-Deck's screen alike;
- messages sent from an app show on the page and the T-Deck's screen;
- messages sent from the page or the T-Deck's screen don't show in an app, as the protocol has no way to tell an app about a message another client sent. Replies to them do.

## CLI

These work from the CLI in a MeshCore app and from the serial rescue console.

| Command | What it does |
| --- | --- |
| `set wifi.ssid <name>` / `set wifi.pwd <password>` | Join a network (each change reconnects) |
| `set wifi.clear` | Forget the network |
| `get wifi.status` | Connection, address and signal |
| `wifi.reconnect` | Reconnect now |
| `get setup.ap` / `set setup.ap on\|off` | Setup network state, and whether it may open (`on` also stops keeping it on) |
| `set setup.ap always` | Keep the device's network on, with its password (set that first) |
| `set setup.ap.pwd <password>` | The password it uses while kept on: 8 to 63 characters |
| `get web.tz` / `set web.tz <offset>` | The e-reader page's time zone, as hours from UTC: `+10`, `-5`, `+5:30` |
| `get web.status` | Web server state and address |
| `set web.password <password>` | 4 to 32 characters, no spaces |

Wi-Fi settings from an earlier `*_companion_radio_wifi` build are kept.

## Security

- The page uses plain HTTP, not HTTPS. Your Wi-Fi's own encryption (WPA2 or WPA3) protects it from outsiders, but anyone already on the same network can see the web password, the session and messages as they cross it. Use it on a home network you trust, never on public Wi-Fi.
- Anyone on the same network who knows the password can read and send messages and change settings. Change the default password, and don't expose the device to the internet.
- The setup network has no Wi-Fi password, so the Wi-Fi password you enter there can be read by anyone nearby who is watching. It only opens while Wi-Fi isn't working; set Wi-Fi up somewhere private, and change your Wi-Fi password if you think someone was listening.
- Kept on, the device's network has a password because anyone on it could otherwise use the radio: the MeshCore app connection on port 5000 has no password of its own. It allows WPA as well as WPA2 for old devices; WPA is weaker, so use a long password you don't use anywhere else.
- The device dropped HTTPS so the memory a TLS session needs can hold message history instead (see the boards table above).
- Browsers signed in at the same time share one session. It ends after 15 minutes with no page open. Changing the password doesn't sign out browsers that are already signed in.

## Working on the page

The page's source is `src/helpers/web/companion/login.html`, `app.html` and `portal.html` (the setup network's landing page). After editing them, run:

```bash
python3 tools/build-companion-panel.py
```

to regenerate `src/helpers/web/CompanionPanelHtml.h`, and commit both. To try the page without a device, run `python3 tools/companion-panel-mock.py` and open `http://127.0.0.1:8080/` (password `password`). The mock answers the same requests as the firmware, with made-up contacts and traffic. With `--setup-network` it starts with no Wi-Fi saved, as on the setup network: `/portal` is the landing page, and requests sent with another site's `Host` header (a phone's check, such as `curl -H 'Host: captive.apple.com' http://127.0.0.1:8080/hotspot-detect.html`) get the captive portal's answers. After **Save and connect** it takes a few seconds to "join" and keeps the setup network up for five minutes.

The page avoids features missing from Safari 15 (iOS 15), such as `<dialog>`, `color-mix()` and `dvh` units, and falls back where `requestSubmit()` is missing.
