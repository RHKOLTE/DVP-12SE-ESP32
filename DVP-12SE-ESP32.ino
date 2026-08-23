/*
  DVP-12SE Modbus TCP Web Panel — ESP32
  ======================================
  ESP32 port of dvp_modbus_ui.py: the ESP32 is the Modbus TCP CLIENT
  (master), the Delta DVP-12SE PLC is the Modbus TCP SERVER (slave). The
  ESP32 also runs a small web server so any phone/laptop on the network can
  open the same X/Y/M/D control panel in a browser.

  What this sketch does
  ----------------------
  1. Wi-Fi setup: on first boot (or after a Wi-Fi reset) it opens an access
     point named "DVP-ESP32-Setup". Connect a phone/laptop to it — a
     captive portal pops up letting you pick your Wi-Fi network (the same
     one the DVP-12SE's Ethernet/Wi-Fi module is on) and enter its
     password. Credentials are saved in flash; from then on the ESP32
     joins that network automatically on boot. A "Reset Wi-Fi" button on
     the /config page re-opens the portal without re-flashing.
  2. PLC IP/port are configurable from the web UI (top bar or /config
     page) and persisted in NVS (config.h).
  3. The same X/Y/M/D panel as dvp_modbus_ui.py, served as a web page —
     open http://<esp32-ip>/ from any browser on the network.

  Libraries required (Arduino Library Manager):
    - WiFiManager  by tzapu          (Wi-Fi captive-portal setup)
  Everything else (WiFi, WebServer, Preferences) ships with the ESP32
  board package. No Modbus library is needed — modbus_client.h talks raw
  Modbus TCP over a WiFiClient.

  Board: any ESP32 (Dev Module, etc). Tested layout targets ESP32 core
  2.x/3.x with the standard Arduino WebServer API.
*/

#include <WiFi.h>
#include <WiFiManager.h>

#include "config.h"          // PLC ip/port persistence (NVS)
#include "modbus_client.h"   // raw Modbus TCP client + polling task
#include "web_server.h"      // HTTP routes/handlers + page templates
#include "serial_console.h"  // SET_DT / GET_DT serial commands over USB

WiFiManager wm;
TaskHandle_t modbusTaskHandle = nullptr;

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\nDVP-12SE Modbus TCP Web Panel starting..."));
  printSerialHelp();

  buildLabelTables();
  loadConfig();

  modbusMutex = xSemaphoreCreateMutex();
  stateMutex  = xSemaphoreCreateMutex();
  for (int i = 0; i < XY_LABEL_COUNT; i++) { g_xState[i] = -2; g_yState[i] = -2; }

  // --- Wi-Fi setup: two ways, both available at boot -----------------
  // 1) Serial: "SET_DT WF <ssid> <password>" -- credentials it sets are
  //    persisted by the ESP32 core itself, so a plain WiFi.begin() here
  //    picks up whatever was last set this way (or via the portal).
  // 2) Captive portal: if nothing connects within a few seconds, the
  //    "DVP-ESP32-Setup" AP + portal opens *without* blocking loop(), so
  //    serial commands keep working the whole time too -- use whichever
  //    is more convenient.
  WiFi.mode(WIFI_STA);
  WiFi.begin(); // try last-saved credentials, if any

  uint32_t waitStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - waitStart < 8000) {
    pollSerialCommands();
    delay(50);
  }

  bool portalStarted = false;
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println(F("No Wi-Fi yet. Configure it either:"));
    Serial.println(F("  - over USB serial:  SET_DT WF <ssid> <password>"));
    Serial.println(F("  - or via phone: join Wi-Fi 'DVP-ESP32-Setup', then follow the portal"));
    wm.setConfigPortalBlocking(false);
    wm.setConfigPortalTimeout(0); // stays up until Wi-Fi connects by either method
    wm.startConfigPortal("DVP-ESP32-Setup");
    portalStarted = true;
  }

  while (WiFi.status() != WL_CONNECTED) {
    pollSerialCommands();
    if (portalStarted) wm.process();
    delay(50);
  }
  if (portalStarted) wm.stopConfigPortal();

  Serial.print(F("Wi-Fi connected. IP address: "));
  Serial.println(WiFi.localIP());
  WiFi.setAutoReconnect(true);

  setupWebServer();
  Serial.println(F("Web panel ready — open the IP address above in a browser."));
  printCurrentSettings();

  // Kick off an initial connect attempt to the last-known PLC address.
  g_connectRequested = true;

  xTaskCreatePinnedToCore(modbusTask, "modbusTask", 8192, nullptr, 1, &modbusTaskHandle, 1);
}

void loop() {
  server.handleClient();
  pollSerialCommands();
  // modbus polling runs entirely in modbusTask (see modbus_client.h)
}
