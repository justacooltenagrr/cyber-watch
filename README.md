# Cyber Watch

An **ESP32-C3 Super Mini** + **SH1106 1.3" OLED** DIY smartwatch firmware paired with a native **Kotlin Android BLE Companion App** for real-time phone notifications and incoming call alerts.

---

## Repository Structure

```text
cyber-watch/
├── Final code/
│   └── cyber_watch/
│       ├── cyber_watch.ino      # ESP32-C3 smartwatch firmware
│       └── secrets.example.h    # Template for Wi-Fi credentials (copy to secrets.h)
├── cyberwatch_companion/        # Android Studio (Kotlin) BLE companion app
│   ├── app/
│   ├── build.gradle
│   ├── settings.gradle
│   └── README.md                # Detailed Android build & setup instructions
├── LICENSE
└── README.md
```

---

## Firmware Features (`Final code/cyber_watch/cyber_watch.ino`)

- **Wi-Fi NTP Sync + Internal RTC:** Connects to Wi-Fi at boot to sync time via NTP (`time.google.com`, `pool.ntp.org`, `time.cloudflare.com`), then shuts the Wi-Fi radio completely off to conserve battery while the ESP32 internal RTC (`time.h`) keeps time.
- **5 Switchable Watch Faces:** Cycle on the clock face with `UP` / `DOWN` (persisted in NVS flash via `Preferences`):
  - `BLOCKY` (with odometer-style digit slide animation)
  - `OUTLINE`
  - `CIRCUIT`
  - `SYSTEM`
  - `GLITCH`
- **Self-Contained Pixel Font:** Built-in 5×7 / 3×7 dot-matrix glyphs with no external font headers required.
- **CRT Sleep & Instant Wake:** CRT power-off animation when entering sleep; wakes straight back to the clock face. Configurable timeout (`10s`, `20s`, `30s`, `60s`, `120s`, `Never`).
- **Menu Apps:**
  - **Stopwatch** (`MM:SS.cc`)
  - **Timer** (configurable countdown)
  - **Alarm** (persisted hour/minute & enable toggle)
  - **Calendar**
  - **Notifications** (up to 8 stored notifications, 5-second auto-popup, word-wrapped scrollable detail view)
  - **WiFi Analyzer** (on-demand scan; Wi-Fi radio turns OFF immediately when exiting)
  - **BLE Scan** (on-demand nearby Bluetooth LE scanner; pauses GATT advertising during scan and resumes on exit)
  - **Set Time** (manual time adjustment)
  - **Settings** (12h/24h format, sleep timeout, Bluetooth radio toggle, clear notifications, alarm time)
  - **About**
- **Incoming Call Alerts:** Interrupts the active screen with caller name (`RING` / `ACTIVE` / `END`) over BLE.

---

## Hardware & Pinout

- **MCU:** ESP32-C3 Super Mini (`ESP32C3 Dev Module`)
- **Display:** 1.3" SH1106 128×64 I2C OLED
- **Buttons:** 4 tactile switches wired `GPIO → button → GND` (internal pull-ups enabled)
- **Optional:** Passive buzzer and resistor-divider battery voltage monitor

| Signal | GPIO | Notes |
| --- | --- | --- |
| `I2C_SDA` | `GPIO8` | SH1106 OLED SDA |
| `I2C_SCL` | `GPIO9` | SH1106 OLED SCL |
| `BTN_SELECT` | `GPIO5` | Select / confirm |
| `BTN_UP` | `GPIO6` | Up / cycle watch face |
| `BTN_DOWN` | `GPIO7` | Down / cycle watch face |
| `BTN_BACK` | `GPIO10` | Back / cancel |
| `BUZZER_PIN` | `GPIO4` | Set `USE_BUZZER 0` if omitted |
| `BATTERY_ADC_PIN` | `-1` | Set to ADC GPIO if voltage divider is wired |

---

## BLE GATT Protocol

The watch advertises as **`CyberWatch`** with a GATT server (`NOTIFY_SERVICE_UUID`) and two write characteristics:

| Item | UUID | Payload Format |
| --- | --- | --- |
| Service (`NOTIFY_SERVICE_UUID`) | `4fafc201-1fb5-459e-8fcc-c5c9c331914b` | — |
| Notifications (`NOTIF_CHAR_UUID`) | `beb5483e-36e1-4688-b7f5-ea07361b26a8` | `app\|title\|text` |
| Calls (`CALL_CHAR_UUID`) | `0a3b6c9e-9d7a-4b0a-8c1e-6a2f9b3d7e11` | `RING\|caller`, `ACTIVE\|caller`, `END\|` |

---

## Getting Started

### 1. Flash the ESP32-C3 Firmware

1. Install **Arduino IDE** and the **ESP32 board package (`>= 3.0`)**.
2. Install the required libraries from Arduino Library Manager:
   - `Adafruit GFX Library`
   - `Adafruit SH110X`
3. Copy `Final code/cyber_watch/secrets.example.h` to `Final code/cyber_watch/secrets.h` and enter your Wi-Fi SSID and password (`secrets.h` is gitignored).
4. Adjust `GMT_OFFSET_SEC` / `DST_OFFSET_SEC` in `cyber_watch.ino` for your timezone if needed (default is IST `+5:30`).
5. Select **`ESP32C3 Dev Module`** and upload `Final code/cyber_watch/cyber_watch.ino`.

### 2. Build & Run the Android Companion App (`cyberwatch_companion/`)

1. Open `cyberwatch_companion/` in **Android Studio** (**File → New → Import Project**).
2. Let Gradle sync (`compileSdk 34`, `minSdk 26`, `targetSdk 34`, Java/Kotlin 17).
3. Install on your Android phone and follow the 3 in-app steps:
   1. Grant Bluetooth, phone state, call log, and notification permissions.
   2. Enable **Notification access** for *CyberWatch Companion* in system settings.
   3. Tap **Start watch connection** to launch `BleLinkService`.

See [`cyberwatch_companion/README.md`](cyberwatch_companion/README.md) for detailed Android architecture and troubleshooting notes.

---

## License

Licensed under the [MIT License](LICENSE).
