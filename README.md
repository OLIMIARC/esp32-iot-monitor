# ESP32 IoT Monitor — MQTT + Live Web Dashboard

An ESP32 reads temperature, humidity and ambient light, publishes them as JSON over MQTT, and takes remote commands to drive a relay. A browser dashboard shows the readings live and controls the device from anywhere.

- **▶ Device simulation:** https://wokwi.com/projects/483765763000096769
- **📊 Live dashboard:** https://olimiarc.github.io/esp32-iot-monitor/

![Live dashboard](dashboard-screenshot.jpg)

Start the simulation, open the dashboard, and the readings stream in within seconds. Change the DHT22 temperature in the simulator and watch the chart move. Click **On / Off / Auto** on the dashboard and watch the relay switch in the simulator.

## Architecture

```
DHT22, LDR ──► ESP32 ──Wi-Fi/MQTT──► Broker (HiveMQ) ◄──WebSocket── Web dashboard
Relay      ◄──        ◄── commands ──                  ── commands ──►  (mqtt.js, Chart.js)
```

| Topic | Direction | Content |
|---|---|---|
| `iruga/<device>/telemetry` | device → | `{"temperature":27,"humidity":60,"light":75,"relay":false,"rssi":-85,"uptime":6,"seq":1}` |
| `iruga/<device>/state` | device → (retained) | `{"relay":false,"mode":"auto","threshold":30,"interval":5}` |
| `iruga/<device>/status` | device → (retained, LWT) | `online` / `offline` |
| `iruga/<device>/cmd` | → device | `{"relay":"on"}`, `{"threshold":28.5}`, `{"interval":10}` |

## Firmware features

- **Non-blocking connectivity.** Wi-Fi and MQTT reconnect from the main loop with exponential back-off (1 s → 30 s), so a dropped network never freezes the device.
- **Last Will & Testament.** The broker publishes `offline` automatically if the device loses power or connection.
- **Retained state.** A dashboard opened at any time immediately shows the current relay mode and settings.
- **Remote configuration.** Relay mode, auto threshold and publish interval are all changed over MQTT, with input validation.
- **Auto mode with hysteresis.** The relay follows a temperature threshold with a 1 °C band. If the sensor fails, the relay drops to OFF (fail-safe).
- **Diagnostics in every message:** RSSI, uptime and a sequence number for spotting dropped packets.

## Dashboard features

- Live cards for temperature, humidity, light and relay state
- Rolling 60-point chart with dual axes
- Device online/offline indicator driven by the LWT topic
- Relay control (Auto / On / Off), threshold and interval settings
- One static HTML file with no backend, hosted on GitHub Pages
- `?device=<id>` in the URL points it at a different device

## Hardware

| Part | ESP32 pin |
|---|---|
| DHT22 | GPIO 15 |
| LDR module (analog out) | GPIO 34 |
| Relay module | GPIO 26 |
| Status LED (MQTT connected) | GPIO 2 (onboard) |

## Build

**Firmware:** open `firmware/sketch.ino` in Arduino IDE with the ESP32 board package. Install **PubSubClient**, **ArduinoJson** (v7) and **DHT sensor library for ESPx**. Set `WIFI_SSID`, `WIFI_PASS` and a unique `DEVICE_ID`, then upload.

**Dashboard:** open `index.html` in any browser, or visit the GitHub Pages link.

> The demo uses HiveMQ's free public broker, so anyone who knows the topic can read or publish to it. For production, switch to a private broker with TLS and username/password auth (HiveMQ Cloud, EMQX or Mosquitto). The firmware only needs the host, port and credentials changed.

## Author

**Olimi Archangel**, embedded systems engineer and founder of [IRUGA](https://github.com/OLIMIARC/iruga).
