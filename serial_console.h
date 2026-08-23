#pragma once
/*
  serial_console.h
  -----------------
  Lets you configure Wi-Fi and the PLC address over the standard USB
  programming port, using the Arduino IDE's Serial Monitor (or any
  terminal at 115200 baud, newline-terminated).

  Commands:
    SET_DT WF <ssid> <password>     Join/save a Wi-Fi network
    SET_DT PLC IP <ip>              Set + save the PLC's IP address
    SET_DT PLC PORT <port>          Set + save the PLC's Modbus TCP port
    GET_DT                          Print current Wi-Fi/PLC settings
    HELP                            Print this command list
    REBOOT                          Restart the ESP32

  Notes:
    - <ssid> and <password> must not contain spaces (plain whitespace-
      separated tokens). If your password has spaces, set it once via
      the web captive portal (DVP-ESP32-Setup) instead.
    - SET_DT WF calls WiFi.begin(), which the ESP32 core persists to
      flash on its own -- no separate save step needed, and it's the
      same storage WiFiManager reads/writes, so both methods stay in
      sync.
    - SET_DT PLC IP/PORT save to the same NVS config as the web UI's
      Connect/Settings, and trigger an immediate reconnect attempt.
*/

#include <Arduino.h>

static String serialLineBuf;

static void printSerialHelp() {
  Serial.println(F("---------------------------------------------------------"));
  Serial.println(F("Serial commands (115200 baud, newline-terminated):"));
  Serial.println(F("  SET_DT WF <ssid> <password>   join/save a Wi-Fi network"));
  Serial.println(F("  SET_DT PLC IP <ip>            set + save PLC IP"));
  Serial.println(F("  SET_DT PLC PORT <port>        set + save PLC port"));
  Serial.println(F("  GET_DT                        show current settings"));
  Serial.println(F("  REBOOT                        restart the ESP32"));
  Serial.println(F("  HELP                          show this list"));
  Serial.println(F("---------------------------------------------------------"));
}

static void printCurrentSettings() {
  Serial.println(F("--- current settings ---"));
  Serial.print(F("Wi-Fi SSID : ")); Serial.println(WiFi.SSID());
  Serial.print(F("Wi-Fi IP   : ")); Serial.println(WiFi.localIP());
  Serial.print(F("PLC IP     : ")); Serial.println(g_plcIp);
  Serial.print(F("PLC Port   : ")); Serial.println(g_plcPort);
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
  if (n < 2) {
    Serial.println(F("ERR: usage SET_DT WF <ssid> <password>  |  SET_DT PLC IP <ip>  |  SET_DT PLC PORT <port>"));
    return;
  }

  if (tokens[1].equalsIgnoreCase("WF")) {
    if (n < 4) {
      Serial.println(F("ERR: usage SET_DT WF <ssid> <password>"));
      return;
    }
    String ssid = tokens[2];
    String pass = tokens[3];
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

  if (tokens[1].equalsIgnoreCase("PLC")) {
    if (n < 4) {
      Serial.println(F("ERR: usage SET_DT PLC IP <ip>  |  SET_DT PLC PORT <port>"));
      return;
    }
    if (tokens[2].equalsIgnoreCase("IP")) {
      String ip = tokens[3];
      saveConfig(ip, g_plcPort);
      Serial.print(F("OK: PLC IP set to ")); Serial.println(g_plcIp);
      g_disconnectRequested = true;
      g_connectRequested = true;
      return;
    }
    if (tokens[2].equalsIgnoreCase("PORT")) {
      long port = tokens[3].toInt();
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
    Serial.println(F("ERR: usage SET_DT PLC IP <ip>  |  SET_DT PLC PORT <port>"));
    return;
  }

  Serial.println(F("ERR: unknown SET_DT target (expected WF or PLC)"));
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
