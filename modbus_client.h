#pragma once
/*
  modbus_client.h
  ---------------
  Hand-rolled Modbus TCP CLIENT (master) talking to the Delta DVP-12SE PLC
  (Modbus TCP SERVER / slave), ported 1:1 from dvp_modbus_ui.py.

  Address map (same as the Python app):
      X (inputs)    -> Discrete Inputs (FC02),  base 0x0400  (octal-numbered)
      Y (outputs)   -> Coils          (FC01),   base 0x0500  (octal-numbered)
      M (aux relay) -> Coils          (FC01/05), base 0x0800 (decimal-numbered)
      D (registers) -> Holding regs   (FC03/06), base 0x1000 (decimal-numbered)

  X/Y are read-only in this UI (matching the Python app -- Y is written by
  the PLC ladder logic, not by this HMI). M (coils) and D (registers) are
  writable from the web UI.

  Delta's X/Y points are OCTAL-numbered (X0..X7, X10..X17, ... -- 8 and 9
  never appear in a digit). Because octal digits 0-7 are also valid hex
  digits, the Modbus offset is the label's digits read AS HEX, e.g.
  X10 (octal label) -> offset 0x10 -> address 0x0400 + 0x10 = 0x0410.
  That's precomputed below in XY_OFFSETS so we don't need to parse strings
  at runtime.

  All reads/writes go through a single WiFiClient (modbusClient), guarded
  by modbusMutex so the background polling task and the write handlers
  (called from the web server / main loop) never talk on the socket at the
  same time.
*/

#include <WiFi.h>

// ---------------------------------------------------------------------
// Address map / configuration (mirrors dvp_modbus_ui.py)
// ---------------------------------------------------------------------
static const uint16_t X_BASE = 0x0400;
static const uint16_t Y_BASE = 0x0500;
static const uint16_t M_BASE = 0x0800;
static const uint16_t D_BASE = 0x1000;

static const int D_START = 200;
static const int D_END   = 216;               // inclusive
static const int D_COUNT = D_END - D_START + 1; // 17

static const int M_START = 0;
static const int M_END   = 16;                // inclusive
static const int M_COUNT = M_END - M_START + 1; // 17

static const int  NOTIFY_REGISTER        = 216; // D216, PLC -> app flag
static const bool NOTIFY_CLEAR_AFTER_READ = true;

static const uint32_t POLL_INTERVAL_MS = 500;
static const uint32_t MB_TIMEOUT_MS    = 1500;

// X0..X7, X10..X16 (15 points) -- same for Y. Offsets are the octal label
// digits read as hex, per Delta's numbering convention (see header note).
static const char *X_LABELS[15] = {"X0","X1","X2","X3","X4","X5","X6","X7",
                                    "X10","X11","X12","X13","X14","X15","X16"};
static const char *Y_LABELS[15] = {"Y0","Y1","Y2","Y3","Y4","Y5","Y6","Y7",
                                    "Y10","Y11","Y12","Y13","Y14","Y15","Y16"};
static const uint8_t XY_OFFSETS[15] = {0,1,2,3,4,5,6,7, 16,17,18,19,20,21,22};
static const int XY_LABEL_COUNT = 15;
static const int XY_FULL_SPAN   = 23; // offsets 0..22, i.e. 0x17 points

static char M_LABELS[M_COUNT][4];   // "M0".."M16"
static char D_LABELS[D_COUNT][5];   // "D200".."D216"

static void buildLabelTables() {
  for (int i = 0; i < M_COUNT; i++) snprintf(M_LABELS[i], sizeof(M_LABELS[i]), "M%d", M_START + i);
  for (int i = 0; i < D_COUNT; i++) snprintf(D_LABELS[i], sizeof(D_LABELS[i]), "D%d", D_START + i);
}

// ---------------------------------------------------------------------
// Shared state (written by modbusTask, read by the web server handlers)
// ---------------------------------------------------------------------
SemaphoreHandle_t modbusMutex; // guards the socket / transactions
SemaphoreHandle_t stateMutex;  // guards everything below

