#pragma once
/*
  serial_console.h
  -----------------
  Lets you configure Wi-Fi, the PLC address, and the device key over the
  standard USB programming port, using the Arduino IDE's Serial Monitor
  (or any terminal at 115200 baud, newline-terminated).

  Every SET_DT command requires the device key as its first argument
  (default "123456420" on a new device -- see config.h):

    SET_DT <key> WF <ssid> <password>     Join/save a Wi-Fi network
    SET_DT <key> PLC IP <ip>              Set + save the PLC's IP address
    SET_DT <key> PLC PORT <port>          Set + save the PLC's Modbus TCP port
    SET_DT <key> KEY <newkey>             Change the device key (min 4 chars)
    GET_DT                                Print current settings (key hidden)
    HELP                                  Print this command list
    REBOOT                                Restart the ESP32

  Notes:
    - <ssid> and <password> must not contain spaces (plain whitespace-
      separated tokens). If your password has spaces, set it once via
      the web captive portal (DVP-ESP32-Setup) instead.
    - SET_DT <key> WF calls WiFi.begin(), which the ESP32 core persists to
      flash on its own -- no separate save step needed, and it's the
      same storage WiFiManager reads/writes, so both methods stay in
      sync.
    - SET_DT <key> PLC IP/PORT save to the same NVS config as the web UI's
      Connect/Settings, and trigger an immediate reconnect attempt.
    - The same device key also gates every /api/... REST call and the
      web UI's own action routes (see web_server.h / rest_api.h).
*/

#include <Arduino.h>

static String serialLineBuf;

static void printSerialHelp() {
  Serial.println(F("---------------------------------------------------------"));
  Serial.println(F("Serial commands (115200 baud, newline-terminated):"));
  Serial.println(F("  SET_DT <key> WF <ssid> <password>   join/save a Wi-Fi network"));
  Serial.println(F("  SET_DT <key> PLC IP <ip>            set + save PLC IP"));
  Serial.println(F("  SET_DT <key> PLC PORT <port>        set + save PLC port"));
  Serial.println(F("  SET_DT <key> KEY <newkey>           change the device key"));
  Serial.println(F("  GET_DT                               show current settings"));
  Serial.println(F("  REBOOT                                restart the ESP32"));
  Serial.println(F("  HELP                                  show this list"));
  Serial.println(F("  (default device key on a new device: 123456420)"));
  Serial.println(F("---------------------------------------------------------"));
}

static void printCurrentSettings() {
  Serial.println(F("--- current settings ---"));
  Serial.print(F("Wi-Fi SSID : ")); Serial.println(WiFi.SSID());
  Serial.print(F("Wi-Fi IP   : ")); Serial.println(WiFi.localIP());
  Serial.print(F("PLC IP     : ")); Serial.println(g_plcIp);
  Serial.print(F("PLC Port   : ")); Serial.println(g_plcPort);
  Serial.println(F("Device key : (hidden -- use SET_DT <key> KEY <newkey> to change)"));
  Serial.println(F("------------------------"));
}

// Splits a command line on single spaces into up to maxTokens tokens.
// Returns the number of tokens found.
static int splitTokens(const String &line, String tokens[], int maxTokens) {
  int count = 0;
  int start = 0;
  int len = line.length();
  while (start < len && count < maxTokens) {
    while (start < len && line[start] == ' ') start++; // skip leading spaces
    if (start >= len) break;
    int end = start;
    while (end < len && line[end] != ' ') end++;
    tokens[count++] = line.substring(start, end);
    start = end;
  }
  return count;
}

