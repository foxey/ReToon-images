# Apps

An app is a small JavaScript program that draws its own card on a page, and
optionally a full screen that opens when the card is tapped. The apps, the
guide to writing one (also for AI assistants) and how to try one before it
is published are in the public catalogue
[ToonSoftwareCollective/ReToon-apps](https://github.com/ToonSoftwareCollective/ReToon-apps).

## Installing

In the web interface, open **Apps**. It has two pages, each with the number of apps on its button:

- **Installed**: the apps on this Toon with their settings. Opening it asks
  the catalogue for updates (again with **Check for updates**); the top line
  and each app say whether a newer version is there, and the app then shows
  **Update to x.y.z** at the top of its card. **Remove** is at the bottom.
- **Available**: what the catalogue has that is not installed, with
  **Install**.

The screen restarts after each of these, because it loads its apps when it
starts. Updating keeps the app's settings; removing deletes them.

**Update apps by themselves** (at the top of Apps, off by default) updates
the installed apps at the moments ReToon looks for an update of itself
(System, **Update by itself**: every hour, every night or every week; with
**Never** apps are not updated by themselves either). When ReToon itself has
an update, that goes first; the apps follow at the next look. Each app that
the catalogue has a newer version of, and that this ReToon can run, is
updated with its settings kept; the screen then restarts and a banner says
which apps were updated.

On a page, an app card gets the cells it has in the page's grid
(`position`, see [screen.md](screen.md#the-grid)); a new one starts as tall as
the app asks for.
An app that has settings per card (from 1.50) shows them in the card's own
editor too, under "For this card only": the same app can then look
different on two cards, for example a clock on a page and on the dimmed home
page. Its other settings stay under Apps, the same for every card.

An app whose `api` is higher than this ReToon supports cannot be installed:
the button says "Needs a newer ReToon".

Nothing about installing is on the Toon's screen itself.

## How it works

The catalogue's CI publishes every app as `<id>-<version>.tar.gz` in its
release `apps`, with `index.json` (for the web page) and `index.txt` (one
line per app: id, version, api, sha256, file name). `toon-apps` on the Toon
does the work:

| Command | What |
|---|---|
| `toon-apps list` | Print the catalogue's `index.json` |
| `toon-apps install <id>` | Fetch the app, check its sha256 and api level, unpack it next to the old version and swap it in |
| `toon-apps remove <id>` | Remove the app and its settings |
| `toon-apps update` | Update every installed app the catalogue has a newer version of (and this ReToon can run); a line per app updated. `toon-autoupdate` runs it when `config/apps-autoupdate` exists |

| Path | What |
|---|---|
| `/mnt/data/toon-os/apps/<id>/` | The installed app: `manifest.json` and its code |
| `/mnt/data/toon-os/config/apps/<id>.json` | Its settings, saved by the web interface |
| `/usr/share/toon/apps-api` | The app interface level of this ReToon |

`TOON_APPS_SRC` points `toon-apps` at another catalogue, for testing.

What an app can use at each level is described in the catalogue's
[guide to writing apps](https://github.com/ToonSoftwareCollective/ReToon-apps/blob/main/docs/writing-apps.md).

ReToon checks an app's level since 1.5.

| Level | Since | Added |
|---|---|---|
| 1 | before 1.1 | cards, screens, settings, `retoon.fetch`, timers |
| 2 | 1.1 | `retoon.watch`, `retoon.state`, icons, circles, lines, flows, `el.set` |
| 3 | 1.15 | `retoon.notify(msg, fn)`: a banner or popup (the JSON of [mqtt.md](mqtt.md#notifications-on-the-screen)), `fn(button)` after a tap on a button, `fn(null)` when closed without one; `retoon.sound(name, volume)` |
| 4 | 1.19 | `retoon.fetch` with `user`, `password`, `auth` (basic/digest) and the answer's `headers`; `el.time`, a time picker |
| 5 | 1.20 | `retoon.publish(topic, payload, { retain })`, `retoon.subscribe(pattern, fn)` with `fn(topic, payload)`, `retoon.unsubscribe(pattern)`: MQTT on the Toon's own broker ([mqtt.md](mqtt.md#the-toons-own-broker)), for the Toon's state (`retoon/boiler`, ...), its commands (`retoon/boiler/set`, ...), and data shared between apps and devices |
| 6 | 1.33 | `el.image({ url, every, user, password, auth, headers, x, y, w, h, align, radius })`: a JPEG (baseline, not progressive) or PNG from a URL, for example a camera snapshot. Fitted into `w` × `h` (standard 320 × 240) without growing; `every` fetches a new one that often (seconds, at least 2) while it is on the screen. A picture is kept per URL and size, so drawing the card again shows it at once. A Home Assistant camera: `url: ha + '/api/camera_proxy/camera.door?width=640'` with `headers: { Authorization: 'Bearer ' + token }`. Keep pictures small (640 pixels wide is plenty): a Toon 1 needs about a second for a large one |
| 7 | 1.36 | `retoon.call("domain.service", data, { response })`: a Home Assistant service over the Toon's own connection, so an app needs no token of its own. Only the services listed in the manifest's `"services"` (`"media_player.join"`, or `"media_player.*"` for the whole domain); the web interface shows that list with the app, in the catalogue too. `data` is the service data with `entity_id` in it; `response: true` for a service that answers (`calendar.get_events`, `weather.get_forecasts`). A Promise of the answer (`null` without one); it rejects with Home Assistant's reason. A call made while the Toon is not connected to Home Assistant (just after a start, or during a short drop) waits for the connection, up to a minute (from 1.37; 1.36 rejects at once), then rejects with the connection's status. A `toon.*` or `mqtt.*` `entity_id` goes to the Toon itself. Also from this level `retoon.watch` calls `fn(id)` when an attribute changes too (a speaker's volume or title, a weather entity's temperature), not only the state |
| 8 | 1.39 | `el.image` with `camera: "camera.door"`: a Home Assistant camera over the Toon's own connection; the Toon has Home Assistant sign a short-lived address for it, so an app needs no token. Only the cameras listed in the manifest's `"cameras"` (`"camera.door"`, or `"camera.*"` for any); the web interface shows that list with the app. Without `stream` it is a snapshot (with `every` as before), sized by Home Assistant to `w` × `h`. `stream: true`: MJPEG, the frames as they come, from a `camera` (Home Assistant's `camera_proxy_stream`) or from a `url` that gives `multipart/x-mixed-replace` (JPEG or PNG frames); `fps` at most that many a second (1–10, default 5). A frame that comes while the one before is still being decoded is skipped, so the picture never runs behind. A stream is open only while its picture is on the screen, and opens again by itself when it ends (Home Assistant ends one every 30 seconds). JPEGs are decoded with libjpeg-turbo (NEON on a Toon 2), progressive ones too from this version, and one much larger than shown at 1/2, 1/4 or 1/8 of its size. Measured with a 640 × 360 stream at 5 frames a second: a Toon 2 shows all 5 (about half its processor, the page included), a Toon 1 about 4 (nearly all of it); a 1280 × 720 stream at 15: a Toon 2 about 8 with `fps: 10`, a Toon 1 about 2. Keep streams small, and put them on a page that is not always shown. Home Assistant gives no pictures of cameras it only has as WebRTC (newer Google Nest cameras): those show its placeholder. Also from this level `every` (and a stream) only fetches while the picture is on the screen, not on a page next to it |
| 9 | 1.40 | The card's own colour: `el.set({ bg: "#1d4e89" })` on the `el` that the `retoon.tile` function gets colours the whole card, its padding and rounded corners too, instead of the standard dark grey; `border`, `borderColor` and `radius` work the same way. On the `el` of `retoon.screen` it colours the app's whole screen. The card goes back to the standard colour when the app draws it again without it, so set it each time (a colour that follows a state, for example). Before this level the same call only coloured the area inside the card's padding. `el.set({ points: [...] })` on a line moves it (with `width`, `color`, `opacity`): a clock's hand or a meter's needle is one line. `el.set` on a circle takes `x`, `y` as its centre and `r` as its radius, as `el.circle` does (before: its top left). Colours may also be the dashboard's names (`red`, `teal`, `white`…). Manifest settings of type `color` (the web interface shows the colour list, with an own colour; the value is a name or `#rrggbb`, empty for the app's own) and `select` (`options`: values, or `{ value, label }`) |
| 10 | 1.50 | Settings per card: the manifest's `"cardSettings"` (the same format as `"settings"`, without `secret`) are set in the card's own editor on the page and kept in the card as `"settings"`, so an app placed on several cards (a clock on a page and on the dimmed home page) can look different on each. The function of `retoon.tile` gets them as `card.settings`: the app's settings with the card's own over them. The function of `retoon.screen` gets the card that was tapped the same way: `fn(el, card)` |
| 11 | 1.59 | `el.image` also shows GIF pictures, from a `url` or a `camera` (Home Assistant's Buienradar camera gives its rain radar as an animated GIF). An animated GIF plays at its own frame times while its picture is on the screen, and is fetched again with `every` as any picture. Its frames are decoded once at the size shown and kept: at most 100 frames and 8 MB of them (a 6-frame radar at 320 × 300 is about 2.3 MB); a longer one stops at that frame. A `stream` shows only a GIF's first frame |
| 12 | 1.66 | `el.arc({ x, y, r, width, start, end, color, opacity, rounded })`: a part of a ring, drawn as one object, such as a meter's band or the filled part of a gauge. `x`, `y` its centre, `r` the middle of the band (default 50), `width` the band (default 8), `start` and `end` in degrees: 0 is to the right and it goes clockwise, so 180 to 360 is the upper half ring (the default) and 0 to 360 a whole ring; `end` at or before `start` shows nothing. `color` (default `accent`), `opacity` 0–1, `rounded` for round ends (default square). `el.set` on an arc changes any of these, the others stay: `el.set({ end: 180 + 180 * fraction })` moves a meter's fill. Much lighter than drawing the same ring from many short lines, which is slow on a Toon 1 |
| 13 | 1.85 | `retoon.theme`: `"day"` or `"night"`, the palette the screen shows now (Screen, Theme: Day, Night, or Automatic as it is at this moment). For an app's own colours that have no theme name, such as a soft background behind an active button or its own colour for gas and power: `const gas = retoon.theme === "day" ? "#b35c00" : "#ff9800"`. When the theme switches, the cards are made again, so `retoon.tile` and `retoon.screen` draw again and read the new value; the theme names (`background`, `card`, `text`, `accent`, `muted`, `ok`, `warn`, `bad`) follow by themselves as before. Also `el.image({ cover: true })`: the picture fills its area (`w` × `h`) and what sticks out is cut off, around the middle, instead of the whole picture fitting inside it with bars; for a camera image that should fill a card |
| 14 | 1.86 | `el.icon(name, { size: 96 })` or `size: 144`: large icons, for a weather symbol or a status on a page of its own (made when an app first uses them; a smaller number gives the nearest of `small`, `mid`, `big`). In the manifest's `settings` and `cardSettings`: `{ "type": "section", "label": "Camera", "collapsed": true }` starts a group under a heading that folds open and shut, and `"showIf": { "kind": "camera" }` (or a list of values, `{ "kind": ["camera", "mosaic"] }`; several keys must all match) shows a setting or a whole section only while another setting has that value; on a card it may name one of the app's own settings too. Hidden settings keep their value. Set `"api": 14` in such a manifest: older versions show a section as an empty field |
| 15 | 1.93 | `el.image({ camera })` also takes Home Assistant `image` entities: list `"image.qr"` or `"image.*"` in the manifest's `"cameras"`. Always a still picture, also with `stream` |
| 16 | 1.95 | `el.qr({ text, w, x, y, align })`: a QR code of a text (a WiFi login `WIFI:T:WPA;S:<name>;P:<password>;;`, a link), dark on white with a quiet zone, `w` the whole square (default 200), up to 1024 bytes |
| 17 | 1.98 | An app's own sounds: `retoon.sound("name")` and the `sound` of `retoon.notify` play `name.wav` from the app's own folder when it has that file (PCM WAV, 8 or 16 bit; 16 kHz is enough), before the user's sounds of the same name. `retoon.model`: `"toon1"` or `"toon2"` (the Toon 1's speaker is much louder than the Toon 2's buzzer, for example). Setting type `"location"`: a map in the web interface with Home Assistant's home location as the default, this device's location, or a place tapped on the map; the value is `{ lat, lon, source }`, or `""` to follow Home Assistant's home location (read it from `zone.home`) |
| 18 | 1.102 | Pictures from the app's own folder, without network: `el.image({ file: "sun.png" })` (JPEG, PNG or GIF), `el.set({ file })` to swap it for another one, and `retoon.preload(files, { w, h })` to decode pictures ahead at the size they will be shown, for an animation made of separate pictures. A preloaded picture that is not shown is kept for a minute |
| 19 | 1.119 | Setting type `"list"` in `settings` and `cardSettings`: `fields` (settings of their own: any type but `list`, `entities` and `section`, with `default` and `showIf`) repeated for every entry the user adds and removes, `max` (standard 50), `addLabel`, `itemLabel` (the key of the field that names an entry in the web interface); the value is a list of objects, `[{ "name": "NOS", "url": "..." }]`. Give it `"default": []`. And `"tile": { "bleed": true }`: an app card that is alone on a page without the navigation bar (or on the dimmed page) and fills it, 12 columns by 8 rows, gets the whole screen from this version on, without the page's margins and rounded corners; with `bleed` the padding inside the card goes too, so a picture reaches the edges. An app's settings may be larger than 16 kB |
