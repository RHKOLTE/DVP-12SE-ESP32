@echo off
REM ===========================================================
REM  test_dvp_esp32.bat
REM  Tests every endpoint on the DVP-12SE ESP32 Modbus gateway.
REM  Requires curl (built into Windows 10/11 by default).
REM
REM  Edit ESP and KEY below, then just double-click this file
REM  or run it from a Command Prompt.
REM ===========================================================

setlocal

set ESP=192.168.1.167
set KEY=123456420

REM Modbus addresses used below (matches the DVP-12SE map):
REM   M_BASE = 2048   (M0..M16)
REM   D_BASE = 4096   (D200 = 4296, D201 = 4297)
REM   X_BASE = 1024   (X0..X16, discrete inputs)

echo ===========================================================
echo  Device: %ESP%
echo ===========================================================
pause

echo.
echo --- Page shells (no key needed) ---
curl -s "http://%ESP%/"      -o nul -w "GET  /        -> %%{http_code}\n"
curl -s "http://%ESP%/config" -o nul -w "GET  /config  -> %%{http_code}\n"
pause

echo.
echo --- /data ---
curl -s "http://%ESP%/data?key=%KEY%"
echo.
pause

echo.
echo --- /connect (save only) ---
curl -s -X POST "http://%ESP%/connect" -d "key=%KEY%&ip=192.168.1.5&port=502&save_only=1"
echo.
pause

echo.
echo --- /connect (connect now) ---
curl -s -X POST "http://%ESP%/connect" -d "key=%KEY%&ip=192.168.1.5&port=502"
echo.
pause

echo.
echo Waiting 3 seconds for the connection attempt to complete...
timeout /t 3 /nobreak >nul

echo.
echo --- /api/status ---
curl -s "http://%ESP%/api/status?key=%KEY%"
pause
echo.

echo.
echo --- /write_m  (M3 = 1) ---
curl -s -X POST "http://%ESP%/write_m" -d "key=%KEY%&label=M3&value=1"
echo.
pause

echo.
echo --- /write_m  (M3 = 0) ---
curl -s -X POST "http://%ESP%/write_m" -d "key=%KEY%&label=M3&value=0"
echo.
pause

echo.
echo --- /write_d  (D201 = 1234) ---
curl -s -X POST "http://%ESP%/write_d" -d "key=%KEY%&label=D201&value=1234"
echo.
pause

echo.
echo --- /api/read  (8 coils at M_BASE=2048) ---
curl -s "http://%ESP%/api/read?key=%KEY%&type=coil&addr=2048&count=8"
echo.
pause

echo.
echo --- /api/read  (15 discrete inputs at X_BASE=1024) ---
curl -s "http://%ESP%/api/read?key=%KEY%&type=discrete&addr=1024&count=15"
echo.
pause

echo.
echo --- /api/read  (5 holding registers at D200=4296) ---
curl -s "http://%ESP%/api/read?key=%KEY%&type=holding&addr=4296&count=5"
echo.
pause

echo.
echo --- /api/read  (5 input registers at 0) ---
curl -s "http://%ESP%/api/read?key=%KEY%&type=input&addr=0&count=5"
echo.
pause

echo.
echo --- /api/write  (single coil ON at M0=2048) ---
curl -s -X POST "http://%ESP%/api/write" -d "key=%KEY%&type=coil&addr=2048&value=1"
echo.
pause

echo.
echo --- /api/write  (single holding register at D200=4296) ---
curl -s -X POST "http://%ESP%/api/write" -d "key=%KEY%&type=holding&addr=4296&value=1234"
echo.
pause

echo.
echo --- /api/write_multi  (3 coils at M0=2048) ---
curl -s -X POST "http://%ESP%/api/write_multi" -d "key=%KEY%&type=coil&addr=2048&values=1,0,1"
echo.
pause

echo.
echo --- /api/write_multi  (3 holding registers at D200=4296) ---
curl -s -X POST "http://%ESP%/api/write_multi" -d "key=%KEY%&type=holding&addr=4296&values=10,20,30"
echo.
pause

echo.
echo --- /api/data  (alias of /data) ---
curl -s "http://%ESP%/api/data?key=%KEY%"
echo.
pause

echo.
echo --- /api/write/m  (alias of /write_m) ---
curl -s -X POST "http://%ESP%/api/write/m" -d "key=%KEY%&label=M3&value=1"
echo.
pause

echo.
echo --- /api/write/d  (alias of /write_d) ---
curl -s -X POST "http://%ESP%/api/write/d" -d "key=%KEY%&label=D201&value=1234"
echo.
pause

echo.
echo --- Header-based auth (X-Device-Key) ---
curl -s -H "X-Device-Key: %KEY%" "http://%ESP%/api/status"
echo.
pause

echo.
echo --- Error cases (expected to fail) ---
echo Wrong key (expect 401):
curl -s -i "http://%ESP%/data?key=wrongkey" | findstr "HTTP"
echo Bad type (expect 400):
pause

curl -s "http://%ESP%/api/read?key=%KEY%&type=bogus&addr=0&count=1"
echo.
pause

echo.
echo ===========================================================
echo  Skipped destructive/disruptive endpoints by default:
echo    /disconnect
echo    /resetwifi          (erases saved Wi-Fi and reboots)
echo    /api/change_key     (changes the device key)
echo  Uncomment the matching lines at the bottom of this script
echo  if you want to run them too.
echo ===========================================================

REM --- Disconnect ---
REM curl -s -X POST "http://%ESP%/disconnect" -d "key=%KEY%"

REM --- Change device key ---
REM curl -s -X POST "http://%ESP%/api/change_key" -d "key=%KEY%&newkey=mynewkey123"

REM --- Reset Wi-Fi (reboots the device into setup mode) ---
REM curl -s -X POST "http://%ESP%/resetwifi" -d "key=%KEY%"

echo.
echo Done.
pause
endlocal