bool     g_connected      = false;
String   g_statusText     = "Disconnected";
String   g_pollStatus     = "";
volatile bool g_connectRequested    = false;
volatile bool g_disconnectRequested = false;

int g_xValidCount = -1; // -1 = not discovered yet
int g_yValidCount = -1;

// Per-point state: -2 = ERR (comms failure), -1 = NA (point not present),
// 0/1 = actual value. Matches the Python app's ERR/NA/0/1 indicator states.
int8_t g_xState[XY_LABEL_COUNT];
int8_t g_yState[XY_LABEL_COUNT];
bool   g_mState[M_COUNT];
bool   g_mValid = false;
uint16_t g_dState[D_COUNT];
bool     g_dValid = false;

int      g_lastNotifyValue = -1;
uint32_t g_notifySeq       = 0;      // incremented each time a notify fires
uint16_t g_notifySnapshot[D_COUNT];  // D200-D216 at the moment of the notify

WiFiClient modbusClient;
uint16_t   mbTransactionId = 0;

// ---------------------------------------------------------------------
// Low-level Modbus TCP helpers
// ---------------------------------------------------------------------
static bool mbReadExact(uint8_t *buf, size_t len, uint32_t timeoutMs) {
  uint32_t start = millis();
  size_t got = 0;
  while (got < len) {
    if (!modbusClient.connected()) return false;
    int avail = modbusClient.available();
    if (avail > 0) {
      int n = modbusClient.read(buf + got, len - got);
      if (n > 0) got += n;
    } else {
      if (millis() - start > timeoutMs) return false;
      delay(1);
    }
  }
  return true;
}

bool mbConnect(const String &ip, uint16_t port) {
  modbusClient.stop();
  bool ok = modbusClient.connect(ip.c_str(), port, 3000);
  return ok;
}

void mbDisconnect() {
  modbusClient.stop();
}

// Reads `count` bits starting at `address` using functionCode (0x01 coils /
// 0x02 discrete inputs). bitsOut must hold at least `count` entries.
bool mbReadBits(uint8_t functionCode, uint16_t address, uint16_t count,
                 uint8_t *bitsOut, String &errMsg) {
  if (!modbusClient.connected()) { errMsg = "not connected"; return false; }
  if (count == 0) return true;

  uint8_t req[12];
  mbTransactionId++;
  req[0] = mbTransactionId >> 8; req[1] = mbTransactionId & 0xFF;
  req[2] = 0; req[3] = 0;                 // protocol id
  req[4] = 0; req[5] = 6;                 // length: unitId + PDU(5)
  req[6] = 1;                             // unit id
  req[7] = functionCode;
  req[8] = address >> 8; req[9] = address & 0xFF;
  req[10] = count >> 8;  req[11] = count & 0xFF;
  modbusClient.write(req, sizeof(req));

  uint8_t hdr[8]; // 7-byte MBAP header + 1-byte function code
  if (!mbReadExact(hdr, sizeof(hdr), MB_TIMEOUT_MS)) { errMsg = "timeout"; return false; }
  uint8_t fc = hdr[7];
  if (fc & 0x80) {
    uint8_t exc = 0;
    mbReadExact(&exc, 1, MB_TIMEOUT_MS);
    errMsg = "exception " + String(exc);
    return false;
  }

  uint8_t byteCount = 0;
  if (!mbReadExact(&byteCount, 1, MB_TIMEOUT_MS)) { errMsg = "timeout(bytecount)"; return false; }
  uint8_t data[64]; // headroom for up to 512 bits (REST reads can ask for more than the 23-point X/Y blocks)
  if (byteCount == 0 || byteCount > sizeof(data)) { errMsg = "bad byte count"; return false; }
  if (!mbReadExact(data, byteCount, MB_TIMEOUT_MS)) { errMsg = "timeout(data)"; return false; }

  for (uint16_t i = 0; i < count; i++) {
    uint8_t byteIdx = i / 8, bitIdx = i % 8;
    bitsOut[i] = (data[byteIdx] >> bitIdx) & 0x01;
  }
  return true;
}

