# DVP-12SE Modbus TCP Web Panel — ESP32

ESP32 port of `dvp_modbus_ui.py`. The ESP32 is the Modbus TCP **client**
(master) and connects over Wi-Fi to the Delta DVP-12SE PLC, which is the
Modbus TCP **server** (slave). Instead of a Tkinter window, the same
X/Y/M/D panel is served as a web page — open it from any phone/laptop on
the network.

## Files

| File                        | Purpose                                                   |
|------------------------------|------------------------------------------------------------|
| `dvp_esp32_web_panel.ino`   | Setup/loop, Wi-Fi bring-up, starts the poll task + server |
| `config.h`                  | Persists PLC IP/port + device key in NVS (`Preferences`)   |
| `modbus_client.h`           | Raw Modbus TCP client + background polling task            |
| `web_server.h`               | HTTP routes (`/`, `/config`, `/data`, `/connect`, ...)     |
| `webpage.h`                  | The HTML/CSS/JS control panel, embedded as PROGMEM strings |
| `serial_console.h`           | `SET_DT`/`GET_DT` command console over the USB serial port  |
| `rest_api.h`                 | Generic REST API (`/api/...`) for external clients          |

## Required library

Install via Arduino IDE **Library Manager**:

- **WiFiManager** by *tzapu* (Wi-Fi captive-portal setup)

Everything else (`WiFi.h`, `WebServer.h`, `Preferences.h`) ships with the
ESP32 board package (install it via Boards Manager if you haven't already:
search "esp32" by Espressif Systems).

Board setting: any ESP32 Dev Module.

## First boot / Wi-Fi setup

There are **two ways** to set the Wi-Fi network, and both are live at
every boot until the ESP32 connects — use whichever's easier:

### Option A — USB serial commands

Open the Arduino IDE Serial Monitor (or any terminal) at **115200 baud**,
line ending set to Newline, and type:

```
SET_DT <key> WF <ssid> <password>
```

e.g. `SET_DT 123456420 WF ShopFloorWiFi MyPassw0rd` (using the default
device key on a new device — see the **Device key** section below). The
ESP32 core saves the Wi-Fi credentials to flash on its own — no separate
save step. Other commands:

```
SET_DT <key> PLC IP <ip>       set + save the DVP-12SE's IP address
SET_DT <key> PLC PORT <port>   set + save the Modbus TCP port (default 502)
SET_DT <key> KEY <newkey>      change the device key
GET_DT                          print current Wi-Fi/PLC settings
REBOOT                          restart the ESP32
HELP                            print the command list
```

`<ssid>` and `<password>` must not contain spaces (plain whitespace-
separated tokens) — if yours does, use Option B instead for the initial
join, then switch to serial for PLC IP/port after that.

### Option B — phone/laptop captive portal

If nothing connects within ~8 seconds of boot, the ESP32 opens its own
access point: **`DVP-ESP32-Setup`**. Connect a phone or laptop to it — a
captive portal should pop up automatically (or browse to `192.168.4.1`).
Pick "Configure WiFi", choose the same network the DVP-12SE's
Ethernet/Wi-Fi Modbus TCP module is on, enter its password, save.

---

Either way, once connected the ESP32 prints its IP address to the Serial
Monitor. Open `http://<that-ip>/` in a browser to see the panel.

To re-run Wi-Fi setup later (new network, wrong password, etc.), either
send `SET_DT <key> WF <ssid> <password>` again over serial, or open the
**Settings** link on the panel (`/config`) and use **Reset Wi-Fi settings**
to erase the saved network and reboot back into setup mode.

## Connecting to the PLC

- On the main page, enter the DVP-12SE's IP and Modbus TCP port
  (default `502`) and click **Connect**. This is saved to flash, so it's
  remembered across reboots and the ESP32 auto-reconnects to it at
  startup.
- The **Settings** page (`/config`) lets you change/save the default
  PLC address without immediately connecting.
- Or set it over USB serial: `SET_DT <key> PLC IP <ip>` / `SET_DT <key> PLC PORT <port>`
  (see above) — both save to flash and trigger an immediate reconnect.

## Device key (security)

