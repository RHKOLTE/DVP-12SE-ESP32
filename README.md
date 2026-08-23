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
| `config.h`                  | Persists PLC IP/port in NVS (`Preferences`)               |
| `modbus_client.h`           | Raw Modbus TCP client + background polling task            |
| `web_server.h`               | HTTP routes (`/`, `/config`, `/data`, `/connect`, ...)     |
| `webpage.h`                  | The HTML/CSS/JS control panel, embedded as PROGMEM strings |
| `serial_console.h`           | `SET_DT`/`GET_DT` command console over the USB serial port  |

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
SET_DT WF <ssid> <password>
```

e.g. `SET_DT WF ShopFloorWiFi MyPassw0rd`. The ESP32 core saves these
credentials to flash on its own — no separate save step. Other commands:

```
SET_DT PLC IP <ip>       set + save the DVP-12SE's IP address
SET_DT PLC PORT <port>   set + save the Modbus TCP port (default 502)
GET_DT                   print current Wi-Fi/PLC settings
REBOOT                   restart the ESP32
HELP                     print the command list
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
send `SET_DT WF <ssid> <password>` again over serial, or open the
**Settings** link on the panel (`/config`) and use **Reset Wi-Fi settings**
to erase the saved network and reboot back into setup mode.

## Connecting to the PLC

- On the main page, enter the DVP-12SE's IP and Modbus TCP port
  (default `502`) and click **Connect**. This is saved to flash, so it's
  remembered across reboots and the ESP32 auto-reconnects to it at
  startup.
- The **Settings** page (`/config`) lets you change/save the default
  PLC address without immediately connecting.
- Or set it over USB serial: `SET_DT PLC IP <ip>` / `SET_DT PLC PORT <port>`
  (see above) — both save to flash and trigger an immediate reconnect.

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

## Customizing

Constants at the top of `modbus_client.h` mirror the Python script's
config block (`X_BASE`, `Y_BASE`, `M_BASE`, `D_BASE`, `D_START`/`D_END`,
`M_START`/`M_END`, `NOTIFY_REGISTER`, `NOTIFY_CLEAR_AFTER_READ`,
`POLL_INTERVAL_MS`) — change them there if your PLC program uses a
different register/coil range.