// Reads `count` holding registers (FC03) starting at `address`.
bool mbReadRegisters(uint16_t address, uint16_t count, uint16_t *regsOut, String &errMsg) {
  if (!modbusClient.connected()) { errMsg = "not connected"; return false; }
  if (count == 0) return true;

  uint8_t req[12];
  mbTransactionId++;
  req[0] = mbTransactionId >> 8; req[1] = mbTransactionId & 0xFF;
  req[2] = 0; req[3] = 0;
  req[4] = 0; req[5] = 6;
  req[6] = 1;
  req[7] = 0x03;
  req[8] = address >> 8; req[9] = address & 0xFF;
  req[10] = count >> 8;  req[11] = count & 0xFF;
  modbusClient.write(req, sizeof(req));

  uint8_t hdr[8];
  if (!mbReadExact(hdr, sizeof(hdr), MB_TIMEOUT_MS)) { errMsg = "timeout"; return false; }
  uint8_t fc = hdr[7];
  if (fc & 0x80) {
    uint8_t exc = 0;
    mbReadExact(&exc, 1, MB_TIMEOUT_MS);
    errMsg = "exception " + String(exc);
    return false;
  }

  uint8_t byteCount = 0;
  if (!mbReadExact(&byteCount, 1, MB_TIMEOUT_MS)) { errMsg = "timeout(bytecount)"; return false; }
  if (byteCount != count * 2) { errMsg = "unexpected byte count"; return false; }
  uint8_t data[250]; // headroom for the Modbus-spec max of 125 registers (250 bytes) for REST reads
  if (byteCount > sizeof(data)) { errMsg = "response too large"; return false; }
  if (!mbReadExact(data, byteCount, MB_TIMEOUT_MS)) { errMsg = "timeout(data)"; return false; }

  for (uint16_t i = 0; i < count; i++) {
    regsOut[i] = (data[2 * i] << 8) | data[2 * i + 1];
  }
  return true;
}

// Reads `count` input registers (FC04) starting at `address` -- same framing
// as mbReadRegisters (FC03), separate function code. Added for the generic
// REST API so callers can reach input registers too, not just holding regs.
bool mbReadInputRegisters(uint16_t address, uint16_t count, uint16_t *regsOut, String &errMsg) {
  if (!modbusClient.connected()) { errMsg = "not connected"; return false; }
  if (count == 0) return true;

  uint8_t req[12];
  mbTransactionId++;
  req[0] = mbTransactionId >> 8; req[1] = mbTransactionId & 0xFF;
  req[2] = 0; req[3] = 0;
  req[4] = 0; req[5] = 6;
  req[6] = 1;
  req[7] = 0x04;
  req[8] = address >> 8; req[9] = address & 0xFF;
  req[10] = count >> 8;  req[11] = count & 0xFF;
  modbusClient.write(req, sizeof(req));

  uint8_t hdr[8];
  if (!mbReadExact(hdr, sizeof(hdr), MB_TIMEOUT_MS)) { errMsg = "timeout"; return false; }
  uint8_t fc = hdr[7];
  if (fc & 0x80) {
    uint8_t exc = 0;
    mbReadExact(&exc, 1, MB_TIMEOUT_MS);
    errMsg = "exception " + String(exc);
    return false;
  }

  uint8_t byteCount = 0;
  if (!mbReadExact(&byteCount, 1, MB_TIMEOUT_MS)) { errMsg = "timeout(bytecount)"; return false; }
  if (byteCount != count * 2) { errMsg = "unexpected byte count"; return false; }
  uint8_t data[250];
  if (byteCount > sizeof(data)) { errMsg = "response too large"; return false; }
  if (!mbReadExact(data, byteCount, MB_TIMEOUT_MS)) { errMsg = "timeout(data)"; return false; }

  for (uint16_t i = 0; i < count; i++) {
    regsOut[i] = (data[2 * i] << 8) | data[2 * i + 1];
  }
  return true;
}

