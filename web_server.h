#pragma once
/*
  web_server.h
  ------------
  Synchronous WebServer (ESP32 core) exposing:
    GET  /            main control panel page (unauthenticated shell --
                        the page itself prompts for the device key and
                        attaches it to every call it makes)
    GET  /config       settings page (same -- shell is open, actions gated)
    GET  /data          JSON snapshot of X/Y/M/D + connection/poll status  [key required]
    POST /connect        body: key=...&ip=...&port=...                     [key required]
    POST /disconnect      body: key=...                                    [key required]
    POST /write_m         body: key=...&label=M3&value=1                   [key required]
    POST /write_d         body: key=...&label=D201&value=1234              [key required]
    POST /resetwifi        body: key=...                                   [key required]

  Plus a generic REST API for external clients (Node-RED, SCADA, curl) --
  see rest_api.h for the full /api/... route list (also key-gated).

  Device key
  ----------
  Every data-bearing/action route above, plus every /api/... route, requires
  the device key -- either as header "X-Device-Key: <key>" or as a normal
  request parameter "key=<key>" (query string on GET, form field on POST).
  New devices default to "123456420" until changed (see config.h and the
  SET_DT <key> KEY <newkey> serial command / POST /api/change_key).
*/

#include <WebServer.h>
#include <WiFiManager.h>
#include "webpage.h"

WebServer server(80);
extern WiFiManager wm; // defined in the main .ino

static bool checkDeviceKey() {
  String key;
  if (server.hasHeader("X-Device-Key")) key = server.header("X-Device-Key");
  else if (server.hasArg("key")) key = server.arg("key");
  return key.length() > 0 && key == g_deviceKey;
}

static void sendAuthError() {
  server.send(401, "application/json", "{\"ok\":false,\"error\":\"invalid or missing device key\"}");
}

static String htmlWithConfig(const char *tmplProgmem) {
  String html = String((const __FlashStringHelper *)tmplProgmem);
  html.replace("__PLC_IP__", g_plcIp);
  html.replace("__PLC_PORT__", String(g_plcPort));
  return html;
}

void handleRoot() {
  server.send(200, "text/html", htmlWithConfig(MAIN_PAGE_HTML));
}

void handleConfigPage() {
  String html = htmlWithConfig(CONFIG_PAGE_HTML);
  html.replace("__DEVICE_IP__", WiFi.localIP().toString());
  html.replace("__WIFI_SSID__", WiFi.SSID());
  server.send(200, "text/html", html);
}

void handleData() {
  if (!checkDeviceKey()) { sendAuthError(); return; }

  int8_t xState[XY_LABEL_COUNT], yState[XY_LABEL_COUNT];
  bool mState[M_COUNT], mValid;
  uint16_t dState[D_COUNT]; bool dValid;
  uint16_t notifySnap[D_COUNT];
  bool connected; String status, pollStatus; uint32_t notifySeq;

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  memcpy(xState, g_xState, sizeof(xState));
  memcpy(yState, g_yState, sizeof(yState));
  memcpy(mState, g_mState, sizeof(mState)); mValid = g_mValid;
  memcpy(dState, g_dState, sizeof(dState)); dValid = g_dValid;
  memcpy(notifySnap, g_notifySnapshot, sizeof(notifySnap));
  connected = g_connected; status = g_statusText; pollStatus = g_pollStatus;
  notifySeq = g_notifySeq;
  xSemaphoreGive(stateMutex);

  String json;
  json.reserve(1400);
  json += "{";
  json += "\"connected\":"; json += (connected ? "true" : "false"); json += ",";
  json += "\"status\":\""; json += status; json += "\",";
  json += "\"pollStatus\":\""; json += pollStatus; json += "\",";

  json += "\"x\":[";
  for (int i = 0; i < XY_LABEL_COUNT; i++) { if (i) json += ","; json += (int)xState[i]; }
  json += "],";

  json += "\"y\":[";
  for (int i = 0; i < XY_LABEL_COUNT; i++) { if (i) json += ","; json += (int)yState[i]; }
  json += "],";

  json += "\"mValid\":"; json += (mValid ? "true" : "false"); json += ",";
  json += "\"m\":[";
  for (int i = 0; i < M_COUNT; i++) { if (i) json += ","; json += (mState[i] ? "1" : "0"); }
  json += "],";

  json += "\"dValid\":"; json += (dValid ? "true" : "false"); json += ",";
  json += "\"d\":[";
  for (int i = 0; i < D_COUNT; i++) { if (i) json += ","; json += dState[i]; }
  json += "],";

  json += "\"notifySeq\":"; json += notifySeq; json += ",";
  json += "\"notifySnapshot\":[";
  for (int i = 0; i < D_COUNT; i++) { if (i) json += ","; json += notifySnap[i]; }
  json += "]";
  json += "}";

  server.send(200, "application/json", json);
}