Every data-bearing route — `/data`, `/connect`, `/disconnect`, `/write_m`,
`/write_d`, `/resetwifi`, every `SET_DT` serial command, and every
`/api/...` REST call — requires a **device key**. A brand-new device (or
one that's never had the key changed) uses the default:

```
123456420
```

Pass it either as a header or as a request parameter:

```bash
curl -H "X-Device-Key: 123456420" http://<esp32-ip>/api/status
# or
curl "http://<esp32-ip>/api/status?key=123456420"
```

The web panel itself prompts for the key the first time you load it (or
whenever a call comes back rejected), stores it in the browser
(`localStorage`), and attaches it automatically to every call from then
on as a request parameter — you only see the prompt once per browser.
`GET /` and `GET /config` (the page shells) load without the key;
everything the page then *does* requires it.

(The panel sends the key as `key=...` — query string on GET, form body on
POST — rather than the `X-Device-Key` header, since ESP32's `WebServer`
library silently drops arbitrary headers unless the sketch explicitly
asks it to keep them. The sketch does register that header via
`server.collectHeaders(...)` too, so `curl -H "X-Device-Key: ..."` works
fine — either form is accepted.)

**Changing the key** — you need to already know the current key to set a
new one (min. 4 characters). Either:

```
SET_DT 123456420 KEY mynewkey123        (over USB serial)
```

or from the Settings page (`/config`) via the "Device key" section, or
directly:

```bash
curl -X POST http://<esp32-ip>/api/change_key -d "key=123456420&newkey=mynewkey123"
```

Note this is a single shared secret for the whole device — not a
per-request auth token or per-user login. It's meant to keep the panel
and REST API from being casually poked by anything else on the network,
not to withstand a determined attacker; the traffic itself is plain HTTP.

## Behavior notes (same as the Python app)

- X (inputs) and Y (outputs) are **read-only** in this UI — Y is written
  by the PLC ladder logic, not by this panel.
- M (aux relays) and D200-D216 (registers) are **writable**.
- On connect, the ESP32 auto-discovers how many X/Y points actually exist
  (built-in I/O vs. expansion modules) the same way the Python app does —
  points beyond that show `-` (not present) rather than `ERR`.
- D216 is watched as a PLC → app "message ready" flag: when it flips from
  0 to non-zero, a banner shows the current D200-D216 snapshot and (by
  default) writes 0 back to D216 to acknowledge it.

## REST API (Node-RED / SCADA / HMI / curl)

Alongside the web panel, the gateway exposes a generic REST API that reads
and writes the PLC by raw Modbus address — independent of the X/Y/M/D
labels the UI uses. All responses are JSON. **All routes require the
device key** (see above).

| Method | Path                | Body / query                              | Modbus FC used        |
|--------|---------------------|--------------------------------------------|------------------------|
| GET    | `/api/status`       | `key=<key>`                                | —                       |
| GET    | `/api/read`         | `key=<key>&type=coil\|discrete\|holding\|input&addr=<N>&count=<N>` | FC01/02/03/04 |
| POST   | `/api/write`        | `key=<key>&type=coil\|holding&addr=<N>&value=<N>`    | FC05/06                |
| POST   | `/api/write_multi`  | `key=<key>&type=coil\|holding&addr=<N>&values=1,0,1` | FC15/16                |
| POST   | `/api/change_key`   | `key=<current key>&newkey=<new key>`       | —                       |

The key can also go in an `X-Device-Key` header instead of the `key`
parameter — see examples below.

Limits: up to 512 bits or 125 registers per `/api/read`; up to 128 coil
values or 64 register values per `/api/write_multi` (Modbus-spec-sized
ceilings). POST bodies are `application/x-www-form-urlencoded`, same as
the rest of this app.

Examples (default key shown; use whatever you've set it to):

```bash
# Status
curl -H "X-Device-Key: 123456420" http://<esp32-ip>/api/status

# Read 8 coils starting at address 0x0800 (2048)
curl -H "X-Device-Key: 123456420" "http://<esp32-ip>/api/read?type=coil&addr=2048&count=8"

# Read 5 holding registers starting at 0x1000+200 (4296)
curl -H "X-Device-Key: 123456420" "http://<esp32-ip>/api/read?type=holding&addr=4296&count=5"

# Write a single coil ON
curl -X POST http://<esp32-ip>/api/write -d "key=123456420&type=coil&addr=2048&value=1"

# Write a single holding register
curl -X POST http://<esp32-ip>/api/write -d "key=123456420&type=holding&addr=4296&value=1234"

# Write 3 holding registers in one call, starting at 4296
curl -X POST http://<esp32-ip>/api/write_multi -d "key=123456420&type=holding&addr=4296&values=10,20,30"
```

There are also two convenience aliases that mirror the UI's own routes
under the same `/api/` namespace: `GET /api/data` (same JSON as `/data`)
and `POST /api/write/m` / `POST /api/write/d` (same as `/write_m` /
`/write_d`), for clients that prefer everything under `/api/`.

All of this shares the one Modbus TCP connection with the background
poller and the UI — a write from curl or Node-RED takes effect
immediately and shows up in the panel (and vice versa). If the PLC isn't
currently connected, these return `503` with `{"ok":false,"error":"PLC
not connected"}` rather than hanging. A missing/wrong key returns `401`
with `{"ok":false,"error":"invalid or missing device key"}`.

## Customizing

Constants at the top of `modbus_client.h` mirror the Python script's
config block (`X_BASE`, `Y_BASE`, `M_BASE`, `D_BASE`, `D_START`/`D_END`,
`M_START`/`M_END`, `NOTIFY_REGISTER`, `NOTIFY_CLEAR_AFTER_READ`,
`POLL_INTERVAL_MS`) — change them there if your PLC program uses a
different register/coil range.