// Writes a single coil (FC05).
bool mbWriteCoil(uint16_t address, bool value, String &errMsg) {
  if (!modbusClient.connected()) { errMsg = "not connected"; return false; }
  uint8_t req[12];
  mbTransactionId++;
  req[0] = mbTransactionId >> 8; req[1] = mbTransactionId & 0xFF;
  req[2] = 0; req[3] = 0;
  req[4] = 0; req[5] = 6;
  req[6] = 1;
  req[7] = 0x05;
  req[8] = address >> 8; req[9] = address & 0xFF;
  req[10] = value ? 0xFF : 0x00;
  req[11] = 0x00;
  modbusClient.write(req, sizeof(req));

  uint8_t hdr[8];
  if (!mbReadExact(hdr, sizeof(hdr), MB_TIMEOUT_MS)) { errMsg = "timeout"; return false; }
  uint8_t fc = hdr[7];
  if (fc & 0x80) {
    uint8_t exc = 0;
    mbReadExact(&exc, 1, MB_TIMEOUT_MS);
    errMsg = "exception " + String(exc);
    return false;
  }
  uint8_t rest[4];
  mbReadExact(rest, sizeof(rest), MB_TIMEOUT_MS); // echoed addr+value, discarded
  return true;
}

// Writes a single holding register (FC06).
bool mbWriteRegister(uint16_t address, uint16_t value, String &errMsg) {
  if (!modbusClient.connected()) { errMsg = "not connected"; return false; }
  uint8_t req[12];
  mbTransactionId++;
  req[0] = mbTransactionId >> 8; req[1] = mbTransactionId & 0xFF;
  req[2] = 0; req[3] = 0;
  req[4] = 0; req[5] = 6;
  req[6] = 1;
  req[7] = 0x06;
  req[8] = address >> 8; req[9] = address & 0xFF;
  req[10] = value >> 8;  req[11] = value & 0xFF;
  modbusClient.write(req, sizeof(req));

  uint8_t hdr[8];
  if (!mbReadExact(hdr, sizeof(hdr), MB_TIMEOUT_MS)) { errMsg = "timeout"; return false; }
  uint8_t fc = hdr[7];
  if (fc & 0x80) {
    uint8_t exc = 0;
    mbReadExact(&exc, 1, MB_TIMEOUT_MS);
    errMsg = "exception " + String(exc);
    return false;
  }
  uint8_t rest[4];
  mbReadExact(rest, sizeof(rest), MB_TIMEOUT_MS);
  return true;
}

// Writes multiple coils in one request (FC15). `values` holds `count`
// entries (0/1), max MAX_MULTI_COILS per call.
static const int MAX_MULTI_COILS = 128;
bool mbWriteMultipleCoils(uint16_t address, const uint8_t *values, uint16_t count, String &errMsg) {
  if (!modbusClient.connected()) { errMsg = "not connected"; return false; }
  if (count == 0 || count > MAX_MULTI_COILS) { errMsg = "count must be 1-" + String(MAX_MULTI_COILS); return false; }

  uint8_t byteCount = (count + 7) / 8;
  uint8_t coilBytes[MAX_MULTI_COILS / 8 + 1];
  memset(coilBytes, 0, sizeof(coilBytes));
  for (uint16_t i = 0; i < count; i++) if (values[i]) coilBytes[i / 8] |= (1 << (i % 8));

  uint8_t req[7 + 6 + (MAX_MULTI_COILS / 8 + 1)];
  uint16_t pduAfterFc = 2 + 2 + 1 + byteCount; // addr+qty+bytecount+data
  uint16_t mbapLen = 1 + 1 + pduAfterFc;       // unitId+fc+rest
  mbTransactionId++;
  int p = 0;
  req[p++] = mbTransactionId >> 8; req[p++] = mbTransactionId & 0xFF;
  req[p++] = 0; req[p++] = 0;
  req[p++] = mbapLen >> 8; req[p++] = mbapLen & 0xFF;
  req[p++] = 1;
  req[p++] = 0x0F;
  req[p++] = address >> 8; req[p++] = address & 0xFF;
  req[p++] = count >> 8;   req[p++] = count & 0xFF;
  req[p++] = byteCount;
  memcpy(req + p, coilBytes, byteCount); p += byteCount;
  modbusClient.write(req, p);

  uint8_t hdr[8];
  if (!mbReadExact(hdr, sizeof(hdr), MB_TIMEOUT_MS)) { errMsg = "timeout"; return false; }
  uint8_t fc = hdr[7];
  if (fc & 0x80) {
    uint8_t exc = 0;
    mbReadExact(&exc, 1, MB_TIMEOUT_MS);
    errMsg = "exception " + String(exc);
    return false;
  }
  uint8_t rest2[4];
  mbReadExact(rest2, sizeof(rest2), MB_TIMEOUT_MS); // echoed addr+qty, discarded
  return true;
}