void handleConnect() {
  if (!checkDeviceKey()) { sendAuthError(); return; }

  String ip = server.hasArg("ip") ? server.arg("ip") : g_plcIp;
  uint16_t port = server.hasArg("port") ? (uint16_t)server.arg("port").toInt() : g_plcPort;
  ip.trim();
  if (ip.length() == 0 || port == 0) {
    server.send(400, "text/plain", "invalid ip/port");
    return;
  }
  saveConfig(ip, port);

  bool saveOnly = server.hasArg("save_only") && server.arg("save_only") == "1";
  if (!saveOnly) {
    g_disconnectRequested = true; // drop any existing session first
    g_connectRequested = true;
  }
  server.send(200, "application/json", "{\"ok\":true}");
}

void handleDisconnect() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  g_disconnectRequested = true;
  server.send(200, "application/json", "{\"ok\":true}");
}

void handleWriteM() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  if (!server.hasArg("label") || !server.hasArg("value")) { server.send(400, "text/plain", "missing args"); return; }
  String label = server.arg("label");
  bool value = server.arg("value").toInt() != 0;
  String err;
  bool ok = writeMByLabel(label, value, err);
  server.send(ok ? 200 : 500, "application/json",
              ok ? "{\"ok\":true}" : ("{\"ok\":false,\"error\":\"" + err + "\"}"));
}

void handleWriteD() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  if (!server.hasArg("label") || !server.hasArg("value")) { server.send(400, "text/plain", "missing args"); return; }
  String label = server.arg("label");
  long v = server.arg("value").toInt();
  if (v < 0 || v > 65535) { server.send(400, "text/plain", "value out of range"); return; }
  String err;
  bool ok = writeDByLabel(label, (uint16_t)v, err);
  server.send(ok ? 200 : 500, "application/json",
              ok ? "{\"ok\":true}" : ("{\"ok\":false,\"error\":\"" + err + "\"}"));
}

void handleResetWifi() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  server.send(200, "application/json", "{\"ok\":true}");
  delay(300);
  wm.resetSettings();
  delay(300);
  ESP.restart();
}

// POST /api/change_key   body: key=<current key>&newkey=<new key>
// "key" doubles as both the auth check (must match the current key) and
// the thing being changed once verified -- same pattern as SET_DT <key> KEY <newkey>.
void handleChangeKey() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  if (!server.hasArg("newkey")) { server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing newkey\"}"); return; }
  String newKey = server.arg("newkey");
  newKey.trim();
  if (newKey.length() < 4) { server.send(400, "application/json", "{\"ok\":false,\"error\":\"key must be at least 4 characters\"}"); return; }
  saveDeviceKey(newKey);
  server.send(200, "application/json", "{\"ok\":true}");
}

#include "rest_api.h" // generic /api/... routes; needs handleData/handleWriteM/handleWriteD/checkDeviceKey above

void setupWebServer() {
  // ESP32 WebServer ignores arbitrary request headers unless told to keep
  // them -- without this, server.hasHeader("X-Device-Key") is always
  // false and header-based auth silently fails on every request.
  static const char *HEADER_KEYS[] = {"X-Device-Key"};
  server.collectHeaders(HEADER_KEYS, 1);

  server.on("/", HTTP_GET, handleRoot);
  server.on("/config", HTTP_GET, handleConfigPage);
  server.on("/data", HTTP_GET, handleData);
  server.on("/connect", HTTP_POST, handleConnect);
  server.on("/disconnect", HTTP_POST, handleDisconnect);
  server.on("/write_m", HTTP_POST, handleWriteM);
  server.on("/write_d", HTTP_POST, handleWriteD);
  server.on("/resetwifi", HTTP_POST, handleResetWifi);
  server.on("/api/change_key", HTTP_POST, handleChangeKey);
  setupRestApi();
  server.begin();
}
