# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

ESP32 firmware (Arduino framework) that reads 4 capacitive soil-moisture sensors
(HW-380) and serves an Apple-styled web dashboard with live readings and a 7-day
history chart. Single-sketch project; the entire web UI is embedded as PROGMEM
string literals inside the `.ino`.

## Build / Flash / Monitor

Toolchain is `arduino-cli` + GNU Make (neither installed by default; on Windows:
`scoop install arduino-cli make`). The `Makefile` is at the repo root, the sketch
lives in `PlantsMonitor/`.

```bash
make deps              # once: install ESP32 core (esp32:esp32)
make secrets           # copy secrets.example.h -> secrets.h, then edit Wi-Fi
make ports             # find the COM port
make compile           # build only
make flash PORT=COM5   # build + upload
make monitor PORT=COM5 # serial monitor @ 115200
make go PORT=COM5      # flash then open serial
```

Override `FQBN` for non-generic boards (default `esp32:esp32:esp32`), e.g.
`make flash PORT=COM5 FQBN=esp32:esp32:esp32s3`. Arduino IDE works too (open the
`.ino`, install the ESP32 board package). There are no automated tests — this is
embedded firmware verified on hardware via the serial log and the web UI.

## Required setup before first flash

`PlantsMonitor/secrets.h` is git-ignored and **must exist** for the sketch to
compile (`#include "secrets.h"` defines `WIFI_SSID` / `WIFI_PASSWORD`). Create it
from `secrets.example.h` (or `make secrets`). Never commit `secrets.h`.

## Architecture

Everything is in `PlantsMonitor/PlantsMonitor.ino` (~750 lines), organized top to
bottom: config → NVS persistence → sensor reads → history logic → JSON API →
embedded HTML → HTTP handlers → `setup()`/`loop()`. Key flows:

- **Sampling loop.** `loop()` is non-blocking and time-sliced via `millis()`:
  `server.handleClient()` every iteration, `sampleTick()` every
  `SAMPLE_INTERVAL_MS` (30 s), NVS flush every `PERSIST_INTERVAL_MS` (10 min),
  Wi-Fi reconnect check every 30 s. `readSensors()` averages 16 ADC samples per
  pin and maps raw→percent.

- **History buckets.** 7 days of 6-hour averages = `NUM_BUCKETS` (28) finalized
  buckets kept in `PersistData`. A bucket id is `epoch / BUCKET_SECONDS`; when the
  current id changes, `pushHistoryBucket()` finalizes the running average and
  shifts the ring (oldest dropped). History only accumulates **after NTP sync**
  (`timeSynced`, epoch > 2020) so buckets align to wall-clock 6-hour boundaries.

- **Persistence (NVS / Preferences).** Two blobs in the `"plants"` namespace, each
  guarded by a magic constant: `"data"` (`PersistData` — history + running
  accumulators, magic `PLNT`) and `"calib"` (`CalibData` — per-sensor air/water,
  magic `CALB`). Both survive reboot. `loadPersist()` calls `prefs.begin()`; it
  must run before `loadCalib()` in `setup()`.

- **Calibration.** `AIR_VALUE[]` (dry → 0 %) / `WATER_VALUE[]` (wet → 100 %) are
  runtime globals with code defaults, overridden by NVS on boot. Editable live via
  `/calibrate` without reflashing; capacitive sensors read **higher raw when
  drier**, so `AIR_VALUE > WATER_VALUE`.

- **Web layer.** Synchronous `WebServer` on port 80 + mDNS (`plants.local`).
  Routes: `/` (dashboard), `/calibrate`, `GET/POST /api/calib`, `/api/data` (JSON
  built by hand-concatenated strings in `buildJson()` — no ArduinoJson). HTML/CSS/JS
  live in the `INDEX_HTML` and `CALIB_HTML` PROGMEM literals; Tailwind and Chart.js
  load from CDN, so the dashboard needs internet on the **viewing client**. Times
  are emitted as UTC epoch and localized in the browser.

## Conventions & gotchas

- **Sensor pins must be ADC1** (GPIO 32–39). ADC2 pins (e.g. GPIO 25) are unusable
  while Wi-Fi is active. Current pins: `{35, 32, 33, 34}`.
- Changing `NUM_SENSORS`, `HISTORY_DAYS`, or `BUCKET_HOURS` changes the size of the
  NVS structs; the magic-number check then invalidates old data and history resets
  on next boot (expected).
- When editing the embedded pages, the JS uses backticks freely inside the
  `R"rawliteral(...)rawliteral"` C++ raw strings — keep that delimiter intact.
- UI text and serial logs are in Russian; match that.