// Writes multiple holding registers in one request (FC16). `values` holds
// `count` entries, max MAX_MULTI_REGS per call.
static const int MAX_MULTI_REGS = 64;
bool mbWriteMultipleRegisters(uint16_t address, const uint16_t *values, uint16_t count, String &errMsg) {
  if (!modbusClient.connected()) { errMsg = "not connected"; return false; }
  if (count == 0 || count > MAX_MULTI_REGS) { errMsg = "count must be 1-" + String(MAX_MULTI_REGS); return false; }

  uint8_t byteCount = count * 2;
  uint8_t req[7 + 6 + (MAX_MULTI_REGS * 2)];
  uint16_t pduAfterFc = 2 + 2 + 1 + byteCount;
  uint16_t mbapLen = 1 + 1 + pduAfterFc;
  mbTransactionId++;
  int p = 0;
  req[p++] = mbTransactionId >> 8; req[p++] = mbTransactionId & 0xFF;
  req[p++] = 0; req[p++] = 0;
  req[p++] = mbapLen >> 8; req[p++] = mbapLen & 0xFF;
  req[p++] = 1;
  req[p++] = 0x10;
  req[p++] = address >> 8; req[p++] = address & 0xFF;
  req[p++] = count >> 8;   req[p++] = count & 0xFF;
  req[p++] = byteCount;
  for (uint16_t i = 0; i < count; i++) { req[p++] = values[i] >> 8; req[p++] = values[i] & 0xFF; }
  modbusClient.write(req, p);

  uint8_t hdr[8];
  if (!mbReadExact(hdr, sizeof(hdr), MB_TIMEOUT_MS)) { errMsg = "timeout"; return false; }
  uint8_t fc = hdr[7];
  if (fc & 0x80) {
    uint8_t exc = 0;
    mbReadExact(&exc, 1, MB_TIMEOUT_MS);
    errMsg = "exception " + String(exc);
    return false;
  }
  uint8_t rest2[4];
  mbReadExact(rest2, sizeof(rest2), MB_TIMEOUT_MS);
  return true;
}

// Binary-search the largest N (1..desiredCount) for which reading N points
// starting at `address` succeeds -- same trick as the Python app, used to
// detect how many X/Y points actually exist (built-in I/O vs. expansion).
int mbDiscoverSpan(uint8_t functionCode, uint16_t address, int desiredCount) {
  int lo = 1, hi = desiredCount, best = 0;
  uint8_t bits[32];
  String err;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    bool ok = mbReadBits(functionCode, address, mid, bits, err);
    if (ok) { best = mid; lo = mid + 1; }
    else    { hi = mid - 1; }
  }
  return best;
}

// Public write helpers used by the web server handlers. They take the
// modbus mutex themselves so callers don't have to worry about it.
bool writeMByLabel(const String &label, bool value, String &errMsg) {
  int number = label.substring(1).toInt(); // "M3" -> 3
  uint16_t address = M_BASE + number;
  xSemaphoreTake(modbusMutex, portMAX_DELAY);
  bool ok = mbWriteCoil(address, value, errMsg);
  xSemaphoreGive(modbusMutex);
  return ok;
}

