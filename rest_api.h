#pragma once
/*
  rest_api.h
  ----------
  Generic REST API for talking to the PLC by raw Modbus address, so any
  external client (Node-RED, SCADA, an HMI, curl) can read/write coils,
  discrete inputs, holding registers, and input registers directly --
  independent of the DVP-specific X/Y/M/D labels the web UI uses.

  Endpoints (all JSON):
    GET  /api/status
    GET  /api/read?type=coil|discrete|holding|input&addr=<N>&count=<N>
    POST /api/write         body: type=coil|holding&addr=<N>&value=<N>
    POST /api/write_multi   body: type=coil|holding&addr=<N>&values=1,0,1,1

  "type=coil"     -> FC01 (read) / FC05 (write single) / FC15 (write multi)
  "type=discrete" -> FC02 (read-only, discrete inputs)
  "type=holding"  -> FC03 (read) / FC06 (write single) / FC16 (write multi)
  "type=input"    -> FC04 (read-only, input registers)

  Limits match the Modbus spec: up to 512 bits or 125 registers per /read,
  up to 128 coils or 64 registers per /write_multi (see MAX_MULTI_COILS /
  MAX_MULTI_REGS in modbus_client.h).

  These sit alongside the existing UI routes (/, /data, /write_m, /write_d,
  ...) and use the same PLC connection -- every call here takes
  modbusMutex around the actual transaction, just like the background
  poller does, so the two never talk on the socket at the same time.

  Every route below requires the device key (see checkDeviceKey() /
  sendAuthError() in web_server.h) -- header "X-Device-Key: <key>" or a
  "key=<key>" request parameter.
*/

static void sendJsonError(int code, const String &msg) {
  server.send(code, "application/json", "{\"ok\":false,\"error\":\"" + msg + "\"}");
}

static bool plcConnectedNow() {
  bool connected;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  connected = g_connected;
  xSemaphoreGive(stateMutex);
  return connected;
}

// GET /api/status
void handleApiStatus() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  bool connected; String status;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  connected = g_connected; status = g_statusText;
  xSemaphoreGive(stateMutex);
  String json = "{\"connected\":"; json += connected ? "true" : "false";
  json += ",\"status\":\"" + status + "\"";
  json += ",\"plcIp\":\"" + g_plcIp + "\"";
  json += ",\"plcPort\":" + String(g_plcPort) + "}";
  server.send(200, "application/json", json);
}

// GET /api/read?type=coil|discrete|holding|input&addr=<N>&count=<N>
void handleApiRead() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  if (!server.hasArg("type") || !server.hasArg("addr")) { sendJsonError(400, "missing type/addr"); return; }
  String type = server.arg("type");
  long addr = server.arg("addr").toInt();
  long count = server.hasArg("count") ? server.arg("count").toInt() : 1;

  bool isBitType = (type == "coil" || type == "discrete");
  long maxCount = isBitType ? 512 : 125; // Modbus-spec-ish ceilings, see header note
  if (addr < 0 || addr > 65535 || count < 1 || count > maxCount) {
    sendJsonError(400, "addr must be 0-65535, count must be 1-" + String(maxCount));
    return;
  }
  if (!plcConnectedNow()) { sendJsonError(503, "PLC not connected"); return; }

  String err;
  bool ok = false;
  String json = "{\"ok\":true,\"type\":\"" + type + "\",\"addr\":" + String(addr) + ",\"values\":[";

  if (type == "coil" || type == "discrete") {
    uint8_t bits[512];
    uint8_t fc = (type == "coil") ? 0x01 : 0x02;
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    ok = mbReadBits(fc, (uint16_t)addr, (uint16_t)count, bits, err);
    xSemaphoreGive(modbusMutex);
    if (ok) for (int i = 0; i < count; i++) { if (i) json += ","; json += bits[i]; }
  } else if (type == "holding" || type == "input") {
    uint16_t regs[125];
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    ok = (type == "holding") ? mbReadRegisters((uint16_t)addr, (uint16_t)count, regs, err)
                              : mbReadInputRegisters((uint16_t)addr, (uint16_t)count, regs, err);
    xSemaphoreGive(modbusMutex);
    if (ok) for (int i = 0; i < count; i++) { if (i) json += ","; json += regs[i]; }
  } else {
    sendJsonError(400, "type must be coil|discrete|holding|input");
    return;
  }

  if (!ok) { sendJsonError(500, err); return; }
  json += "]}";
  server.send(200, "application/json", json);
}

