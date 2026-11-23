# UI tour

640x480, no touch, no keyboard. Everything is driven from the gamepad. Screenshots come from the offscreen UI with mock data; the video area shows a stand-in image, not a real camera.

## Layout

| Area | Content |
|---|---|
| Left, large | Video (needs WiFi). Below it, a plot strip (needs WiFi). |
| Right column | Four tiles that never move: **Link** (LQ, RSSI, SNR, TX power), **Robot batt** (V, %, A, mAh), **Robot** (status string), **Drive** (armed or disarmed, deadman, AUX1). The Drive tile is Acid Lime while armed, the one accent on the screen. Its title is the input mode (`Drive` / `Menu`); chips at its top right show turbo and each cycle switch's position (filled when on or selected, outlined when off or held at its failsafe); a momentary switch shows on its last line while held (e.g. `Home · AUX1 high`). |
| Bottom bar | On Slam Violet. Left: only what is missing or overridden (`No daemon`, `Pad missing`, `Override …`). Right: the handheld's battery, its IP address, and network/VPN state with latency. Every field has a fixed width, so nothing moves when a number changes; a longer text shrinks to fit. The network can be WiFi or Ethernet (`Eth`); every network feature works over either. |

Essential telemetry (right column and bottom bar) comes over ELRS and is the same in every mode. Only the video and plot areas depend on the network (WiFi or Ethernet).

![Normal drive screen](screenshots/full.png)

## Video