bool writeDByLabel(const String &label, uint16_t value, String &errMsg) {
  int number = label.substring(1).toInt(); // "D201" -> 201
  uint16_t address = D_BASE + number;
  xSemaphoreTake(modbusMutex, portMAX_DELAY);
  bool ok = mbWriteRegister(address, value, errMsg);
  xSemaphoreGive(modbusMutex);
  return ok;
}

// ---------------------------------------------------------------------
// One poll cycle -- reads X, Y, M, D and updates shared state.
// ---------------------------------------------------------------------
static void pollOnce() {
  String err;
  uint8_t rawBits[32];
  int8_t xState[XY_LABEL_COUNT], yState[XY_LABEL_COUNT];
  bool mState[M_COUNT];
  uint16_t dState[D_COUNT];
  String pollErrors = "";

  // X: read-only hardware input -> Discrete Inputs (FC02)
  if (g_xValidCount <= 0) {
    for (int i = 0; i < XY_LABEL_COUNT; i++) xState[i] = -2;
    if (g_xValidCount == 0) pollErrors += "X block: no X inputs readable at this address. ";
  } else {
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    bool ok = mbReadBits(0x02, X_BASE, g_xValidCount, rawBits, err);
    xSemaphoreGive(modbusMutex);
    if (!ok) {
      for (int i = 0; i < XY_LABEL_COUNT; i++) xState[i] = -2;
      pollErrors += "X block: " + err + ". ";
    } else {
      for (int i = 0; i < XY_LABEL_COUNT; i++)
        xState[i] = (XY_OFFSETS[i] < g_xValidCount) ? (int8_t)rawBits[XY_OFFSETS[i]] : -1;
    }
  }

  // Y: read-only output display -> Coils (FC01)
  if (g_yValidCount <= 0) {
    for (int i = 0; i < XY_LABEL_COUNT; i++) yState[i] = -2;
    if (g_yValidCount == 0) pollErrors += "Y block: no Y coils readable at this address. ";
  } else {
    xSemaphoreTake(modbusMutex, portMAX_DELAY);
    bool ok = mbReadBits(0x01, Y_BASE, g_yValidCount, rawBits, err);
    xSemaphoreGive(modbusMutex);
    if (!ok) {
      for (int i = 0; i < XY_LABEL_COUNT; i++) yState[i] = -2;
      pollErrors += "Y block: " + err + ". ";
    } else {
      for (int i = 0; i < XY_LABEL_COUNT; i++)
        yState[i] = (XY_OFFSETS[i] < g_yValidCount) ? (int8_t)rawBits[XY_OFFSETS[i]] : -1;
    }
  }

  // M: writable aux relays -> Coils (FC01)
  xSemaphoreTake(modbusMutex, portMAX_DELAY);
  bool mOk = mbReadBits(0x01, M_BASE + M_START, M_COUNT, rawBits, err);
  xSemaphoreGive(modbusMutex);
  if (mOk) {
    for (int i = 0; i < M_COUNT; i++) mState[i] = rawBits[i] != 0;
  } else {
    pollErrors += "M block: " + err + ". ";
  }

  // D: writable registers -> Holding registers (FC03)
  uint16_t dRaw[D_COUNT];
  xSemaphoreTake(modbusMutex, portMAX_DELAY);
  bool dOk = mbReadRegisters(D_BASE + D_START, D_COUNT, dRaw, err);
  xSemaphoreGive(modbusMutex);
  if (dOk) {
    for (int i = 0; i < D_COUNT; i++) dState[i] = dRaw[i];
  } else {
    pollErrors += "D block: " + err + ". ";
  }

  // Commit to shared state
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  memcpy(g_xState, xState, sizeof(xState));
  memcpy(g_yState, yState, sizeof(yState));
  if (mOk) { memcpy(g_mState, mState, sizeof(mState)); g_mValid = true; } else g_mValid = false;
  if (dOk) { memcpy(g_dState, dState, sizeof(dState)); g_dValid = true; } else g_dValid = false;
  g_pollStatus = pollErrors;

  // PLC -> app notify handshake (D216 by default)
  if (dOk) {
    int notifyIdx = NOTIFY_REGISTER - D_START;
    if (notifyIdx >= 0 && notifyIdx < D_COUNT) {
      int notifyVal = dState[notifyIdx];
      if (g_lastNotifyValue == 0 && notifyVal != 0) {
        memcpy(g_notifySnapshot, dState, sizeof(dState));
        g_notifySeq++;
        if (NOTIFY_CLEAR_AFTER_READ) {
          xSemaphoreGive(stateMutex); // don't hold state mutex during a socket write
          String ackErr;
          xSemaphoreTake(modbusMutex, portMAX_DELAY);
          mbWriteRegister(D_BASE + NOTIFY_REGISTER, 0, ackErr);
          xSemaphoreGive(modbusMutex);
          xSemaphoreTake(stateMutex, portMAX_DELAY);
        }
      }
      g_lastNotifyValue = notifyVal;
    }
  }
  xSemaphoreGive(stateMutex);
}