// POST /api/write   body: type=coil|holding&addr=<N>&value=<N>
void handleApiWrite() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  if (!server.hasArg("type") || !server.hasArg("addr") || !server.hasArg("value")) {
    sendJsonError(400, "missing type/addr/value"); return;
  }
  String type = server.arg("type");
  long addr = server.arg("addr").toInt();
  long value = server.arg("value").toInt();
  if (addr < 0 || addr > 65535) { sendJsonError(400, "addr out of range"); return; }
  if (!plcConnectedNow()) { sendJsonError(503, "PLC not connected"); return; }

  String err; bool ok;
  if (type == "coil") {
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    ok = mbWriteCoil((uint16_t)addr, value != 0, err);
    xSemaphoreGive(modbusMutex);
  } else if (type == "holding") {
    if (value < 0 || value > 65535) { sendJsonError(400, "value must be 0-65535"); return; }
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    ok = mbWriteRegister((uint16_t)addr, (uint16_t)value, err);
    xSemaphoreGive(modbusMutex);
  } else {
    sendJsonError(400, "type must be coil|holding");
    return;
  }
  if (!ok) { sendJsonError(500, err); return; }
  server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/write_multi   body: type=coil|holding&addr=<N>&values=1,0,1  (or 10,20,30)
void handleApiWriteMulti() {
  if (!checkDeviceKey()) { sendAuthError(); return; }
  if (!server.hasArg("type") || !server.hasArg("addr") || !server.hasArg("values")) {
    sendJsonError(400, "missing type/addr/values"); return;
  }
  String type = server.arg("type");
  long addr = server.arg("addr").toInt();
  String valuesStr = server.arg("values");
  if (addr < 0 || addr > 65535) { sendJsonError(400, "addr out of range"); return; }
  if (!plcConnectedNow()) { sendJsonError(503, "PLC not connected"); return; }

  const int MAX_VALS = 128;
  long parsed[MAX_VALS];
  int n = 0;
  int start = 0;
  int len = valuesStr.length();
  while (start < len && n < MAX_VALS) {
    int comma = valuesStr.indexOf(',', start);
    String tok = (comma == -1) ? valuesStr.substring(start) : valuesStr.substring(start, comma);
    tok.trim();
    if (tok.length() > 0) parsed[n++] = tok.toInt();
    if (comma == -1) break;
    start = comma + 1;
  }
  if (n == 0) { sendJsonError(400, "no values parsed"); return; }

  String err; bool ok;
  if (type == "coil") {
    uint8_t bits[MAX_VALS];
    for (int i = 0; i < n; i++) bits[i] = (parsed[i] != 0) ? 1 : 0;
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    ok = mbWriteMultipleCoils((uint16_t)addr, bits, (uint16_t)n, err);
    xSemaphoreGive(modbusMutex);
  } else if (type == "holding") {
    if (n > MAX_MULTI_REGS) { sendJsonError(400, "at most " + String(MAX_MULTI_REGS) + " register values per call"); return; }
    uint16_t regs[MAX_VALS];
    for (int i = 0; i < n; i++) {
      if (parsed[i] < 0 || parsed[i] > 65535) { sendJsonError(400, "value out of range at index " + String(i)); return; }
      regs[i] = (uint16_t)parsed[i];
    }
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    ok = mbWriteMultipleRegisters((uint16_t)addr, regs, (uint16_t)n, err);
    xSemaphoreGive(modbusMutex);
  } else {
    sendJsonError(400, "type must be coil|holding");
    return;
  }
  if (!ok) { sendJsonError(500, err); return; }
  server.send(200, "application/json", "{\"ok\":true,\"count\":" + String(n) + "}");
}

void setupRestApi() {
  server.on("/api/status", HTTP_GET, handleApiStatus);
  server.on("/api/read", HTTP_GET, handleApiRead);
  server.on("/api/write", HTTP_POST, handleApiWrite);
  server.on("/api/write_multi", HTTP_POST, handleApiWriteMulti);

  // Convenience aliases onto the existing DVP-labeled routes, so the same
  // /api/ namespace also covers the X/Y/M/D panel the UI uses.
  server.on("/api/data", HTTP_GET, handleData);
  server.on("/api/write/m", HTTP_POST, handleWriteM);
  server.on("/api/write/d", HTTP_POST, handleWriteD);
}
