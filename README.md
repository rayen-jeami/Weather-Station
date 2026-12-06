# ESP32 Smart Weather Station

A low-power weather station built on an ESP32. It measures temperature, humidity, light and rain, sends alerts to Telegram and serves a live web dashboard on the local network.

## Features
- Temperature from two sensors (DHT11 and LM35), humidity, light level and rain detection
- Rain check that needs several readings in a row, to avoid false alarms
- Telegram bot: rain alerts, `/status`, `/link`, and a daily summary at 20:00
- Web dashboard (phone friendly) with run, camp and laundry advice
- Dashboard link sent automatically at 08:00 and 20:00
- Deep sleep between readings. The RTC wakes the board on half-hour boundaries (30 minute fallback if the RTC is missing)

## Hardware
| Part | Role |
|---|---|
| ESP32 WROOM, 38-pin dev board | Brain, WiFi, deep sleep |
| DHT11 | Temperature and humidity |
| LM35 | Second temperature reading |
| LDR + resistor | Light level (voltage divider) |
| DS1302 RTC module | Real time clock |
| Water / rain sensor | Rain detection |
| Breadboard 830 points + jumper wires | Wiring, no soldering |

## Wiring
| Signal | ESP32 pin |
|---|---|
| DHT11 data | GPIO13 |
| LDR divider middle point | GPIO35 |
| LM35 output | GPIO36 (VP) |
| RTC CLK / DAT / RST | GPIO27 / GPIO26 / GPIO33 |
| Water sensor signal | GPIO32 |
| Water sensor power | GPIO25 |

Notes:
- LDR divider: 3V3 -> resistor -> GPIO35 -> LDR -> GND.
- The LM35 needs 5V on its supply pin. Its output stays under 1 V, which is safe for the ESP32.
- ESP32 GPIO pins are **not** 5V tolerant.
- Double-check the LM35 pin order before powering it. Wrong polarity makes it hot.

## Libraries (Arduino IDE, Library Manager)
- DHT sensor library (Adafruit) and Adafruit Unified Sensor
- UniversalTelegramBot (Brian Lough)
- ArduinoJson (6.x)
- Rtc by Michael C. Miller (DS1302)
- Board package: **esp32** by Espressif Systems. Board: ESP32 Dev Module.

## Setup
1. Create a Telegram bot with **@BotFather** and copy the token.
2. Get your chat ID from **@userinfobot** (digits only).
3. Copy `secrets.example.h` to `secrets.h` and fill in WiFi, token and chat ID. Never commit `secrets.h`.
4. Open `ESP32_Weather_Station.ino`, select the board and port, and upload.
5. If the clock time is wrong, set `FORCE_SET_TIME = true` for one upload, then back to `false`.

## Telegram commands
| Command | What it does |
|---|---|
| `/status` or `/start` | Sends the current readings |
| `/link` | Sends the dashboard link |

Only the chat ID in `secrets.h` is answered. Messages from other chats are ignored.

## Calibration
Read the water sensor value dry and wet on the serial monitor (115200 baud), then set `WET_THRESHOLD` between the two. If the value goes down when wet, set `RAIN_WET_WHEN_HIGH = false`.

## Power behavior
After waking, the board stays awake for `AWAKE_TIME_MS` (so you can open the dashboard and test Telegram), then goes back to deep sleep. The dashboard works only while the board is awake.

## Security
This repository contains no credentials. Keep `secrets.h` private. If a token was ever published, revoke it in @BotFather and create a new one.