static void handleSetDt(String tokens[], int n) {
  if (n < 3) {
    Serial.println(F("ERR: usage SET_DT <key> WF <ssid> <password>  |  SET_DT <key> PLC IP <ip>  |  SET_DT <key> PLC PORT <port>  |  SET_DT <key> KEY <newkey>"));
    return;
  }

  String providedKey = tokens[1];
  if (providedKey != g_deviceKey) {
    Serial.println(F("ERR: invalid device key"));
    return;
  }
  String action = tokens[2];

  if (action.equalsIgnoreCase("WF")) {
    if (n < 5) {
      Serial.println(F("ERR: usage SET_DT <key> WF <ssid> <password>"));
      return;
    }
    String ssid = tokens[3];
    String pass = tokens[4];
    Serial.print(F("OK: joining Wi-Fi SSID='")); Serial.print(ssid); Serial.println(F("' ..."));
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), pass.c_str()); // ESP32 core persists this to flash automatically
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
      delay(250);
      Serial.print(".");
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
      Serial.print(F("OK: connected. IP address: ")); Serial.println(WiFi.localIP());
    } else {
      Serial.println(F("ERR: could not connect with those credentials (saved anyway; will retry in background)."));
    }
    return;
  }

  if (action.equalsIgnoreCase("PLC")) {
    if (n < 5) {
      Serial.println(F("ERR: usage SET_DT <key> PLC IP <ip>  |  SET_DT <key> PLC PORT <port>"));
      return;
    }
    if (tokens[3].equalsIgnoreCase("IP")) {
      String ip = tokens[4];
      saveConfig(ip, g_plcPort);
      Serial.print(F("OK: PLC IP set to ")); Serial.println(g_plcIp);
      g_disconnectRequested = true;
      g_connectRequested = true;
      return;
    }
    if (tokens[3].equalsIgnoreCase("PORT")) {
      long port = tokens[4].toInt();
      if (port <= 0 || port > 65535) {
        Serial.println(F("ERR: port must be 1-65535"));
        return;
      }
      saveConfig(g_plcIp, (uint16_t)port);
      Serial.print(F("OK: PLC port set to ")); Serial.println(g_plcPort);
      g_disconnectRequested = true;
      g_connectRequested = true;
      return;
    }
    Serial.println(F("ERR: usage SET_DT <key> PLC IP <ip>  |  SET_DT <key> PLC PORT <port>"));
    return;
  }

  if (action.equalsIgnoreCase("KEY")) {
    if (n < 4) {
      Serial.println(F("ERR: usage SET_DT <key> KEY <newkey>"));
      return;
    }
    String newKey = tokens[3];
    if (newKey.length() < 4) {
      Serial.println(F("ERR: new key must be at least 4 characters"));
      return;
    }
    saveDeviceKey(newKey);
    Serial.println(F("OK: device key changed. Remember to update the browser/REST clients with the new key."));
    return;
  }

  Serial.println(F("ERR: unknown SET_DT target (expected WF, PLC, or KEY)"));
}

static void processSerialLine(String line) {
  line.trim();
  if (line.length() == 0) return;

  String tokens[6];
  int n = splitTokens(line, tokens, 6);
  if (n == 0) return;

  if (tokens[0].equalsIgnoreCase("SET_DT")) {
    handleSetDt(tokens, n);
  } else if (tokens[0].equalsIgnoreCase("GET_DT")) {
    printCurrentSettings();
  } else if (tokens[0].equalsIgnoreCase("HELP")) {
    printSerialHelp();
  } else if (tokens[0].equalsIgnoreCase("REBOOT")) {
    Serial.println(F("OK: rebooting..."));
    delay(200);
    ESP.restart();
  } else {
    Serial.println(F("ERR: unknown command. Type HELP for the command list."));
  }
}

// Call this once per loop() iteration. Non-blocking: accumulates characters
// until a newline, then processes the whole line.
void pollSerialCommands() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\r') continue; // ignore CR, handle LF as the line terminator
    if (c == '\n') {
      processSerialLine(serialLineBuf);
      serialLineBuf = "";
    } else {
      serialLineBuf += c;
      if (serialLineBuf.length() > 200) serialLineBuf = ""; // guard against runaway input
    }
  }
}