`video.source` in `/etc/rc/ui.json` picks the video: `webrtc` (native view, the robot's `webrtcsink` stream, no plots), `lichtblick` (WebEngine view with video and plots) or `none`. `auto` (default) is `webrtc` when the UI was built with it, else `lichtblick`.

The WebRTC view needs the gst-plugins-rs `webrtcsrc` plugin, which Ubuntu does not package: build it with `tools/webrtc_spike/build_plugins.sh` and install it in `/opt/kvn_remote_control/gst-rs/lib/gstreamer-1.0` (the path `rc-ui.service` sets). It connects to the robot's signalling server (`robot.host:8443`), retries with a backoff of 1 s to 15 s, and shows `Connecting video…` or `Video restarting` with the reason while it has no picture.

![Live WebRTC video](screenshots/webrtc_video.png)

The picture above is the real UI on Qt 6.4 (Ubuntu noble) showing a `videotestsrc` stream from a fake robot.

## Map

The video area can show a top-down map instead of the video. **FN** cycles the views while driving (Video → Map → Video); in the menu, View, **Show** `‹ ›` does the same. The choice is kept across restarts.

The map is a second Lichtblick page, `map.html`, built next to `index.html` with the layout in `lichtblick/layout_map.json`: one 3D panel, orthographic, north up, following `base_link`'s position, showing `/map`, `/scan`, `/plan`, `/explore/frontiers`, the robot model and a 1 m grid. It works with either video source: with `webrtc` the stream is stopped while the map is shown, and the bridge probe moves to the foxglove bridge (8765). It needs the UI built with WebEngine and `lichtblick.enabled`.

The D-pad, Start, B and FN have no driving role, so the daemon forwards them to the UI while driving (`drive_input`, docs/ipc.md) and they work on the map without stopping the robot:

| Button | While driving, map shown |
|---|---|
| D-pad | pan (an eighth of the view per press), or in zoom mode up / down zoom in / out (×1.23 per press, from ×0.2 to ×8). Held, it repeats |
| Start | switch the D-pad between pan and zoom; a chip at the bottom left shows which |
| B | back to the layout's view, centred on the robot |
| FN | next view |

`drive_keys` in `/etc/rc/ui.json` picks the buttons: `view` (default `fn`), `map_mode` (`start`), `map_reset` (`b`); `""` turns one off. The names are the daemon's (`up` … `start`, `fn`); a button that is a switch in `mapping.toml` (X and Y by default) is never forwarded. FN is `buttons.fn` in `mapping.toml`: `BTN_MODE` (0x13c), as the R36S device tree (`GPIO BTN_FN`) reports it. An `/etc/rc/mapping.toml` installed before this change has no `fn` line and is not overwritten on deploy, so add `fn = "BTN_MODE"` under `[buttons]` there.

The menu has the same controls, with the robot stopped: View, **Pan and zoom the map** (there while the map is shown) hides the menu and the buttons move the map; the menu mode stays on, so the sticks are still held neutral.

| Button | Menu map mode |
|---|---|
| D-pad | pan (an eighth of the view per press) |
| X / Y | zoom in / out (×1.23 per press, from ×0.2 to ×8) |
| A | back to the layout's view, centred on the robot |
| B | back to the menu |
| Select | close the menu; the map keeps its position |

The page has no pointer, so the UI sends the events Lichtblick's 3D panel already handles to its canvas: W/A/S/D key presses (with Alt, screen-space pan) and wheel steps. The page is reloaded on every view switch, robot address change or restart, and then starts again from the layout's view.

| Map | Zoom while driving | Pan and zoom from the menu |
|---|---|---|
| ![Map view](screenshots/map.png) | ![Zoom while driving](screenshots/map_drive.png) | ![Pan and zoom](screenshots/map_control.png) |

The screenshots use `ui/tools/fake_lichtblick_map.html`, a stand-in that reacts to the same events.

`/etc/rc/ui.json`:

| Key | Default | Meaning |
|---|---|---|
| `lichtblick.map_url` | `lichtblick.url` with `/index.html` replaced by `/map.html` | The map page, `{host}` and `{port}` expanded as in `url` |
| `ui.view` | `video` | The view on first start, before a choice is made with FN or the menu |
| `drive_keys` | `{"view": "fn", "map_mode": "start", "map_reset": "b"}` | The buttons above |

`image/noble/build.sh` builds the pinned Lichtblick bundle (once per version, cached in the `rc-lichtblick-cache` volume), bakes `index.html` and `map.html` from the layouts in `lichtblick/` on every build, and `deploy.sh` installs them in `/opt/kvn_remote_control/lichtblick`. So a layout change only needs `image/noble/deploy.sh user@host`. `RC_LICHTBLICK=0` skips the bundle and keeps the one on the device. Provisioning also installs the WebEngine runtime (`qml6-module-qtwebengine`), and `provision.sh --verify` checks both pages.

Both pages share the `file://` origin and one WebEngine profile, and Lichtblick only uses the baked layout while it has none saved. The script that bake_index.py puts in front of the app clears the saved layouts on every load (IndexedDB `lichtblick-layouts`, localStorage `studio.profile-data` and `studio.layout`). Without it, the map page reopens the video layout, so a bundle baked before this change shows the camera image in the map view.

## Look and feel

The UI uses the Slamming Works look. Flat fills, radius 0, 2 px borders, sentence case, no gradients or glow.

| Element | Rule |
|---|---|
| Palette | Night `#0E0B14` and Paper `#F2EFE8`, Slam Violet `#9400D3` for fills, Ultraviolet `#C77DFF` for violet text on dark, Acid Lime `#C6FF3D` once per screen |
| Fonts | Archivo Black for big values and headings, IBM Plex Sans for body, IBM Plex Mono for small labels. Bundled in `ui/resources/fonts` (SIL OFL, licenses alongside), so nothing is installed on the handheld. `ui.font_family` overrides the body face |
| Logo | The mark sits on its violet tile in the menu header, at 32 px with its clear space. It is the one tilted element |
| Status colors | Green (ok), amber (warn) and red (critical) are safety signals, not brand colors, so they stay outside the palette |
| Not applied | The landing animation and hard offset shadow: the UI has no pointer, so nothing is pressed |

All text pairs were chosen for WCAG AA contrast: Paper on Night and on Violet, Ultraviolet on Night, Night on Lime. Text on the Violet status bar is always Paper.

## Navigation

```mermaid
stateDiagram-v2
    [*] --> Drive
    Drive --> Menu: Select
    Menu --> Drive: Select or B at root
    Menu --> Page: A on folder
    Page --> Menu: B
    Drive --> ElrsLost: no link stats
    ElrsLost --> Drive: link back
```

| Button | Drive | Menu |
|---|---|---|
| Select | open menu | close menu |
| L1 + R1 (hold 1 s) | arm | n/a |
| R1 | deadman (AUX1 high when armed) | n/a |
| R2 | turbo | n/a |
| L2 | robot mode: Teleop → Assisted → Auto (armed only; Teleop while disarmed) | n/a |
| X (hold) | return home (AUX3; robot mode Assisted or Auto) | n/a |
| X + Y (hold 1.5 s) | set the home pose (AUX3 + AUX4) | n/a |
| D-pad up/down | map: pan, or zoom | move |
| D-pad left/right | map: pan | change a value |
| A | n/a | open folder, apply value, run action |
| B | map: reset | revert value, go back, close at root |
| Start | map: D-pad pan / zoom | n/a |
| FN | next view (video, map) | n/a |

While the menu is open the sticks are forced neutral and the robot is not driven. The map's pan and zoom mode uses the menu buttons differently; see [Map](#map). L2, X and Y are switches defined in `mapping.toml` (`[[switches]]`, design §5.1); the buttons, labels and failsafe positions are configured there.

## Menu

Sections, top to bottom: **View** (video or map, and the map's pan and zoom mode), **ELRS module** (the TX module's own parameters: packet rate, telemetry ratio, power, bind), **Input** (stick calibration), **System** (network/VPN with the active interface, every connected interface's IP address, WiFi mode, robot bridge, theme, versions). Values with `‹ ›` are editable; a change is sent to the module, or the WiFi switched, only when you press A.

| ELRS parameters | System |
|---|---|
| ![Menu](screenshots/menu.png) | ![System section](screenshots/menu_system.png) |

## Network

The UI treats WiFi and Ethernet (for example a USB Ethernet adapter) the same way: video, plots, the bridge probe and the VPN indicator work over whichever is connected. `net.interfaces` in `/etc/rc/ui.json` chooses which interfaces count:

| Value | Meaning |
|---|---|
| `"auto"` (default) | Every physical interface. Loopback, ZeroTier, Docker, bridges and tunnels are skipped. The primary one carries the default route, or else is the first wired one. |
| `["eth0", "wlan0"]` | Only these interfaces, in this priority order |
| `"off"` | No detection: the indicator shows `Net` |

The status bar always shows the primary interface's IPv4 address (`no IP` when nothing is connected), and the menu's System section lists every connected interface with its addresses. The older `net.wifi_interface` key is ignored, except that `""` still means `"off"`. An existing `/etc/rc/ui.json` that still has `"wlan0"` there therefore also works over Ethernet.

## WiFi access point

Where there is no WiFi network to join, the handheld can be the access point and the robot joins it. In the menu, System, **WiFi mode**: `‹ ›` picks `Client` or `Access point`, A switches, B reverts. Video drops for a few seconds while the dongle changes mode; driving is not affected (ELRS).

| Mode | What happens | Robot address |
|---|---|---|
| Client (default) | NetworkManager joins a known network, as before | `robot.host` (ZeroTier) |
| Access point | The `rc-ap` profile is up: SSID `kvn-rc`, WPA2, 5 GHz channel 36, the handheld is 10.42.0.1 and hands out addresses by DHCP. The menu shows the SSID; the status bar shows `AP` | `wifi.ap_robot_host` (10.42.0.10) |

The choice is kept across restarts: with `Access point` chosen, the UI brings the AP up after boot and again whenever it drops (for example when the dongle is replugged), at most every `wifi.retry_ms`. A failure shows in the menu as `WiFi error` with NetworkManager's reason. `Client` only takes the AP down; NetworkManager then rejoins whatever known network it finds.

`/etc/rc/ui.json`, section `wifi`:

| Key | Default | Meaning |
|---|---|---|
| `nmcli` | `nmcli` | The NetworkManager CLI. `tools/fake_nmcli.sh` stands in for it on a desktop |
| `ap_connection` | `rc-ap` | The AP profile (created by `provision.sh`). `""` hides the setting |
| `ap_robot_host` | `10.42.0.10` | The robot's address on the AP |
| `retry_ms` | `15000` | Minimum time between automatic attempts to bring the AP back |

Setting it up: `RC_WIFI_COUNTRY=<code> RC_AP_PSK=<passphrase> image/noble/deploy.sh user@host --no-build` (the `wifi` stage of `provision.sh`; see its header for the SSID, band and channel). It installs `dnsmasq-base`, the 88x2bu driver options, the regulatory country, the AP profile and a polkit rule that lets the `rc` user bring connections up and down (it cannot edit them). The robot needs, in the kvn-robot repository:

* a NetworkManager profile for SSID `kvn-rc` with the static address 10.42.0.10/24, and a higher `connection.autoconnect-priority` than its usual network, so it joins the handheld whenever the AP is on;
* its firewall to accept the bridge (8765) and signalling (8443) ports from 10.42.0.0/24, not only on ZeroTier.

## Alarm tone

Loud alarms sound a tone (`resources/alarm.wav`, looped) while they are active. The UI plays it with GStreamer straight to ALSA (`alsasink`, from `gstreamer1.0-alsa`), so no sound server is needed. Noble's Qt Multimedia only plays through PulseAudio, which the UI service does not have, so the earlier QSoundEffect version was silent without a warning. Desktop builds without GStreamer still use Qt Multimedia.

| Key | Default | Meaning |
|---|---|---|
| `ui.sound` | `true` | `false` mutes the tone (`--mute` does the same for one run) |
| `ui.volume_keys_device` | `""` | Name substring of the volume buttons' input device; empty: the first device with a volume-up key |
| `ui.audio_sink` | `alsasink` | GStreamer sink description, e.g. `alsasink device=hw:0` for a card other than ALSA's default |

It sounds only when something that was connected drops: an alarm already active while the UI connects to the daemon (for example `ELRS link lost` with the link never up yet) stays silent until it clears once, and `Control daemon not connected` stays silent until the daemon has been connected. The banners and the ELRS-lost screen show either way.

The side volume buttons (R36S `gpio-keys-vol`) work in every mode:

| While | Vol + / Vol − |
|---|---|
| the tone sounds | mute it for the alarms sounding now. A new alarm sounds again, and so does one that clears and comes back |
| otherwise | tone volume, 10 % to 100 % in 10 % steps, with a short beep at the new level; kept across restarts |

Volume never goes below 10 %: muting is per alarm, so a later alarm is never silent. The UI reads the buttons itself (the control daemon does not use them), from the first input device with a volume-up key, or the one whose name contains `ui.volume_keys_device`. On the desktop, PageUp and PageDown stand in for them.

To check it: menu, System, **Test alarm tone** plays it for 2 s. If it can't play, that row shows the error, and the journal has a `rc.tone` warning with GStreamer's reason (`journalctl -u rc-ui`). If it plays with no error but nothing is heard, look at the mixer (`amixer -c rk817int`, speaker and playback switches and volume).

## Degraded states

| No WiFi | Poor ELRS link | ELRS link lost |
|---|---|---|
| ![No video link](screenshots/degraded.png) | ![Link degraded](screenshots/lq_degraded.png) | ![Link lost](screenshots/elrs_lost.png) |
| Video and plots show placeholders; the right column is unchanged. | Banner at the top, Link tile turns amber. | Full-screen red alert and tone. Tiles are marked `Stale` with a dashed border and dimmed text. |

## Light theme

Switch it in the menu (System, Theme) for sunlight: Paper surfaces and Night text instead of Night and Paper. Layout is identical.

| Drive | Menu | Link lost |
|---|---|---|
| ![](screenshots/full_light.png) | ![](screenshots/menu_light.png) | ![](screenshots/elrs_lost_light.png) |

More variants in [screenshots/](screenshots/): `degraded_light`, `lq_degraded_light`, `menu_system_light`, and `live_daemon_*` (the real daemon driving the UI over IPC).
