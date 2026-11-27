# CyberWatch Companion (Android)

Forwards phone notifications and call state to the CyberWatch ESP32-C3
sketch over BLE. Talks to the exact service/characteristics defined in
the watch firmware's `setupBleNotifyServer()`.

## 1. Import into Android Studio

1. Open Android Studio → **File → New → Import Project**, and pick this
   `cyberwatch_companion` folder. (It already has the Gradle files it
   needs -- `build.gradle`, `settings.gradle`, `app/build.gradle`,
   manifest, and the Kotlin sources under
   `app/src/main/java/com/cyberwatch/companion/`.)
2. Let Gradle sync. It will pull in AppCompat/Material/core-ktx, which
   is all this project depends on -- no extra BLE library needed, it's
   all built into the Android SDK.
3. You'll need a launcher icon for it to build cleanly -- either let
   Android Studio's "New Project" wizard generate a default
   `mipmap/ic_launcher` set for you (easiest: create a throwaway new
   project first, copy its `res/mipmap-*` folders in here), or delete
   the `android:icon` line in `AndroidManifest.xml` to use the system
   default.

## 2. What each file does

- **`BleLinkService.kt`** — the important one. A foreground `Service`
  that scans for a BLE peripheral advertising the watch's service UUID,
  connects, negotiates a bigger MTU (so notification text isn't
  truncated to 20 bytes), and exposes `writeNotification(...)`. It also
  registers a `PhoneStateListener` right there (since it's already
  always running) to catch ringing / answered / ended calls and write
  those to the call characteristic.
- **`NotifForwarderService.kt`** — a `NotificationListenerService` that
  fires whenever any app posts a notification. Pulls the app name,
  title, and text, and hands them to `BleLinkService.instance`.
- **`MainActivity.kt`** — three buttons: request runtime permissions,
  open the system "Notification access" screen (this one can't be a
  normal permission dialog), and start the foreground service.

## 3. First run, in order

1. Install and open the app.
2. Tap **"1. Grant Bluetooth / call permissions"** and accept the
   prompts (Bluetooth scan/connect, phone state, call log).
3. Tap **"2. Grant notification access"** — this jumps to
   Settings → Notification access. Find "CyberWatch Companion" in the
   list and switch it on. Android will warn you this lets the app read
   your notifications; that's expected, it's the whole point.
4. Make sure the watch is powered on (BLE advertises continuously once
   it boots).
5. Tap **"3. Start watch connection"**. You'll get a persistent
   low-priority notification ("Watching for notifications & calls")
   confirming the foreground service is alive. Check `adb logcat -s
   BleLinkService` if you want to watch the connect/scan/MTU sequence
   as it happens.
6. Trigger a test notification (e.g. send yourself a WhatsApp/Telegram
   message) and it should show up on the watch within a second or two.
   Call a phone that has this installed to test `RING` → `ACTIVE` →
   `END`.

## 4. Known rough edges (things you'll probably want to improve)

- **Background reliability.** Android is aggressive about killing
  background work on some OEM skins (Samsung, Xiaomi, etc.) even for
  foreground services. If the watch stops getting notifications after
  a while, check that battery optimization is disabled for this app
  (Settings → Apps → CyberWatch Companion → Battery → Unrestricted).
- **Reconnection.** `BleLinkService` retries every 4 seconds if
  disconnected or if Bluetooth was off when it tried to connect. If the
  watch reboots (which clears its BLE state) the phone should
  reconnect automatically once it's advertising again.
- **No answer/decline from the watch.** The current wire protocol is
  one-directional (phone → watch). To let the watch dismiss/silence a
  call on the phone, add a `NOTIFY`-capable characteristic on the watch
  side that the phone subscribes to, and have `handleCallScreen()` in
  the sketch write to it on dismiss.
- **Multiple simultaneous watches / re-pairing.** This scans by service
  UUID and connects to the first match — fine for one watch, would need
  a device picker if you ever want to support more than one.
