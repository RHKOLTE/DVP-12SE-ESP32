#pragma once
/*
  config.h
  --------
  Persistent (NVS) storage for the PLC IP/port. WiFi credentials themselves
  are stored and managed by the WiFiManager library, not here.
*/

#include <Preferences.h>

static Preferences prefs;

String   g_plcIp   = "192.168.1.5";
uint16_t g_plcPort = 502;

void loadConfig() {
  prefs.begin("dvpcfg", true);   // read-only
  g_plcIp   = prefs.getString("plc_ip", g_plcIp);
  g_plcPort = prefs.getUShort("plc_port", g_plcPort);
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
