#pragma once
/*
  config.h
  --------
  Persistent (NVS) storage for the PLC IP/port and the device key. WiFi
  credentials themselves are stored and managed by the WiFiManager
  library / the ESP32 core's own WiFi persistence, not here.

  The device key defaults to "123456420" on a brand-new device (nothing
  saved in NVS yet). It gates every SET_DT serial command and every
  /api/... REST call -- see security checks in web_server.h / rest_api.h
  and the SET_DT <key> KEY <newkey> command in serial_console.h.
*/

#include <Preferences.h>

static Preferences prefs;

String   g_plcIp     = "192.168.1.5";
uint16_t g_plcPort   = 502;
String   g_deviceKey = "123456420"; // default until changed

void loadConfig() {
  prefs.begin("dvpcfg", true);   // read-only
  g_plcIp     = prefs.getString("plc_ip", g_plcIp);
  g_plcPort   = prefs.getUShort("plc_port", g_plcPort);
  g_deviceKey = prefs.getString("dev_key", g_deviceKey);
  prefs.end();
}

void saveConfig(const String &ip, uint16_t port) {
  prefs.begin("dvpcfg", false);  // read-write
  prefs.putString("plc_ip", ip);
  prefs.putUShort("plc_port", port);
  prefs.end();
  g_plcIp   = ip;
  g_plcPort = port;
}

void saveDeviceKey(const String &newKey) {
  prefs.begin("dvpcfg", false);
  prefs.putString("dev_key", newKey);
  prefs.end();
  g_deviceKey = newKey;
}