// ---------------------------------------------------------------------
// Background FreeRTOS task: owns the connect/discover/poll lifecycle.
// ---------------------------------------------------------------------
void modbusTask(void *pv) {
  for (;;) {
    if (g_disconnectRequested) {
      g_disconnectRequested = false;
      xSemaphoreTake(modbusMutex, portMAX_DELAY);
      mbDisconnect();
      xSemaphoreGive(modbusMutex);
      xSemaphoreTake(stateMutex, portMAX_DELAY);
      g_connected = false;
      g_statusText = "Disconnected";
      g_xValidCount = -1;
      g_yValidCount = -1;
      xSemaphoreGive(stateMutex);
    }

    if (g_connectRequested && WiFi.status() == WL_CONNECTED) {
      g_connectRequested = false;
      xSemaphoreTake(stateMutex, portMAX_DELAY);
      g_statusText = "Connecting...";
      xSemaphoreGive(stateMutex);

      xSemaphoreTake(modbusMutex, portMAX_DELAY);
      bool ok = mbConnect(g_plcIp, g_plcPort);
      xSemaphoreGive(modbusMutex);

      xSemaphoreTake(stateMutex, portMAX_DELAY);
      g_connected = ok;
      g_statusText = ok ? "Connected" : ("Could not connect to " + g_plcIp + ":" + String(g_plcPort));
      xSemaphoreGive(stateMutex);

      if (ok) {
        xSemaphoreTake(modbusMutex, portMAX_DELAY);
        int xCount = mbDiscoverSpan(0x02, X_BASE, XY_FULL_SPAN);
        int yCount = mbDiscoverSpan(0x01, Y_BASE, XY_FULL_SPAN);
        xSemaphoreGive(modbusMutex);

        xSemaphoreTake(stateMutex, portMAX_DELAY);
        g_xValidCount = xCount;
        g_yValidCount = yCount;
        g_pollStatus = "Detected " + String(xCount) + "/" + String(XY_FULL_SPAN) +
                        " X points and " + String(yCount) + "/" + String(XY_FULL_SPAN) +
                        " Y points readable at this address.";
        g_lastNotifyValue = -1;
        xSemaphoreGive(stateMutex);
      }
    }

    bool connected;
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    connected = g_connected && modbusClient.connected();
    xSemaphoreGive(stateMutex);

    if (connected) {
      pollOnce();
    } else if (g_connected && !modbusClient.connected()) {
      // socket dropped underneath us
      xSemaphoreTake(stateMutex, portMAX_DELAY);
      g_connected = false;
      g_statusText = "Connection lost";
      xSemaphoreGive(stateMutex);
    }

    vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
  }
}
