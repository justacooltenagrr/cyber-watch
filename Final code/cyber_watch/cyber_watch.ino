/* =====================================================================
   CYBER WATCH  —  ESP32-C3 Super Mini + SH1106 1.3" OLED
   -----------------------------------------------------------------
   Features:
     - Boot screen shows the "CYBER WATCH" title + loading bar
     - WiFi connect -> NTP time sync -> WiFi OFF (saves battery)
     - Uses ESP32's internal RTC (time.h / settimeofday) to keep time
     - 4 buttons: SELECT / UP / DOWN / BACK
     - Menu: Stopwatch, Timer, Alarm, Calendar, Set Time, Settings, About
     - Digit slide (odometer-style) animation on the clock face
     - CRT power-off style animation when the watch goes to sleep.
       Waking up is instant (no animation) and drops straight back
       into the clock face.
     - Settings: 12h/24h format (AM/PM shown in 12h mode), screen sleep timeout
     - 5 watch faces: Blocky, Outline, Circuit, System, Glitch
     - WiFi Analyzer: scans nearby WiFi networks (SSID + signal strength).
       WiFi radio is OFF the rest of the time -- it's only switched on
       right when you open this screen, and switched back off the moment
       you press BACK to leave it.
     - BLE Scan: scans for nearby Bluetooth LE devices (name/address +
       signal strength). Same power rule as WiFi: the BLE radio only
       turns on while this screen is open and is fully deinitialized
       when you leave it.
     - Settings > Bluetooth: ON/OFF toggle for the watch's BLE radio
       (the phone-connect radio used for notifications & calls -- not
       the separate BLE Scan feature above). Turning it OFF fully
       deinits the BLE stack to save power; the phone won't be able to
       reach the watch again until it's switched back ON. Persisted
       across reboots.
     - Settings > Clear Notifs: wipes the whole notification list/badge
       in one tap.
     - Incoming calls show the caller name your phone app sends over
       BLE (see the "RING|<name>" protocol note above CallCharCallbacks
       below) -- falls back to "Unknown" if no name was sent.
     - Notification detail view: body text is word-wrapped and, if it's
       longer than fits on screen, scrollable with UP/DOWN (a small
       arrow indicator on the right edge shows when there's more above
       or below).
     - Clock / Stopwatch / Timer / Alarm digits are drawn with a
       self-contained chunky "8-bit" pixel/dot-matrix font (see the
       PIXEL DIGIT FONT section below) instead of an external custom
       font file. This was swapped in because the sketch previously
       depended on two compiled custom-font headers
       (SquareOneBoldBig40pt7b.h / SquareOneBoldSmall26pt7b.h) that
       were not included with the sketch, which is what made the
       clock face render as garbled/scrambled glyphs. The new font
       is defined entirely in this .ino, so there is nothing extra
       to source or drop into the sketch folder, and it can never
       go out of sync again. Two sizes are used:
         block = 3 -> big digits: clock HH:MM:SS, timer, alarm set
         block = 2 -> small digits: stopwatch MM:SS.cc

   REQUIRED LIBRARIES (Arduino Library Manager):
     - Adafruit GFX Library
     - Adafruit SH110X
     (WiFi, BLE (BLEDevice), time.h and Preferences are already bundled
      with the ESP32 board package -- no separate install needed. BLE
      needs ESP32 board package >= 3.0 for the ESP32-C3.)

   BOARD:  "ESP32C3 Dev Module" (or your Super Mini's matching entry)

   Wiring (edit the #defines below to match your actual wiring):
     OLED SDA -> GPIO8      OLED SCL -> GPIO9
     BTN_SELECT -> GPIO5    BTN_UP   -> GPIO6
     BTN_DOWN   -> GPIO7    BTN_BACK -> GPIO10
     (Buzzer, optional)     BUZZER   -> GPIO4
   All buttons are wired: GPIO -> button -> GND  (internal pull-ups used)

   NOTE ON THE BATTERY BAR:
     There's now a hollow battery bar between the date and the clock. It
     reads from getBatteryPercent(), which needs a real ADC pin wired to
     a voltage divider off the battery to mean anything -- yours isn't
     wired yet, so it just shows full (100%) as a safe placeholder. Once
     you wire a divider, set BATTERY_ADC_PIN below to that GPIO and tune
     BATTERY_DIVIDER_RATIO / BATTERY_FULL_VOLTS / BATTERY_EMPTY_VOLTS to
     match your actual resistors and cell -- or tell me the pin + ratio
     and I'll fill them in for you.

   NOTE ON PIXEL FONT SIZE:
     The pixel font's size is just the "block" parameter passed to
     drawPixelGlyph/drawPixelString -- each glyph is a 5x7 (or 3x7 for
     ':' and '.') grid of blockxblock squares. Bump the block size for
     a given screen (e.g. the block=3 used for the clock) up to 4 or 5
     if you want it bigger, just check drawClock()'s totalW still fits
     within SCREEN_W (128) first.
   ===================================================================== */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>
#include <WiFi.h>
#include <time.h>
#include <Preferences.h>
#include <math.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include "esp_sleep.h"
#include "esp_bt.h"

#ifndef SH110X_DISPLAYOFF
#define SH110X_DISPLAYOFF 0xAE
#endif
#ifndef SH110X_DISPLAYON
#define SH110X_DISPLAYON 0xAF
#endif

// Forward declarations -- Arduino auto-inserts function prototypes right
// after the includes, before these structs are actually defined further
// down. A reference parameter only needs the type to be known (not fully
// defined) at that point, so declaring them here up front fixes it.
struct Tickle;
struct Button;
void wakeFromSleep();
void enterSleep();

// ===================== USER CONFIG =====================
#if __has_include("secrets.h")
#include "secrets.h"
#else
#define WIFI_SSID       "YOUR_WIFI_SSID"
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"
#endif
const char *NTP_SERVER   = "pool.ntp.org";
long        GMT_OFFSET_SEC = 5 * 3600 + 1800;   // e.g. IST = +5:30. Change for your timezone.
int         DST_OFFSET_SEC = 0;

// ===================== PIN CONFIG =====================
#define I2C_SDA     8
#define I2C_SCL     9
#define BTN_SELECT  5
#define BTN_UP      6
#define BTN_DOWN    7
#define BTN_BACK    10
#define BUZZER_PIN  4
#define USE_BUZZER  1     // set to 0 if you did not wire a buzzer

#define SCREEN_W 128
#define SCREEN_H 64

// ===================== BATTERY (OPTIONAL) =====================
// Set this to the ADC-capable GPIO your battery divider is wired to.
// Leave it at -1 until you actually wire one up -- see the note above.
#define BATTERY_ADC_PIN     -1
// Only used once BATTERY_ADC_PIN >= 0 -- tune these to match your
// actual divider resistors and cell.
const float BATTERY_DIVIDER_RATIO = 2.0f;   // (R1+R2)/R2
const float BATTERY_ADC_VREF      = 3.3f;   // ESP32-C3 ADC reference
const float BATTERY_FULL_VOLTS    = 4.2f;   // typical single-cell LiPo, full
const float BATTERY_EMPTY_VOLTS   = 3.3f;   // typical single-cell LiPo, empty

// Returns 0-100, or -1 if no battery ADC pin has been configured yet.
int getBatteryPercent() {
#if BATTERY_ADC_PIN >= 0
  int raw = analogRead(BATTERY_ADC_PIN);
  float vAdc = (raw / 4095.0f) * BATTERY_ADC_VREF;
  float vBatt = vAdc * BATTERY_DIVIDER_RATIO;
  float pct = (vBatt - BATTERY_EMPTY_VOLTS) / (BATTERY_FULL_VOLTS - BATTERY_EMPTY_VOLTS) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return (int)pct;
#else
  return -1; // not wired yet
#endif
}

Adafruit_SH1106G display(SCREEN_W, SCREEN_H, &Wire, -1);
Preferences prefs;

// Forward declaration -- needed because this has a default argument and
// is used (in drawBootFrame) before its real definition further down;
// Arduino's auto-prototype generator doesn't always catch that case.
void drawCentered(const char *txt, int y, int textSize = 1);

// Same reason as drawCentered above -- these gained a default argument
// (gap) and are used before their real definitions further down.
int pixelStringWidth(const char *s, int block, int gap = -1);
void drawPixelString(const char *s, int x, int y, int block, uint16_t color, int gap = -1);

// ===================== APP STATE =====================
enum AppState {
  ST_BOOT, ST_CLOCK, ST_MENU, ST_STOPWATCH, ST_TIMER,
  ST_ALARM_SET, ST_ALARM_RING, ST_CALENDAR, ST_SETTIME,
  ST_SETTINGS, ST_ABOUT, ST_SLEEP, ST_WIFI_ANALYZER, ST_BLE_SCAN,
  ST_WIFI_DETAIL, ST_NOTIFICATIONS, ST_NOTIF_DETAIL, ST_CALL,
  ST_NOTIF_POPUP, ST_BLE_DETAIL
};
AppState state = ST_BOOT;

// ---- persisted settings ----
bool format24h        = true;
int  sleepTimeoutIdx  = 2;                 // default 30s
const long  sleepTimeouts[]      = {10000, 20000, 30000, 60000, 120000, 0}; // 0 = never
const char *sleepTimeoutLabels[] = {"10s", "20s", "30s", "60s", "120s", "Never"};
const int   sleepTimeoutCount    = 6;

bool alarmEnabled   = false;
int  alarmHour      = 7;
int  alarmMinute    = 0;
int  lastAlarmFireMinute = -1;

// ---- watch faces ----
// Cycle faces on the clock screen with UP / DOWN. Selection is saved to
// flash so it survives a reboot. See the "WATCH FACES" section below for
// each face's drawing code.
int watchFaceIndex = 0;
const int WATCH_FACE_COUNT = 5;
const char *watchFaceNames[WATCH_FACE_COUNT] = {
  "BLOCKY", "OUTLINE", "CIRCUIT", "SYSTEM", "GLITCH"
};
unsigned long faceNameShowUntil = 0; // brief on-screen label after switching

// ---- menu ----
const char *menuItems[] = {"Stopwatch", "Timer", "Alarm", "Calendar", "Notifications", "WiFi Analyzer", "BLE Scan", "Set Time", "Settings", "About"};
const int   menuCount   = 10;
int  menuIndex = 0;

// ---- buttons ----
struct Button { int pin; int lastReading; bool stableState; unsigned long lastChange; };
Button bSel  = {BTN_SELECT, HIGH, HIGH, 0};
Button bUp   = {BTN_UP,     HIGH, HIGH, 0};
Button bDown = {BTN_DOWN,   HIGH, HIGH, 0};
Button bBack = {BTN_BACK,   HIGH, HIGH, 0};
const unsigned long DEBOUNCE_MS = 40;

bool selPress = false, upPress = false, downPress = false, backPress = false; // one-shot edges

// ---- UP+DOWN hold easter egg ----
unsigned long comboHoldStart = 0; // 0 = not currently holding both
bool comboTriggered = false;      // latched once fired, until buttons are released
const unsigned long COMBO_HOLD_MS = 3000;

unsigned long lastActivity = 0;

// ---- WiFi analyzer ----
// WiFi stays fully OFF except while this screen is open (see
// enterWifiAnalyzer / exitWifiAnalyzer below).
#define WIFI_SCAN_MAX 15
struct WifiScanEntry { char ssid[33]; int32_t rssi; int32_t channel; char bssid[18]; int32_t encType; };
WifiScanEntry wifiResults[WIFI_SCAN_MAX];
int  wifiResultCount   = 0;
int  wifiScrollIdx     = 0;
bool wifiScanInFlight  = false;

// ---- BLE scan ----
// BLE scanning (central role) borrows the same always-on BLE radio
// used by the notifications/calls peripheral below -- see the note
// above enterBleScan().
#define BLE_SCAN_MAX 15
#define BLE_SCAN_SECONDS 3
struct BleScanEntry { char name[24]; char address[18]; int rssi; };
BleScanEntry bleResults[BLE_SCAN_MAX];
int  bleResultCount = 0;
int  bleScrollIdx   = 0;
bool bleNeedsScan   = false; // set true on entry / rescan request, consumed in handleBleScan()

// ---- Notifications & calls (BLE peripheral / GATT server) ----
// Unlike WiFi and the BLE scanner above, this stays running all the
// time -- BLE has to be advertising/connectable continuously for a
// phone to be able to push you a notification or an incoming-call
// alert in real time. See setupBleNotifyServer() for the exact
// service/characteristic UUIDs and wire format your companion Android
// app needs to write to.
#define MAX_NOTIFICATIONS 8
struct NotifEntry { char app[16]; char title[28]; char text[48]; };
NotifEntry notifications[MAX_NOTIFICATIONS];
int  notifCount    = 0;   // how many slots are currently filled (ring buffer, newest at index 0)
int  notifUnread   = 0;   // shown as a badge on the clock face
int  notifScrollIdx = 0;
unsigned long notifPopupUntil = 0; // millis() deadline; drives the 5s auto popup on new notifications

struct CallInfo { char name[28]; bool ringing; bool active; };
CallInfo currentCall = {"", false, false};

BLEAdvertising *bleAdvertising = nullptr;
bool bleEnabled = true; // Settings > Bluetooth -- toggling this fully starts/stops the
                         // BLE radio (advertising + GATT server), so phone connect/
                         // notifications/calls only work while this is ON.

// ---- notification detail scroll (word-wrapped body, scrolled with UP/DOWN) ----
#define NOTIF_DETAIL_MAX_LINES 10
char notifDetailLines[NOTIF_DETAIL_MAX_LINES][22];
int  notifDetailLineCount = 0;
int  notifDetailScrollTop = 0;
const int NOTIF_DETAIL_VISIBLE_LINES = 3;

// =====================================================================
//  PIXEL DIGIT FONT -- a small, self-contained "8-bit" dot-matrix font
//  for the characters the clock/timer/stopwatch/alarm screens actually
//  need: '0'-'9', ':' and '.'. Each glyph is a grid of rows (7 rows tall;
//  5 columns wide for digits, 3 columns wide for ':' and '.') where each
//  set bit is drawn as one blockxblock filled square. This replaces the
//  old external custom-font files (which weren't shipped with the sketch
//  and were rendering as scrambled glyphs) with something that always
//  compiles and always looks the same, at any size, on any hardware.
// =====================================================================
const uint8_t PIXEL_DIGITS[10][7] = {
  { 0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110 }, // 0
  { 0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110 }, // 1
  { 0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111 }, // 2
  { 0b11111, 0b00010, 0b00100, 0b00010, 0b00001, 0b10001, 0b01110 }, // 3
  { 0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010 }, // 4
  { 0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110 }, // 5
  { 0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110 }, // 6
  { 0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000 }, // 7
  { 0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110 }, // 8
  { 0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100 }, // 9
};
const uint8_t PIXEL_COLON[7] = { 0b000, 0b000, 0b010, 0b000, 0b010, 0b000, 0b000 };
const uint8_t PIXEL_DOT[7]   = { 0b000, 0b000, 0b000, 0b000, 0b000, 0b000, 0b010 };

// Width (in grid columns) of a glyph -- 5 for digits, 3 for ':' and '.'.
int pixelGlyphWidth(char c) {
  return (c == ':' || c == '.') ? 3 : 5;
}

// Height (in px) of any glyph at a given block size -- always 7 rows tall.
int pixelGlyphHeight(int block) {
  return 7 * block;
}

// Draws a single glyph with its top-left corner at (x, y).
void drawPixelGlyph(char c, int x, int y, int block, uint16_t color) {
  const uint8_t *rows;
  int w = pixelGlyphWidth(c);
  if (c == ':')      rows = PIXEL_COLON;
  else if (c == '.') rows = PIXEL_DOT;
  else if (c >= '0' && c <= '9') rows = PIXEL_DIGITS[c - '0'];
  else return;

  for (int row = 0; row < 7; row++) {
    uint8_t bits = rows[row];
    for (int col = 0; col < w; col++) {
      int bit = w - 1 - col; // MSB = leftmost column
      if (bits & (1 << bit)) {
        display.fillRect(x + col * block, y + row * block, block, block, color);
      }
    }
  }
}

// Same as drawPixelGlyph, but only the portion of the glyph that falls
// within the half-open range [clipTop, clipBottom) in screen y-coordinates
// drawn. Used by the slide animation so a digit scrolling through its
// cell gets cut off cleanly at the cell edges instead of spilling out
// and overlapping whatever is sliding in behind it.
void drawPixelGlyphClipped(char c, int x, int y, int block, uint16_t color, int clipTop, int clipBottom) {
  const uint8_t *rows;
  int w = pixelGlyphWidth(c);
  if (c == ':')      rows = PIXEL_COLON;
  else if (c == '.') rows = PIXEL_DOT;
  else if (c >= '0' && c <= '9') rows = PIXEL_DIGITS[c - '0'];
  else return;

  for (int row = 0; row < 7; row++) {
    uint8_t bits = rows[row];
    int blockTop = y + row * block;
    int blockBot = blockTop + block;
    int top = blockTop > clipTop ? blockTop : clipTop;
    int bot = blockBot < clipBottom ? blockBot : clipBottom;
    if (bot <= top) continue; // this row of the glyph is entirely clipped away
    for (int col = 0; col < w; col++) {
      int bit = w - 1 - col; // MSB = leftmost column
      if (bits & (1 << bit)) {
        display.fillRect(x + col * block, top, block, bot - top, color);
      }
    }
  }
}

// Total pixel width of a string drawn with drawPixelString. `gap` is the
// pixel gap inserted between glyphs (none before the first or after the
// last); pass -1 (the default) to use one block of gap, same as before.
int pixelStringWidth(const char *s, int block, int gap) {
  if (gap < 0) gap = block;
  int w = 0;
  bool first = true;
  for (const char *p = s; *p; p++) {
    if (!first) w += gap;
    w += pixelGlyphWidth(*p) * block;
    first = false;
  }
  return w;
}

// Draws a whole string left-to-right, top-left corner starting at (x, y).
// `gap` is the pixel gap between glyphs; pass -1 (the default) to use one
// block of gap, same as before.
void drawPixelString(const char *s, int x, int y, int block, uint16_t color, int gap) {
  if (gap < 0) gap = block;
  int cx = x;
  bool first = true;
  for (const char *p = s; *p; p++) {
    if (!first) cx += gap;
    drawPixelGlyph(*p, cx, y, block, color);
    cx += pixelGlyphWidth(*p) * block;
    first = false;
  }
}

// ---- clock slide animation ----
// Each individual digit (not each 2-digit group) remembers its own
// previous value, so e.g. going from 21 to 22 only slides the "1"->"2"
// -- the tens digit, which didn't change, just stays put.
struct Tickle { int lastValue = -1; int prevValue = -1; unsigned long animStart = 0; };
Tickle tHourT, tHourO, tMinT, tMinO, tSecT, tSecO; // T = tens digit, O = ones digit
const unsigned long SLIDE_MS  = 180;

// Returns 0..1 progress (eased) for a slide animation given its animStart.
float slideProgress(const Tickle &t, unsigned long now) {
  unsigned long elapsed = now - t.animStart;
  if (elapsed >= SLIDE_MS) return 1.0f;
  float p = (float)elapsed / SLIDE_MS;
  return 1.0f - (1.0f - p) * (1.0f - p); // ease-out
}

// True while a digit's slide animation is still in progress.
bool slideActive(const Tickle &t, unsigned long now) {
  return (now - t.animStart) < SLIDE_MS;
}

// Updates a single digit's tracked value (arming a slide animation only if
// THIS digit changed) and draws it, top-left anchored at (x, topY), using
// the chunky pixel-block font at the given block size.
//
// The animation scrolls a full glyph-height strip (old digit stacked
// directly above the new one) upward through a fixed rowH-tall window at
// (x, topY). Both glyphs are clipped to that window, so the visible
// portion of the outgoing digit and the visible portion of the incoming
// digit are always two adjacent, non-overlapping bands that together
// exactly fill the window -- no double-exposure/smudging like a plain
// small vertical offset would give with digits this size.
void drawSlideDigit(int newDigit, Tickle &t, int x, int topY, int block, unsigned long now) {
  if (newDigit != t.lastValue) {
    if (t.lastValue >= 0) { t.prevValue = t.lastValue; t.animStart = now; }
    t.lastValue = newDigit;
  }

  char newC = '0' + newDigit;
  int rowH = pixelGlyphHeight(block);

  if (slideActive(t, now)) {
    char oldC = '0' + t.prevValue;
    float p = slideProgress(t, now);
    int offset = (int)(rowH * p); // 0 (just started) .. rowH (fully done)
    int oldY = topY - offset;            // old digit scrolls up and out
    int newY = topY + rowH - offset;     // new digit scrolls up into place
    drawPixelGlyphClipped(oldC, x, oldY, block, SH110X_WHITE, topY, topY + rowH);
    drawPixelGlyphClipped(newC, x, newY, block, SH110X_WHITE, topY, topY + rowH);
  } else {
    drawPixelGlyph(newC, x, topY, block, SH110X_WHITE);
  }
}

// Draws a 2-digit value as two independently-animated digits side by side.
// digitStepX is the x distance from the tens digit's origin to the ones
// digit's origin (i.e. one glyph width plus whatever gap you want between them).
void drawSlideGroup(int newVal, Tickle &tTens, Tickle &tOnes, int x, int digitStepX, int topY, int block, unsigned long now) {
  drawSlideDigit(newVal / 10, tTens, x, topY, block, now);
  drawSlideDigit(newVal % 10, tOnes, x + digitStepX, topY, block, now);
}

// ---- stopwatch ----
bool swRunning = false;
unsigned long swStartMillis = 0, swElapsed = 0;

// ---- timer ----
int  timerSetMin = 1, timerSetSec = 0;
unsigned long timerEndMillis = 0;
bool timerRunning = false;
bool timerRinging = false;

// ---- set-time editor ----
struct tm editTm;
int editField = 0; // 0 year,1 month,2 day,3 hour,4 min

// ---- calendar ----
int calMonth, calYear;
int calScrollRow = 0; // which row of the day-grid is scrolled to the top

// ---- settings submenu ----
int settingsIndex = 0;
const char *settingsItems[] = {"Time Format", "Sleep Timeout", "Bluetooth", "Clear Notifs", "Alarm Time"};
const int   settingsCount   = 5;
unsigned long settingsFlashUntil = 0; // brief "CLEARED" confirmation after clearing notifications

// =====================================================================
//  BUTTON HANDLING
// =====================================================================
bool updateButton(Button &b) {
  int reading = digitalRead(b.pin);
  bool pressedEdge = false;
  if (reading != b.lastReading) {
    b.lastChange = millis();
  }
  if ((millis() - b.lastChange) > DEBOUNCE_MS) {
    if (reading != b.stableState) {
      b.stableState = reading;
      if (b.stableState == LOW) pressedEdge = true; // active-low press
    }
  }
  b.lastReading = reading;
  return pressedEdge;
}

void pollButtons() {
  selPress  = updateButton(bSel);
  upPress   = updateButton(bUp);
  downPress = updateButton(bDown);
  backPress = updateButton(bBack);
  if (selPress || upPress || downPress || backPress) lastActivity = millis();
}

bool anyButtonHeld() {
  return digitalRead(BTN_SELECT) == LOW || digitalRead(BTN_UP) == LOW ||
         digitalRead(BTN_DOWN) == LOW || digitalRead(BTN_BACK) == LOW;
}

// =====================================================================
//  BUZZER HELPER
// =====================================================================
void beep(int ms = 60) {
#if USE_BUZZER
  digitalWrite(BUZZER_PIN, HIGH);
  delay(ms);
  digitalWrite(BUZZER_PIN, LOW);
#endif
}

// =====================================================================
//  EASTER EGG -- hold UP + DOWN together for 3 seconds, anywhere in the
//  UI, to run a fake "hacking" sequence that ends in ACCESS GRANTED.
//  This is a self-contained blocking animation (same style as
//  runBootSequence / crtSleepAnimation elsewhere in this sketch); it
//  restores the display to a blank screen when done, and the normal
//  screen for whatever state you were in redraws on the very next loop.
// =====================================================================
void runHackingEasterEgg() {
  const char *lines[] = {
    "> INIT BREACH...",
    "> BYPASS FIREWALL",
    "> DECRYPT KEYS...",
    "> INJECT PAYLOAD",
    "> ROOT ACCESS OK",
  };
  const int lineCount = 5;

  display.setTextColor(SH110X_WHITE);
  display.setFont(NULL);
  display.setTextSize(1);

  // Phase 1: lines "type in" one at a time, with a scrolling hex-noise
  // readout underneath for a bit of fake-terminal flavor.
  for (int i = 0; i < lineCount; i++) {
    display.clearDisplay();
    for (int j = 0; j <= i; j++) {
      display.setCursor(2, 2 + j * 11);
      display.print(lines[j]);
    }
    char hexBuf[21];
    for (int k = 0; k < 20; k++) hexBuf[k] = "0123456789ABCDEF"[random(16)];
    hexBuf[20] = '\0';
    display.setCursor(2, SCREEN_H - 9);
    display.print(hexBuf);
    display.display();
    beep(20);
    delay(320);
  }

  // Phase 2: brief static/glitch flicker
  for (int f = 0; f < 4; f++) {
    display.clearDisplay();
    for (int p = 0; p < 60; p++) {
      display.drawPixel(random(SCREEN_W), random(SCREEN_H), SH110X_WHITE);
    }
    display.display();
    delay(60);
  }

  // Phase 3: ACCESS GRANTED, boxed, with a confirming beep
  display.clearDisplay();
  display.drawRect(4, 4, SCREEN_W - 8, SCREEN_H - 8, SH110X_WHITE);
  drawCentered("ACCESS", 16, 2);
  drawCentered("GRANTED", 38, 2);
  display.display();
  beep(120);
  delay(8000); // hold the "ACCESS GRANTED" screen for a full 8 seconds

  display.clearDisplay();
  display.display();
  lastActivity = millis(); // don't let the held buttons trigger an immediate sleep
}

// =====================================================================
//  DEFAULT TIME  (used if WiFi / NTP sync fails)
// =====================================================================
void setDefaultTime() {
  struct tm t = {0};
  t.tm_year = 2024 - 1900;   // 1 Jan 2024
  t.tm_mon  = 0;
  t.tm_mday = 1;
  t.tm_hour = 12;            // watch starts from 12:00:00
  t.tm_min  = 0;
  t.tm_sec  = 0;
  time_t tt = mktime(&t);
  struct timeval tv = { tt, 0 };
  settimeofday(&tv, NULL);
}

// =====================================================================
//  BOOT SCREEN  (title, HUD-style corner brackets, status text, loading bar)
//  Stays on screen through WiFi connect + NTP sync.
// =====================================================================

// Small L-shaped brackets in each corner for a clean "HUD" frame
void drawCornerBrackets() {
  const int m = 3;    // margin from edge
  const int L = 10;   // arm length
  // top-left
  display.drawFastHLine(m, m, L, SH110X_WHITE);
  display.drawFastVLine(m, m, L, SH110X_WHITE);
  // top-right
  display.drawFastHLine(SCREEN_W - m - L, m, L, SH110X_WHITE);
  display.drawFastVLine(SCREEN_W - m - 1, m, L, SH110X_WHITE);
  // bottom-left
  display.drawFastHLine(m, SCREEN_H - m - 1, L, SH110X_WHITE);
  display.drawFastVLine(m, SCREEN_H - m - L, L, SH110X_WHITE);
  // bottom-right
  display.drawFastHLine(SCREEN_W - m - L, SCREEN_H - m - 1, L, SH110X_WHITE);
  display.drawFastVLine(SCREEN_W - m - 1, SCREEN_H - m - L, L, SH110X_WHITE);
}

// Draws one full boot-screen frame: HUD brackets, "CYBER WATCH" title,
// the current status line right beneath it (with a blinking terminal
// cursor), and the loading bar. Title + status are kept on two short
// lines rather than one long one, since jamming them onto a single
// row would run some of the longer status strings off the 128px screen.
void drawBootFrame(const char *status, int percent, bool glitch) {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  drawCornerBrackets();

  drawCentered("CYBER WATCH", 18, 1);

  display.setTextSize(1);
  char line[24];
  bool cursorOn = (millis() / 400) % 2 == 0;
  snprintf(line, sizeof(line), "%s%s", status, cursorOn ? "_" : " ");
  drawCentered(line, 30, 1);

  if (glitch && random(0, 3) == 0) {
    int gy = random(0, 40);
    display.drawFastHLine(random(0, SCREEN_W / 2), gy, random(10, SCREEN_W), SH110X_BLACK);
  }

  // loading bar
  int barX = 14, barY = 46, barW = SCREEN_W - 28, barH = 6;
  display.drawRect(barX, barY, barW, barH, SH110X_WHITE);
  int fillW = (int)((long)(barW - 2) * constrain(percent, 0, 100) / 100);
  if (fillW > 0) display.fillRect(barX + 1, barY + 1, fillW, barH - 2, SH110X_WHITE);

  display.display();
}

// Full boot sequence: title/boot -> connect WiFi -> sync NTP -> WiFi off.
// The boot screen (title + progress bar) stays up the whole time.
void runBootSequence() {
  randomSeed(analogRead(0));

  // Phase 1: local "booting" flicker, progress 0 -> 20%
  for (int i = 0; i <= 20; i += 2) {
    drawBootFrame("BOOTING...", i, true);
    delay(40);
  }

  // Phase 2: connect to WiFi, progress 20 -> 70% over up to 15s
  WiFi.disconnect(true);
  delay(50);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false); // disable power-saving during connection to prevent packet loss
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("Connecting to WiFi: ");
  Serial.println(WIFI_SSID);

  unsigned long wifiStart = millis();
  bool connected = false;
  while (millis() - wifiStart < 15000) {
    if (WiFi.status() == WL_CONNECTED) { connected = true; break; }
    long elapsed = millis() - wifiStart;
    int pct = 20 + (int)map(constrain(elapsed, 0, 15000), 0, 15000, 0, 50);
    drawBootFrame("CONNECTING WIFI", pct, false);
    delay(120);
  }

  bool synced = false;
  if (connected) {
    Serial.print("WiFi Connected! IP: ");
    Serial.println(WiFi.localIP());
    drawBootFrame("WIFI CONNECTED", 72, false);
    delay(300);

    // Provide 3 fallback NTP servers (Google, NTP pool, Cloudflare)
    configTime(GMT_OFFSET_SEC, DST_OFFSET_SEC, "time.google.com", "pool.ntp.org", "time.cloudflare.com");
    unsigned long syncStart = millis();
    struct tm timeinfo;
    while (millis() - syncStart < 10000) {
      long elapsed = millis() - syncStart;
      int pct = 72 + (int)map(constrain(elapsed, 0, 10000), 0, 10000, 0, 23);
      drawBootFrame("SYNCING TIME", pct, false);
      if (getLocalTime(&timeinfo, 200)) { 
        synced = true; 
        Serial.println("NTP Time Synced successfully!");
        break; 
      }
    }
  } else {
    int st = WiFi.status();
    const char *errTxt = "WIFI FAILED";
    if (st == WL_NO_SSID_AVAIL) errTxt = "SSID NOT FOUND";
    else if (st == WL_CONNECT_FAILED) errTxt = "WRONG PASSWORD";
    else errTxt = "CONN TIMEOUT";

    Serial.printf("WiFi failed: status %d (%s)\n", st, errTxt);
    drawBootFrame(errTxt, 75, false);
    delay(1200);
  }

  if (synced) {
    drawBootFrame("TIME SYNCED!", 100, false);
    delay(500);
  } else {
    setDefaultTime();   // watch starts from 12:00:00 by default
    drawBootFrame(connected ? "NTP FAILED 12:00" : "DEFAULT TIME 12:00", 100, false);
    delay(800);
  }

  // Turn WiFi off to save power - internal RTC keeps running afterwards
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

// =====================================================================
//  CRT SLEEP ANIMATION  (only played going TO sleep — waking up is instant)
// =====================================================================
void crtSleepAnimation() {
  // Squash whatever is currently drawn down into a thin white line, then a dot, then off
  for (int i = 0; i <= 28; i++) {
    int barHeight = map(i, 0, 28, 0, SCREEN_H / 2);
    display.fillRect(0, 0, SCREEN_W, barHeight, SH110X_BLACK);
    display.fillRect(0, SCREEN_H - barHeight, SCREEN_W, barHeight, SH110X_BLACK);
    display.display();
    delay(10);
  }
  // shrink the remaining line horizontally to a dot
  for (int w = SCREEN_W; w >= 0; w -= 8) {
    display.fillRect(0, SCREEN_H / 2 - 1, SCREEN_W, 3, SH110X_BLACK);
    display.fillRect((SCREEN_W - w) / 2, SCREEN_H / 2 - 1, w, 3, SH110X_WHITE);
    display.display();
    delay(12);
  }
  display.clearDisplay();
  display.display();
}

// =====================================================================
//  DRAW HELPERS
// =====================================================================
void drawCentered(const char *txt, int y, int textSize) {
  display.setTextSize(textSize);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(txt, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_W - w) / 2, y);
  display.print(txt);
}

const char *weekdayNames[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
const char *monthNames[]   = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};

// =====================================================================
//  CLOCK SCREEN HEADER  -- shared by every watch face: ALM (left),
//  date (center), AM/PM (right, 12h only). Returns the hour already
//  converted to 12h/24h display form.
// =====================================================================
int drawClockHeaderAndGetHour(struct tm &ti) {
  display.setTextColor(SH110X_WHITE);
  display.setFont(NULL); // built-in font for the date/labels

  char dateBuf[24];
  snprintf(dateBuf, sizeof(dateBuf), "%s %02d %s %04d",
           weekdayNames[ti.tm_wday], ti.tm_mday, monthNames[ti.tm_mon], ti.tm_year + 1900);
  drawCentered(dateBuf, 2, 1);

  if (alarmEnabled) {
    display.setTextSize(1);
    display.setCursor(2, 2);
    display.print("ALM");
  }

  int hourVal = ti.tm_hour;
  bool pm = hourVal >= 12;
  if (!format24h) {
    hourVal = hourVal % 12;
    if (hourVal == 0) hourVal = 12;
    display.setTextSize(1);
    display.setCursor(SCREEN_W - 18, 2);
    display.print(pm ? "PM" : "AM");
  }
  return hourVal;
}

// Briefly shows the current face's name after UP/DOWN switches it, so
// switching gives immediate feedback without a permanent on-screen label.
void drawFaceNameToastIfActive() {
  if (millis() >= faceNameShowUntil) return;
  const char *name = watchFaceNames[watchFaceIndex];
  display.setTextSize(1);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(name, 0, 0, &x1, &y1, &w, &h);
  int bx = (SCREEN_W - (int)w) / 2;
  display.fillRect(bx - 4, SCREEN_H - 11, w + 8, 11, SH110X_WHITE);
  display.setTextColor(SH110X_BLACK);
  display.setCursor(bx, SCREEN_H - 9);
  display.print(name);
  display.setTextColor(SH110X_WHITE);
}

// ---- thin colon dots, shared by faces that use the blocky/outline font ----
// Two small squares, noticeably slimmer than a full glyph block, so the
// separator reads as a light ":" instead of a heavy square pair.
void drawThinColon(int cx, int topY, int rowH, int dotSize) {
  display.fillRect(cx, topY + rowH / 3 - dotSize / 2, dotSize, dotSize, SH110X_WHITE);
  display.fillRect(cx, topY + (2 * rowH) / 3 - dotSize / 2, dotSize, dotSize, SH110X_WHITE);
}

// ---- outline variant of the blocky pixel font, for the "Outline" face ----
// Same glyph bitmaps as drawPixelGlyph, but each set pixel is drawn as a
// hollow square (drawRect) instead of a filled one (fillRect), giving a
// visibly thinner/lighter weight than the solid blocky font.
void drawPixelGlyphOutline(char c, int x, int y, int block, uint16_t color) {
  const uint8_t *rows;
  int w = pixelGlyphWidth(c);
  if (c == ':')      rows = PIXEL_COLON;
  else if (c == '.') rows = PIXEL_DOT;
  else if (c >= '0' && c <= '9') rows = PIXEL_DIGITS[c - '0'];
  else return;

  for (int row = 0; row < 7; row++) {
    uint8_t bits = rows[row];
    for (int col = 0; col < w; col++) {
      int bit = w - 1 - col;
      if (bits & (1 << bit)) {
        display.drawRect(x + col * block, y + row * block, block, block, color);
      }
    }
  }
}

void drawPixelStringOutline(const char *s, int x, int y, int block, uint16_t color, int gap) {
  if (gap < 0) gap = block;
  int cx = x;
  bool first = true;
  for (const char *p = s; *p; p++) {
    if (!first) cx += gap;
    drawPixelGlyphOutline(*p, cx, y, block, color);
    cx += pixelGlyphWidth(*p) * block;
    first = false;
  }
}

// =====================================================================
//  WATCH FACES  -- pick one with UP / DOWN while sitting on the clock
//  screen; the choice is saved to flash. Each face has its own font
//  and layout; only the "Blocky" face keeps the odometer-style digit
//  slide animation (it's built for that specific pixel font).
// =====================================================================

// ---- Face 0: BLOCKY -- the original chunky pixel/dot-matrix font with
//      independently-sliding digits. Colon dots are thin (see
//      drawThinColon) rather than full-block squares. ----
void drawClockFaceBlocky(struct tm &ti, int hourVal) {
  const int block      = 3;
  const int digitW     = pixelGlyphWidth('0') * block;
  const int digitGap   = block;
  const int fieldW     = digitW * 2 + digitGap;
  const int rowH       = pixelGlyphHeight(block);
  const int dotSize    = block;          // thin colon: was block+3, now just one block square
  const int colonGap   = block + 1;      // a touch more air now the dot itself is smaller
  const int colonW     = dotSize + colonGap * 2;

  int totalW = fieldW * 3 + colonW * 2;
  int startX = (SCREEN_W - totalW) / 2;
  if (startX < 0) startX = 0;

  const int topY = 26;
  unsigned long now = millis();
  bool colonOn = (ti.tm_sec % 2 == 0);

  int x = startX;
  drawSlideGroup(hourVal, tHourT, tHourO, x, digitW + digitGap, topY, block, now);
  x += fieldW;
  if (colonOn) drawThinColon(x + colonGap, topY, rowH, dotSize);
  x += colonW;
  drawSlideGroup(ti.tm_min, tMinT, tMinO, x, digitW + digitGap, topY, block, now);
  x += fieldW;
  if (colonOn) drawThinColon(x + colonGap, topY, rowH, dotSize);
  x += colonW;
  drawSlideGroup(ti.tm_sec, tSecT, tSecO, x, digitW + digitGap, topY, block, now);
}

// ---- Face 1: OUTLINE -- the blocky pixel font drawn hollow instead of
//      filled, for a lighter/thinner overall weight. No slide animation
//      (outline glyphs are drawn fresh each frame). ----
void drawClockFaceOutline(struct tm &ti, int hourVal) {
  const int block    = 3;
  const int digitW   = pixelGlyphWidth('0') * block;
  const int digitGap = block;
  const int fieldW   = digitW * 2 + digitGap;
  const int rowH     = pixelGlyphHeight(block);
  const int dotSize  = block;
  const int colonGap = block + 1;
  const int colonW   = dotSize + colonGap * 2;

  int totalW = fieldW * 3 + colonW * 2;
  int startX = (SCREEN_W - totalW) / 2;
  if (startX < 0) startX = 0;
  const int topY = 26;
  bool colonOn = (ti.tm_sec % 2 == 0);

  char buf[3];
  int x = startX;
  int fields[3] = { hourVal, ti.tm_min, ti.tm_sec };
  for (int f = 0; f < 3; f++) {
    snprintf(buf, sizeof(buf), "%02d", fields[f]);
    drawPixelStringOutline(buf, x, topY, block, SH110X_WHITE, digitGap);
    x += fieldW;
    if (f < 2) {
      if (colonOn) drawThinColon(x + colonGap, topY, rowH, dotSize);
      x += colonW;
    }
  }
}

// ---- Face 2: CIRCUIT -- big digits framed by PCB-style traces (top and
//      bottom rails with round "pads" dropping to each digit column),
//      with a little pulse of current animated running along each rail. ----
void drawClockFaceCircuit(struct tm &ti, int hourVal) {
  const int block    = 3;
  const int digitW   = pixelGlyphWidth('0') * block;
  const int digitGap = block;
  const int fieldW   = digitW * 2 + digitGap;
  const int rowH     = pixelGlyphHeight(block);
  const int dotSize  = block;
  const int colonGap = block + 1;
  const int colonW   = dotSize + colonGap * 2;
  int totalW = fieldW * 2 + colonW;
  int startX = (SCREEN_W - totalW) / 2;
  if (startX < 0) startX = 0;
  const int topY = 26;

  char hh[3], mm[3];
  snprintf(hh, sizeof(hh), "%02d", hourVal);
  snprintf(mm, sizeof(mm), "%02d", ti.tm_min);

  // top/bottom rails with pads dropping down to each digit column
  int frameY1 = 14, frameY2 = SCREEN_H - 4;
  display.drawFastHLine(6, frameY1, SCREEN_W - 12, SH110X_WHITE);
  display.drawFastHLine(6, frameY2, SCREEN_W - 12, SH110X_WHITE);
  int stubXs[4] = { startX + 2, startX + digitW + 2, startX + fieldW + colonW + 2, startX + totalW - 4 };
  for (int i = 0; i < 4; i++) {
    display.drawFastVLine(stubXs[i], frameY1, 4, SH110X_WHITE);
    display.drawFastVLine(stubXs[i], frameY2 - 4, 4, SH110X_WHITE);
    display.drawCircle(stubXs[i], frameY1, 2, SH110X_WHITE);
    display.drawCircle(stubXs[i], frameY2, 2, SH110X_WHITE);
  }

  // a pulse of "current" runs left->right on the top rail and
  // right->left on the bottom rail
  unsigned long period = 2000;
  float pT = (millis() % period) / (float)period;
  float pB = 1.0f - pT;
  int pxT = 6 + (int)((SCREEN_W - 12) * pT);
  int pxB = 6 + (int)((SCREEN_W - 12) * pB);
  display.fillCircle(pxT, frameY1, 1, SH110X_WHITE);
  display.fillCircle(pxB, frameY2, 1, SH110X_WHITE);

  drawPixelString(hh, startX, topY, block, SH110X_WHITE);
  drawThinColon(startX + fieldW + colonGap, topY, rowH, dotSize);
  drawPixelString(mm, startX + fieldW + colonW, topY, block, SH110X_WHITE);
}

// ---- Face 3: SYSTEM -- HUD-style status readout: big time, a small
//      animated waveform standing in for signal strength, and CPU/MEM
//      load bars that drift up and down over time. ----
void drawClockFaceSystem(struct tm &ti, int hourVal) {
  char hm[6];
  snprintf(hm, sizeof(hm), "%02d:%02d", hourVal, ti.tm_min);

  display.setFont(NULL);
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(2);
  display.setCursor(2, 16);
  display.print(hm);

  // small animated signal waveform, top-right
  int wx = 90, wy = 16, ww = 34, wh = 12;
  float phase = millis() / 130.0f;
  int prevX = wx, prevY = wy + wh / 2;
  for (int i = 1; i <= 8; i++) {
    int x = wx + i * (ww / 8);
    int y = wy + wh / 2 + (int)(sinf(phase + i * 0.9f) * (wh / 2 - 1));
    display.drawLine(prevX, prevY, x, y, SH110X_WHITE);
    prevX = x; prevY = y;
  }

  // CPU / MEM load bars, oscillating like a fake system monitor
  int cpuPct = 50 + (int)(sinf(millis() / 700.0f) * 40.0f);
  int memPct = 60 + (int)(sinf(millis() / 1300.0f + 1.0f) * 30.0f);
  char pctBuf[6];

  display.setTextSize(1);
  display.setCursor(2, 40);
  display.print("CPU");
  display.drawRect(26, 40, 68, 7, SH110X_WHITE);
  display.fillRect(28, 42, (int)(64 * cpuPct / 100.0f), 3, SH110X_WHITE);
  snprintf(pctBuf, sizeof(pctBuf), "%d%%", cpuPct);
  display.setCursor(98, 40);
  display.print(pctBuf);

  display.setCursor(2, 52);
  display.print("MEM");
  display.drawRect(26, 52, 68, 7, SH110X_WHITE);
  display.fillRect(28, 54, (int)(64 * memPct / 100.0f), 3, SH110X_WHITE);
  snprintf(pctBuf, sizeof(pctBuf), "%d%%", memPct);
  display.setCursor(98, 52);
  display.print(pctBuf);
}

// ---- glitch variant of the blocky pixel font: each glyph row has a
//      small chance of tearing sideways by a couple of pixels, so the
//      digits look corrupted/melting rather than perfectly clean. ----
void drawPixelGlyphGlitch(char c, int x, int y, int block, uint16_t color) {
  const uint8_t *rows;
  int w = pixelGlyphWidth(c);
  if (c == ':')      rows = PIXEL_COLON;
  else if (c >= '0' && c <= '9') rows = PIXEL_DIGITS[c - '0'];
  else return;

  for (int row = 0; row < 7; row++) {
    uint8_t bits = rows[row];
    int jitter = (random(0, 10) == 0) ? random(-2, 3) : 0;
    for (int col = 0; col < w; col++) {
      int bit = w - 1 - col;
      if (bits & (1 << bit)) {
        display.fillRect(x + col * block + jitter, y + row * block, block, block, color);
      }
    }
  }
}

void drawPixelStringGlitch(const char *s, int x, int y, int block, uint16_t color, int gap) {
  int cx = x;
  bool first = true;
  for (const char *p = s; *p; p++) {
    if (!first) cx += gap;
    drawPixelGlyphGlitch(*p, cx, y, block, color);
    cx += pixelGlyphWidth(*p) * block;
    first = false;
  }
}

// ---- Face 6: GLITCH -- corrupted-terminal styling: the big blocky
//      digits occasionally tear sideways, and stray noise pixels plus
//      the odd flickering "err"/"error" token scatter around the edges. ----
void drawClockFaceGlitch(struct tm &ti, int hourVal) {
  const int block = 3;
  char buf[6];
  snprintf(buf, sizeof(buf), "%02d:%02d", hourVal, ti.tm_min);
  int w = pixelStringWidth(buf, block, block);
  int startX = (SCREEN_W - w) / 2;
  int topY = 26;

  display.setFont(NULL);
  display.setTextSize(1);
  display.setTextColor(SH110X_WHITE);

  // scattered corrupted-data noise, kept clear of the digit block itself
  for (int i = 0; i < 10; i++) {
    int px = random(0, SCREEN_W), py = random(12, SCREEN_H);
    if (px > startX - 6 && px < startX + w + 6 && py > topY - 4 && py < topY + 28) continue;
    display.drawPixel(px, py, SH110X_WHITE);
  }
  if (random(0, 6) == 0) {
    display.setCursor(random(2, 20), random(14, 20));
    display.print("err");
  }
  if (random(0, 8) == 0) {
    display.setCursor(random(SCREEN_W - 40, SCREEN_W - 20), random(SCREEN_H - 20, SCREEN_H - 10));
    display.print("error");
  }

  drawPixelStringGlitch(buf, startX, topY, block, SH110X_WHITE, block);
}

// =====================================================================
//  CLOCK SCREEN DISPATCHER -- draws the shared header, then whichever
//  face is currently selected, then the brief face-switch toast.
// =====================================================================
void drawClock() {
  struct tm ti;
  if (!getLocalTime(&ti, 5)) return; // keep last frame if RTC not ready
  display.clearDisplay();

  int hourVal = drawClockHeaderAndGetHour(ti);

  switch (watchFaceIndex) {
    case 0: drawClockFaceBlocky(ti, hourVal);   break;
    case 1: drawClockFaceOutline(ti, hourVal);  break;
    case 2: drawClockFaceCircuit(ti, hourVal);  break;
    case 3: drawClockFaceSystem(ti, hourVal);   break;
    case 4: drawClockFaceGlitch(ti, hourVal);   break;
    default: drawClockFaceBlocky(ti, hourVal);  break;
  }

  drawFaceNameToastIfActive();
  drawNotifBadgeIfAny();
  display.display();
}

// =====================================================================
//  MENU SCREEN  -- normal-size, centered items.
// =====================================================================
void drawMenu() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  // "MENU" header -- plain, non-highlighted text (just a title label,
  // not an inverted bar).
  display.setTextSize(1);
  int16_t hx1, hy1; uint16_t hw, hh;
  display.getTextBounds("MENU", 0, 0, &hx1, &hy1, &hw, &hh);
  int hdrX = (SCREEN_W - (int)hw) / 2;
  display.setTextColor(SH110X_WHITE);
  display.setCursor(hdrX, 1);
  display.print("MENU");

  const int visible = 5;
  const int rowH = 10;
  const int topY = (int)hh + 6;

  int startIdx = menuIndex - visible / 2;
  if (startIdx < 0) startIdx = 0;
  if (startIdx > menuCount - visible) startIdx = max(0, menuCount - visible);

  for (int row = 0; row < visible && (startIdx + row) < menuCount; row++) {
    int idx = startIdx + row;
    int y = topY + row * rowH;

    display.setTextSize(1);
    int16_t x1, y1; uint16_t w, h;
    display.getTextBounds(menuItems[idx], 0, 0, &x1, &y1, &w, &h);
    int x = (SCREEN_W - (int)w) / 2;

    if (idx == menuIndex) {
      display.fillRect(0, y - 1, SCREEN_W, rowH, SH110X_WHITE);
      display.setTextColor(SH110X_BLACK);
    } else {
      display.setTextColor(SH110X_WHITE);
    }
    display.setCursor(x, y);
    display.print(menuItems[idx]);
  }
  display.setTextColor(SH110X_WHITE);
  display.display();
}

// =====================================================================
//  WIFI ANALYZER  -- scans nearby WiFi networks and lists them by
//  signal strength. The WiFi radio is OFF everywhere else in the
//  sketch; it's switched on the instant this screen opens and switched
//  back off the instant BACK is pressed to leave it, so it never idles
//  on in the background.
// =====================================================================
void startWifiScan() {
  wifiScanInFlight = true;
  wifiResultCount = 0;
  wifiScrollIdx = 0;
  WiFi.scanDelete();
  WiFi.scanNetworks(true /* async */, false /* hidden */);
}

void enterWifiAnalyzer() {
  state = ST_WIFI_ANALYZER;
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  startWifiScan();
}

void exitWifiAnalyzer() {
  WiFi.scanDelete();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);   // radio fully off again, same as at boot
  state = ST_MENU;
}

// ---- helper: draw a left-aligned label truncated (with a trailing
//      ".") so it never runs into a right-aligned value string on the
//      same row -- used by the WiFi and BLE scan list screens so long
//      SSIDs / device names / MAC addresses can't overlap the dBm
//      reading. ----
void drawRowLabelAndValue(const char *label, const char *value, int y) {
  int rw = 6 * strlen(value);
  int maxLabelPx = SCREEN_W - rw - 6;   // 2px left margin + ~4px gap before value
  int maxChars = maxLabelPx / 6;
  if (maxChars < 1) maxChars = 1;

  char buf[34];
  int labelLen = strlen(label);
  if (labelLen > maxChars) {
    int cut = maxChars > 1 ? maxChars - 1 : 1;
    strncpy(buf, label, cut);
    buf[cut] = '.';
    buf[cut + 1] = '\0';
  } else {
    strncpy(buf, label, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
  }

  display.setCursor(2, y);
  display.print(buf);
  display.setCursor(SCREEN_W - rw - 2, y);
  display.print(value);
}

void drawWifiAnalyzer() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  const char *hdr = "WIFI SCAN";
  int16_t hx1, hy1; uint16_t hw, hh;
  display.getTextBounds(hdr, 0, 0, &hx1, &hy1, &hw, &hh);
  display.fillRect(0, 0, SCREEN_W, hh + 3, SH110X_WHITE);
  display.setTextColor(SH110X_BLACK);
  display.setCursor((SCREEN_W - (int)hw) / 2, 1);
  display.print(hdr);
  display.setTextColor(SH110X_WHITE);

  display.setTextSize(1);
  if (wifiScanInFlight) {
    drawCentered("Scanning...", 30);
  } else if (wifiResultCount == 0) {
    drawCentered("No networks found", 26);
    drawCentered("SEL: rescan", 40);
  } else {
    const int visible = 4;
    const int rowH = 12;
    const int topY = 12;
    int startIdx = wifiScrollIdx - visible / 2;
    if (startIdx < 0) startIdx = 0;
    if (startIdx > wifiResultCount - visible) startIdx = max(0, wifiResultCount - visible);

    for (int row = 0; row < visible && (startIdx + row) < wifiResultCount; row++) {
      int idx = startIdx + row;
      int y = topY + row * rowH;
      bool sel = (idx == wifiScrollIdx);
      if (sel) { display.fillRect(0, y - 1, SCREEN_W, rowH, SH110X_WHITE); display.setTextColor(SH110X_BLACK); }
      else display.setTextColor(SH110X_WHITE);
      char rssiBuf[10]; snprintf(rssiBuf, sizeof(rssiBuf), "%ddBm", (int)wifiResults[idx].rssi);
      drawRowLabelAndValue(wifiResults[idx].ssid[0] ? wifiResults[idx].ssid : "(hidden)", rssiBuf, y);
    }
    display.setTextColor(SH110X_WHITE);
  }
  display.display();
}

void handleWifiAnalyzer() {
  if (wifiScanInFlight) {
    int16_t n = WiFi.scanComplete();
    if (n >= 0) {
      wifiResultCount = min((int)n, WIFI_SCAN_MAX);
      for (int i = 0; i < wifiResultCount; i++) {
        strncpy(wifiResults[i].ssid, WiFi.SSID(i).c_str(), sizeof(wifiResults[i].ssid) - 1);
        wifiResults[i].ssid[sizeof(wifiResults[i].ssid) - 1] = '\0';
        wifiResults[i].rssi = WiFi.RSSI(i);
        wifiResults[i].channel = WiFi.channel(i);
        wifiResults[i].encType = (int32_t)WiFi.encryptionType(i);
        strncpy(wifiResults[i].bssid, WiFi.BSSIDstr(i).c_str(), sizeof(wifiResults[i].bssid) - 1);
        wifiResults[i].bssid[sizeof(wifiResults[i].bssid) - 1] = '\0';
      }
      // simple sort by strongest signal first
      for (int i = 0; i < wifiResultCount - 1; i++)
        for (int j = i + 1; j < wifiResultCount; j++)
          if (wifiResults[j].rssi > wifiResults[i].rssi) { WifiScanEntry t = wifiResults[i]; wifiResults[i] = wifiResults[j]; wifiResults[j] = t; }
      WiFi.scanDelete();
      wifiScanInFlight = false;
    } else if (n == WIFI_SCAN_FAILED) {
      wifiResultCount = 0;
      wifiScanInFlight = false;
    }
  } else {
    if (upPress && wifiResultCount > 0) wifiScrollIdx = (wifiScrollIdx - 1 + wifiResultCount) % wifiResultCount;
    if (downPress && wifiResultCount > 0) wifiScrollIdx = (wifiScrollIdx + 1) % wifiResultCount;
    if (selPress && wifiResultCount > 0) { state = ST_WIFI_DETAIL; drawWifiDetail(); return; }
  }
  if (backPress) { exitWifiAnalyzer(); return; }
  drawWifiAnalyzer();
}

// ---- helper: human-readable WiFi security type ----
const char *wifiEncTypeStr(int32_t encType) {
  switch (encType) {
    case WIFI_AUTH_OPEN:            return "Open";
    case WIFI_AUTH_WEP:             return "WEP";
    case WIFI_AUTH_WPA_PSK:         return "WPA";
    case WIFI_AUTH_WPA2_PSK:        return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Ent";
    case WIFI_AUTH_WPA3_PSK:        return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
    default:                        return "Unknown";
  }
}

// ---- WiFi network detail screen -- opened with SELECT on a network
//      in the WiFi Analyzer list. Shows BSSID, channel, security type
//      and signal strength for the highlighted network. BACK returns
//      to the list (WiFi stays on -- you're still inside the
//      analyzer). ----
void drawWifiDetail() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  WifiScanEntry &net = wifiResults[wifiScrollIdx];

  display.setTextSize(1);
  display.setCursor(2, 0);
  display.print(net.ssid[0] ? net.ssid : "(hidden)");
  display.drawFastHLine(0, 10, SCREEN_W, SH110X_WHITE);

  char line[32];
  snprintf(line, sizeof(line), "BSSID: %s", net.bssid);
  display.setCursor(2, 16);
  display.print(line);

  snprintf(line, sizeof(line), "Channel: %ld", (long)net.channel);
  display.setCursor(2, 28);
  display.print(line);

  snprintf(line, sizeof(line), "Security: %s", wifiEncTypeStr(net.encType));
  display.setCursor(2, 40);
  display.print(line);

  snprintf(line, sizeof(line), "Signal: %ld dBm", (long)net.rssi);
  display.setCursor(2, 52);
  display.print(line);

  display.display();
}

void handleWifiDetail() {
  if (backPress) { state = ST_WIFI_ANALYZER; drawWifiAnalyzer(); return; }
  drawWifiDetail();
}

// =====================================================================
//  BLE SCAN  -- scans for nearby Bluetooth LE devices and lists them by
//  signal strength.
//
//  NOTE ON BLE POWER: BLE itself now stays initialized all the time
//  (see the NOTIFICATIONS / CALLS section below) so the watch can stay
//  connectable to your phone for notifications and calls -- unlike
//  WiFi, which is still fully switched off except while the WiFi
//  Analyzer is open. Opening this screen just pauses peripheral
//  advertising for the duration of the scan (some radios don't love
//  scanning and advertising at once) and resumes it on BACK.
// =====================================================================
BLEScan *bleScanner = nullptr;

// NOTE: BLEScan::start()'s return type differs slightly between ESP32
// core versions. On core 3.x (NimBLE-based compatibility layer) it
// returns a BLEScanResults*, as used below. If your installed core is
// older (2.x, Bluedroid-based) and this line fails to compile, change
// it to: `BLEScanResults results = bleScanner->start(...);` (no `*`,
// and use `results.getCount()` / `results.getDevice(i)` below instead).
void runBleScanBlocking() {
  bleResultCount = 0;
  bleScrollIdx = 0;
  if (!bleScanner) return;
  BLEScanResults *results = bleScanner->start(BLE_SCAN_SECONDS, false);
  int n = min((int)results->getCount(), BLE_SCAN_MAX);
  for (int i = 0; i < n; i++) {
    BLEAdvertisedDevice dev = results->getDevice(i);
    if (dev.haveName()) {
      String nm = dev.getName().c_str();
      strncpy(bleResults[i].name, nm.c_str(), sizeof(bleResults[i].name) - 1);
      bleResults[i].name[sizeof(bleResults[i].name) - 1] = '\0';
    } else {
      bleResults[i].name[0] = '\0'; // unnamed -- list/detail screens fall back to the address
    }
    String addr = dev.getAddress().toString().c_str();
    strncpy(bleResults[i].address, addr.c_str(), sizeof(bleResults[i].address) - 1);
    bleResults[i].address[sizeof(bleResults[i].address) - 1] = '\0';
    bleResults[i].rssi = dev.haveRSSI() ? dev.getRSSI() : 0;
  }
  bleResultCount = n;
  bleScanner->clearResults();
  // simple sort by strongest signal first
  for (int i = 0; i < bleResultCount - 1; i++)
    for (int j = i + 1; j < bleResultCount; j++)
      if (bleResults[j].rssi > bleResults[i].rssi) { BleScanEntry t = bleResults[i]; bleResults[i] = bleResults[j]; bleResults[j] = t; }
}

void enterBleScan() {
  state = ST_BLE_SCAN;
  bleResultCount = 0;
  bleScrollIdx = 0;
  bleNeedsScan = false;
  if (!bleEnabled) return; // Bluetooth is off in Settings -- drawBleScan() shows that instead of scanning
  if (bleAdvertising) bleAdvertising->stop(); // pause so the phone connection isn't disturbed mid-scan
  bleScanner = BLEDevice::getScan();
  bleScanner->setActiveScan(true);
  bleNeedsScan = true; // consumed on the next handleBleScan() so "Scanning..." draws first
}

void exitBleScan() {
  if (bleScanner) bleScanner->stop();
  bleScanner = nullptr;
  if (bleAdvertising) bleAdvertising->start(); // resume so the phone can still reach the notify service
  state = ST_MENU;
}

void drawBleScan() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  const char *hdr = "BLE SCAN";
  int16_t hx1, hy1; uint16_t hw, hh;
  display.getTextBounds(hdr, 0, 0, &hx1, &hy1, &hw, &hh);
  display.fillRect(0, 0, SCREEN_W, hh + 3, SH110X_WHITE);
  display.setTextColor(SH110X_BLACK);
  display.setCursor((SCREEN_W - (int)hw) / 2, 1);
  display.print(hdr);
  display.setTextColor(SH110X_WHITE);

  display.setTextSize(1);
  if (!bleEnabled) {
    drawCentered("Bluetooth is OFF", 26);
    drawCentered("Enable in Settings", 40);
  } else if (bleNeedsScan) {
    drawCentered("Scanning...", 30);
  } else if (bleResultCount == 0) {
    drawCentered("No devices found", 26);
    drawCentered("SEL: rescan", 40);
  } else {
    const int visible = 4;
    const int rowH = 12;
    const int topY = 12;
    int startIdx = bleScrollIdx - visible / 2;
    if (startIdx < 0) startIdx = 0;
    if (startIdx > bleResultCount - visible) startIdx = max(0, bleResultCount - visible);

    for (int row = 0; row < visible && (startIdx + row) < bleResultCount; row++) {
      int idx = startIdx + row;
      int y = topY + row * rowH;
      bool sel = (idx == bleScrollIdx);
      if (sel) { display.fillRect(0, y - 1, SCREEN_W, rowH, SH110X_WHITE); display.setTextColor(SH110X_BLACK); }
      else display.setTextColor(SH110X_WHITE);
      char rssiBuf[10]; snprintf(rssiBuf, sizeof(rssiBuf), "%ddBm", bleResults[idx].rssi);
      drawRowLabelAndValue(bleResults[idx].name[0] ? bleResults[idx].name : bleResults[idx].address, rssiBuf, y);
    }
    display.setTextColor(SH110X_WHITE);
  }
  display.display();
}

void handleBleScan() {
  if (backPress) { exitBleScan(); return; }
  if (bleNeedsScan) {
    drawBleScan();          // paint "Scanning..." before the blocking scan below
    bleNeedsScan = false;
    runBleScanBlocking();   // blocks ~BLE_SCAN_SECONDS while the radio scans
  } else {
    if (upPress && bleResultCount > 0) bleScrollIdx = (bleScrollIdx - 1 + bleResultCount) % bleResultCount;
    if (downPress && bleResultCount > 0) bleScrollIdx = (bleScrollIdx + 1) % bleResultCount;
    if (selPress && bleResultCount > 0) { state = ST_BLE_DETAIL; drawBleDetail(); return; }
  }
  drawBleScan();
}

// ---- BLE device detail screen -- opened with SELECT on a device in the
//      BLE Scan list. Shows the full (untruncated) name -- or "(unnamed
//      device)" if it isn't broadcasting one -- plus its MAC address and
//      signal strength. BACK returns to the list. To rescan, back out to
//      the menu and reopen BLE Scan (it scans fresh on entry). ----
void drawBleDetail() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  BleScanEntry &dev = bleResults[bleScrollIdx];

  display.setTextSize(1);
  display.setCursor(2, 0);
  display.print(dev.name[0] ? dev.name : "(unnamed device)");
  display.drawFastHLine(0, 10, SCREEN_W, SH110X_WHITE);

  char line[26];
  snprintf(line, sizeof(line), "MAC: %s", dev.address);
  display.setCursor(2, 20);
  display.print(line);

  snprintf(line, sizeof(line), "Signal: %d dBm", dev.rssi);
  display.setCursor(2, 34);
  display.print(line);

  display.display();
}

void handleBleDetail() {
  if (backPress) { state = ST_BLE_SCAN; drawBleScan(); return; }
  drawBleDetail();
}

// =====================================================================
//  NOTIFICATIONS & CALLS  -- BLE GATT server (peripheral role) that a
//  companion Android app writes to, so the watch can show phone
//  notifications and incoming/active calls.
//
//  COMPANION APP PROTOCOL (build your Android app to match this):
//    Service UUID:        4fafc201-1fb5-459e-8fcc-c5c9c331914b
//    Notification char:   beb5483e-36e1-4688-b7f5-ea07361b26a8  (WRITE)
//      Write a UTF-8 string, fields separated by "|" :
//        "<AppName>|<Title>|<Body>"
//      e.g. "WhatsApp|Sam|Running 5 min late"
//      (Each field is truncated to fit the watch's display -- keep
//       Title/Body reasonably short.)
//    Call char:            0a3b6c9e-9d7a-4b0a-8c1e-6a2f9b3d7e11  (WRITE)
//      Write one of:
//        "RING|<Caller Name or Number>"   -- incoming call, phone is ringing
//        "ACTIVE|<Caller Name or Number>" -- call answered / ongoing
//        "END"                            -- call ended / dismissed
//
//  An incoming call (RING) interrupts whatever screen is on-screen and
//  jumps straight to the call alert, the same way the alarm does.
//  This is a display-only alert in this version -- there's no
//  answer/decline sent back to the phone, since that needs your app to
//  also listen for a response from the watch (a natural next step once
//  the basic pipe is working).
//
//  BLE stays on and advertising continuously so the phone can reach
//  this service at any time -- see the note above the BLE Scan section
//  for how that interacts with the WiFi-off/BLE-scan-off power rule
//  used elsewhere in this sketch.
// =====================================================================
#define NOTIFY_SERVICE_UUID   "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define NOTIF_CHAR_UUID       "beb5483e-36e1-4688-b7f5-ea07361b26a8"
#define CALL_CHAR_UUID        "0a3b6c9e-9d7a-4b0a-8c1e-6a2f9b3d7e11"

// ---- split "a|b|c" (up to 3 fields) into out[3], each truncated to maxLen ----
void splitPipeFields(const char *src, char out[3][48], int maxLen) {
  out[0][0] = out[1][0] = out[2][0] = '\0';
  int field = 0, pos = 0;
  for (const char *p = src; *p && field < 3; p++) {
    if (*p == '|') { out[field][pos] = '\0'; field++; pos = 0; continue; }
    if (pos < maxLen - 1) { out[field][pos++] = *p; }
  }
  if (field < 3) out[field][pos] = '\0'; // guard: field can be 3 already if the string had extra "|" fields
}

// ---- word-wrap `text` into `lines` (each up to maxCharsPerLine chars, up to
//      maxLines lines total). Breaks at spaces where possible so a word
//      isn't split mid-letter; only hard-splits a single word that's longer
//      than a whole line by itself. Returns the number of lines used.
//      This is what keeps long notification bodies from clipping mid-word
//      or bleeding into the row below. ----
int wrapText(const char *text, char lines[][22], int maxLines, int maxCharsPerLine) {
  int lineCount = 0;
  int len = strlen(text);
  int pos = 0;
  while (pos < len && lineCount < maxLines) {
    int remaining = len - pos;
    int take = min(maxCharsPerLine, remaining);
    if (take < remaining) {
      // try to break at the last space within this chunk so words stay whole
      int breakAt = -1;
      for (int i = take; i > 0; i--) {
        if (text[pos + i] == ' ') { breakAt = i; break; }
      }
      if (breakAt > 0) take = breakAt;
    }
    strncpy(lines[lineCount], text + pos, take);
    lines[lineCount][take] = '\0';
    lineCount++;
    pos += take;
    while (pos < len && text[pos] == ' ') pos++; // skip the space we broke on
  }
  return lineCount;
}

void addNotification(const char *appName, const char *title, const char *body) {
  // shift everything down (ring buffer, newest goes at index 0)
  int last = (notifCount < MAX_NOTIFICATIONS) ? notifCount : MAX_NOTIFICATIONS - 1;
  for (int i = last; i > 0; i--) notifications[i] = notifications[i - 1];
  strncpy(notifications[0].app, appName, sizeof(notifications[0].app) - 1);
  notifications[0].app[sizeof(notifications[0].app) - 1] = '\0';
  strncpy(notifications[0].title, title, sizeof(notifications[0].title) - 1);
  notifications[0].title[sizeof(notifications[0].title) - 1] = '\0';
  strncpy(notifications[0].text, body, sizeof(notifications[0].text) - 1);
  notifications[0].text[sizeof(notifications[0].text) - 1] = '\0';
  if (notifCount < MAX_NOTIFICATIONS) notifCount++;
  notifUnread++;
  beep(40); // short, quiet ping -- not the full alarm/call buzz

  // pop up the new notification for 5s, unless a call alert is already
  // on screen (don't step on that)
  if (state != ST_CALL) {
    display.oled_command(SH110X_DISPLAYON); // Turn display ON if screen was sleeping
    notifPopupUntil = millis() + 5000;
    state = ST_NOTIF_POPUP;
    lastActivity = millis();
  }
}

class NotifCharCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pChar) override {
    String val = pChar->getValue();
    if (val.length() == 0) return;
    char fields[3][48];
    splitPipeFields(val.c_str(), fields, 48);
    addNotification(fields[0], fields[1], fields[2]);
  }
};

class CallCharCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pChar) override {
    String val = pChar->getValue();
    if (val.length() == 0) return;
    char fields[3][48];
    splitPipeFields(val.c_str(), fields, 48);
    if (strcmp(fields[0], "RING") == 0) {
      strncpy(currentCall.name, fields[1], sizeof(currentCall.name) - 1);
      currentCall.name[sizeof(currentCall.name) - 1] = '\0';
      currentCall.ringing = true;
      currentCall.active = false;
      display.oled_command(SH110X_DISPLAYON); // Turn display ON if screen was sleeping
      state = ST_CALL;               // interrupt whatever's on screen, like the alarm does
      lastActivity = millis();
    } else if (strcmp(fields[0], "ACTIVE") == 0) {
      strncpy(currentCall.name, fields[1], sizeof(currentCall.name) - 1);
      currentCall.name[sizeof(currentCall.name) - 1] = '\0';
      currentCall.ringing = false;
      currentCall.active = true;
      lastActivity = millis();
    } else if (strcmp(fields[0], "END") == 0) {
      currentCall.ringing = false;
      currentCall.active = false;
      if (state == ST_CALL) state = ST_CLOCK;
    }
  }
};

class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    // Companion app connected
  }
  void onDisconnect(BLEServer* pServer) override {
    // When phone disconnects, restart advertising so companion app can reconnect
    if (bleEnabled && bleAdvertising != nullptr) {
      bleAdvertising->start();
    }
  }
};

void setupBleNotifyServer() {
  BLEDevice::init("CyberWatch");
  BLEDevice::setPower(ESP_PWR_LVL_P3); // Set TX power to +3dBm instead of +9/+12dBm to save battery
  BLEServer *pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());
  BLEService *pService = pServer->createService(NOTIFY_SERVICE_UUID);

  BLECharacteristic *notifChar = pService->createCharacteristic(
      NOTIF_CHAR_UUID, BLECharacteristic::PROPERTY_WRITE);
  notifChar->setCallbacks(new NotifCharCallbacks());

  BLECharacteristic *callChar = pService->createCharacteristic(
      CALL_CHAR_UUID, BLECharacteristic::PROPERTY_WRITE);
  callChar->setCallbacks(new CallCharCallbacks());

  pService->start();

  bleAdvertising = BLEDevice::getAdvertising();
  bleAdvertising->addServiceUUID(NOTIFY_SERVICE_UUID);
  bleAdvertising->setScanResponse(true);
  bleAdvertising->setMinInterval(800);  // 500 ms (reduces radio transmit bursts by 80% vs 20ms)
  bleAdvertising->setMaxInterval(1600); // 1000 ms
  bleAdvertising->setMinPreferred(0x06);
  bleAdvertising->setMaxPreferred(0x12);
  bleAdvertising->start();
}

// ---- Settings > Bluetooth toggle -- fully starts/stops the BLE radio.
//      OFF saves power but means no phone connection: no notifications,
//      no incoming-call alerts, and BLE Scan won't find anything either. ----
void setBleEnabled(bool en) {
  if (en == bleEnabled && en == (bleAdvertising != nullptr)) return; // already in that state
  bleEnabled = en;
  prefs.putBool("bleEn", en);
  if (en) {
    setupBleNotifyServer(); // re-init the BLE stack, GATT server, and advertising
  } else {
    if (bleAdvertising) bleAdvertising->stop();
    BLEDevice::deinit(true); // fully tear down the BLE radio/stack
    bleAdvertising = nullptr;
    currentCall.ringing = false;
    currentCall.active  = false;
    if (state == ST_CALL) state = ST_CLOCK;
  }
}

// ---- small unread-count badge drawn over whatever watch face is
//      showing -- called from drawClock() after the face itself. ----
void drawNotifBadgeIfAny() {
  if (notifUnread <= 0) return;
  char buf[4];
  int shown = notifUnread > 9 ? 9 : notifUnread;
  snprintf(buf, sizeof(buf), "%d", shown);
  display.setTextSize(1);
  display.fillCircle(SCREEN_W - 6, 6, 5, SH110X_WHITE);
  display.setTextColor(SH110X_BLACK);
  display.setCursor(SCREEN_W - 9, 3);
  display.print(buf);
  display.setTextColor(SH110X_WHITE);
}

void drawNotifications() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(1);
  display.setCursor(2, 0);
  display.print("NOTIFICATIONS");
  display.drawFastHLine(0, 10, SCREEN_W, SH110X_WHITE);

  if (notifCount == 0) {
    drawCentered("No notifications", 30);
  } else {
    const int visible = 4;
    const int rowH = 12;
    const int topY = 13;
    int startIdx = notifScrollIdx - visible / 2;
    if (startIdx < 0) startIdx = 0;
    if (startIdx > notifCount - visible) startIdx = max(0, notifCount - visible);

    for (int row = 0; row < visible && (startIdx + row) < notifCount; row++) {
      int idx = startIdx + row;
      int y = topY + row * rowH;
      bool sel = (idx == notifScrollIdx);
      if (sel) { display.fillRect(0, y - 1, SCREEN_W, rowH, SH110X_WHITE); display.setTextColor(SH110X_BLACK); }
      else display.setTextColor(SH110X_WHITE);
      char combined[40];
      snprintf(combined, sizeof(combined), "%s: %s", notifications[idx].app, notifications[idx].title);
      if (strlen(combined) > 21) combined[21] = '\0'; // one line only -- SEL opens the full detail view
      display.setCursor(2, y);
      display.print(combined);
    }
    display.setTextColor(SH110X_WHITE);
  }
  display.display();
}

void handleNotifications() {
  if (backPress) { state = ST_MENU; return; }
  if (upPress && notifCount > 0) notifScrollIdx = (notifScrollIdx - 1 + notifCount) % notifCount;
  if (downPress && notifCount > 0) notifScrollIdx = (notifScrollIdx + 1) % notifCount;
  if (selPress && notifCount > 0) {
    if (notifUnread > 0) notifUnread--;
    // word-wrap this notification's body once on entry, so the detail
    // screen just scrolls through a fixed set of lines instead of
    // re-wrapping (and re-computing scroll clamps) every frame.
    notifDetailLineCount = wrapText(notifications[notifScrollIdx].text, notifDetailLines, NOTIF_DETAIL_MAX_LINES, 21);
    notifDetailScrollTop = 0;
    state = ST_NOTIF_DETAIL;
    return;
  }
  drawNotifications();
}

void drawNotifDetail() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  NotifEntry &n = notifications[notifScrollIdx];

  display.setTextSize(1);
  display.setCursor(2, 0);
  display.print(n.app);
  display.drawFastHLine(0, 10, SCREEN_W, SH110X_WHITE);

  // title on its own row, truncated with ".." instead of letting it run
  // past the screen edge or crowd into the body lines below
  char titleBuf[22];
  strncpy(titleBuf, n.title, 21);
  titleBuf[21] = '\0';
  if (strlen(n.title) > 21) { titleBuf[19] = '.'; titleBuf[20] = '.'; titleBuf[21] = '\0'; }
  display.setCursor(2, 16);
  display.print(titleBuf);

  // body: fixed 3-line window onto the pre-wrapped lines, scrolled with
  // UP/DOWN when there's more text than fits
  const int visible = NOTIF_DETAIL_VISIBLE_LINES;
  int lineY = 30;
  for (int row = 0; row < visible; row++) {
    int idx = notifDetailScrollTop + row;
    if (idx >= notifDetailLineCount) break;
    display.setCursor(2, lineY);
    display.print(notifDetailLines[idx]);
    lineY += 10;
  }

  // small scroll hints on the right edge when there's more above/below
  if (notifDetailScrollTop > 0) {
    display.drawFastVLine(SCREEN_W - 3, 28, 4, SH110X_WHITE);
    display.drawPixel(SCREEN_W - 4, 30, SH110X_WHITE);
    display.drawPixel(SCREEN_W - 2, 30, SH110X_WHITE);
  }
  if (notifDetailScrollTop + visible < notifDetailLineCount) {
    display.drawFastVLine(SCREEN_W - 3, SCREEN_H - 10, 4, SH110X_WHITE);
    display.drawPixel(SCREEN_W - 4, SCREEN_H - 8, SH110X_WHITE);
    display.drawPixel(SCREEN_W - 2, SCREEN_H - 8, SH110X_WHITE);
  }
  display.display();
}

void handleNotifDetail() {
  if (backPress) { state = ST_NOTIFICATIONS; return; }
  int maxTop = max(0, notifDetailLineCount - NOTIF_DETAIL_VISIBLE_LINES);
  if (upPress && notifDetailScrollTop > 0) notifDetailScrollTop--;
  if (downPress && notifDetailScrollTop < maxTop) notifDetailScrollTop++;
  drawNotifDetail();
}

// ---- 5-second auto popup shown the instant a new notification arrives
//      -- reuses notifications[0] (always the newest, ring buffer).
//      Any button dismisses early; otherwise it times out on its own
//      back to the clock. ----
void drawNotifPopup() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  NotifEntry &n = notifications[0];

  display.setTextSize(1);
  display.setCursor(2, 0);
  display.print(n.app);
  display.drawFastHLine(0, 10, SCREEN_W, SH110X_WHITE);

  char titleBuf[22];
  strncpy(titleBuf, n.title, 21);
  titleBuf[21] = '\0';
  if (strlen(n.title) > 21) { titleBuf[19] = '.'; titleBuf[20] = '.'; titleBuf[21] = '\0'; }
  display.setCursor(2, 16);
  display.print(titleBuf);

  // word-wrapped, non-scrolling preview -- only the first few lines fit in
  // the 5s popup; open the full notification from the list to see the rest
  char popupLines[NOTIF_DETAIL_MAX_LINES][22];
  int popupLineCount = wrapText(n.text, popupLines, NOTIF_DETAIL_MAX_LINES, 21);
  int lineY = 30;
  for (int row = 0; row < popupLineCount && lineY < SCREEN_H - 8; row++) {
    display.setCursor(2, lineY);
    display.print(popupLines[row]);
    lineY += 10;
  }
  display.display();
}

void handleNotifPopup() {
  if (selPress || upPress || downPress || backPress || millis() > notifPopupUntil) {
    lastActivity = millis();
    state = ST_CLOCK;
    return;
  }
  drawNotifPopup();
}

void drawCallScreen() {
  display.clearDisplay();
  display.setTextSize(1);
  drawCentered(currentCall.ringing ? "INCOMING CALL" : "ON CALL", 8);
  display.drawFastHLine(10, 18, SCREEN_W - 20, SH110X_WHITE);

  // pick a size that actually fits the screen width instead of letting a
  // long caller name/number run off the edge
  const char *rawName = currentCall.name[0] ? currentCall.name : "Unknown";
  char nameBuf[21];
  int nameLen = strlen(rawName);
  int useSize = (nameLen <= 10) ? 2 : 1; // ~10 chars fit at size 2, more needs size 1
  int maxChars = (useSize == 2) ? 10 : 20;
  strncpy(nameBuf, rawName, maxChars);
  nameBuf[maxChars] = '\0';
  drawCentered(nameBuf, 30, useSize);

  display.setTextSize(1);
  drawCentered("Press any button", 52);
  display.display();
}

void handleCallScreen() {
  if (currentCall.ringing) beep(60); // ring pulse each loop while ringing
  if (selPress || upPress || downPress || backPress) {
    // dismiss locally; doesn't notify the phone (see protocol note above)
    currentCall.ringing = false;
    currentCall.active = false;
    lastActivity = millis();
    state = ST_CLOCK;
  }
  drawCallScreen();
}

// =====================================================================
//  STOPWATCH  -- single readout "MM:SS.cc" in the small custom font,
//  centered in the middle of the screen.
// =====================================================================
void drawStopwatch() {
  display.clearDisplay();
  drawCentered("STOPWATCH", 0);

  unsigned long ms = swElapsed + (swRunning ? (millis() - swStartMillis) : 0);
  unsigned long totalSec = ms / 1000;
  int mm = (totalSec / 60) % 60;
  int ss = totalSec % 60;
  int cs = (ms % 1000) / 10;

  char buf[16];
  snprintf(buf, sizeof(buf), "%02d:%02d.%02d", mm, ss, cs);

  const int swBlock = 3;   // bigger pixel size than before
  const int swGap   = 2;   // tighter gap than one full block, so 00:00.00 still fits at this size
  int swW = pixelStringWidth(buf, swBlock, swGap);
  drawPixelString(buf, (SCREEN_W - swW) / 2, 26, swBlock, SH110X_WHITE, swGap);

  display.display();
}

void handleStopwatch() {
  if (selPress) {
    if (swRunning) {
      swElapsed += millis() - swStartMillis;
      swRunning = false;
    } else {
      swStartMillis = millis();
      swRunning = true;
    }
  }
  if (upPress && !swRunning) {
    swElapsed = 0;
  }
  if (backPress) {
    state = ST_MENU;
  }
  drawStopwatch();
}

// =====================================================================
//  TIMER  -- big pixel font for both the countdown and the minute-set view.
// =====================================================================
void drawTimer() {
  display.clearDisplay();
  display.setFont(NULL);
  drawCentered("TIMER", 0);

  const int tBlock = 4; // bigger pixel size than the clock's

  if (timerRinging) {
    drawCentered("TIME UP!", 24, 2);
    drawCentered("Press any button", 46, 1);
  } else if (timerRunning) {
    long remaining = (long)(timerEndMillis - millis());
    if (remaining < 0) remaining = 0;
    int mm = (remaining / 1000) / 60;
    int ss = (remaining / 1000) % 60;
    char buf[6];
    snprintf(buf, sizeof(buf), "%02d:%02d", mm, ss);
    int w = pixelStringWidth(buf, tBlock);
    drawPixelString(buf, (SCREEN_W - w) / 2, 22, tBlock, SH110X_WHITE);
  } else {
    char buf[6];
    snprintf(buf, sizeof(buf), "%02d:%02d", timerSetMin, timerSetSec);
    int w = pixelStringWidth(buf, tBlock);
    drawPixelString(buf, (SCREEN_W - w) / 2, 22, tBlock, SH110X_WHITE);
  }
  display.display();
}

void handleTimer() {
  if (timerRinging) {
    if (selPress || upPress || downPress || backPress) {
      timerRinging = false;
      state = ST_MENU;
    }
    drawTimer();
    return;
  }

  if (timerRunning) {
    if (millis() >= timerEndMillis) {
      timerRunning = false;
      timerRinging = true;
      beep(150); delay(80); beep(150);
    }
    if (selPress) { timerRunning = false; state = ST_MENU; }
    if (backPress) { timerRunning = false; state = ST_MENU; }
  } else {
    if (upPress) { timerSetMin = (timerSetMin + 1) % 100; }
    if (downPress) { timerSetMin = (timerSetMin - 1 + 100) % 100; }
    if (selPress) {
      long totalMs = ((long)timerSetMin * 60 + timerSetSec) * 1000L;
      if (totalMs > 0) {
        timerEndMillis = millis() + totalMs;
        timerRunning = true;
      }
    }
    if (backPress) state = ST_MENU;
  }
  drawTimer();
}

// =====================================================================
//  ALARM  -- minimal HH:MM view (like the clock face). The field
//  currently being edited is shown by inverting it, instead of printing
//  instruction text at the bottom.
//    alarmEditField: 0 = hour, 1 = minute, 2 = ON/OFF toggle
// =====================================================================
int alarmEditField = 0;

void drawAlarmSet() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  display.setFont(NULL);

  char hhBuf[3], mmBuf[3];
  snprintf(hhBuf, sizeof(hhBuf), "%02d", alarmHour);
  snprintf(mmBuf, sizeof(mmBuf), "%02d", alarmMinute);

  const int aBlock   = 3; // big pixel size, same as the clock
  const int digitW   = pixelGlyphWidth('0') * aBlock;
  const int digitGap = aBlock;
  const int fieldW   = digitW * 2 + digitGap;
  const int rowH     = pixelGlyphHeight(aBlock);
  const int dotSize  = aBlock + 3;
  const int colonGap = aBlock;
  const int colonW   = dotSize + colonGap * 2;

  int totalW = fieldW * 2 + colonW;
  int startX = (SCREEN_W - totalW) / 2;
  const int topY = 20;

  int x = startX;
  bool hourSel = (alarmEditField == 0);
  bool minSel  = (alarmEditField == 1);

  if (hourSel) display.fillRect(x - 2, topY - 2, fieldW + 4, rowH + 4, SH110X_WHITE);
  drawPixelString(hhBuf, x, topY, aBlock, hourSel ? SH110X_BLACK : SH110X_WHITE);
  x += fieldW;

  int cx = x + colonGap;
  display.fillRect(cx, topY + rowH / 3 - dotSize / 2, dotSize, dotSize, SH110X_WHITE);
  display.fillRect(cx, topY + (2 * rowH) / 3 - dotSize / 2, dotSize, dotSize, SH110X_WHITE);
  x += colonW;

  if (minSel) display.fillRect(x - 2, topY - 2, fieldW + 4, rowH + 4, SH110X_WHITE);
  drawPixelString(mmBuf, x, topY, aBlock, minSel ? SH110X_BLACK : SH110X_WHITE);

  display.setTextColor(SH110X_WHITE);
  display.setFont(NULL);

  // ON/OFF indicator, bottom middle
  const char *stateLabel = alarmEnabled ? "ON" : "OFF";
  bool toggleSel = (alarmEditField == 2);
  display.setTextSize(1);
  int16_t sx1, sy1; uint16_t sw, sh;
  display.getTextBounds(stateLabel, 0, 0, &sx1, &sy1, &sw, &sh);
  int slx = (SCREEN_W - (int)sw) / 2;
  int sly = 54;
  if (toggleSel) {
    display.fillRect(slx - 3, sly - 2, sw + 6, sh + 4, SH110X_WHITE);
    display.setTextColor(SH110X_BLACK);
    display.setCursor(slx, sly);
    display.print(stateLabel);
    display.setTextColor(SH110X_WHITE);
  } else {
    display.setCursor(slx, sly);
    display.print(stateLabel);
  }

  display.display();
}

void handleAlarmSet() {
  if (selPress) {
    alarmEditField = (alarmEditField + 1) % 3;
  }
  if (alarmEditField == 2) {
    if (upPress || downPress) alarmEnabled = !alarmEnabled;
  } else if (alarmEditField == 0) {
    if (upPress) alarmHour = (alarmHour + 1) % 24;
    if (downPress) alarmHour = (alarmHour - 1 + 24) % 24;
  } else {
    if (upPress) alarmMinute = (alarmMinute + 1) % 60;
    if (downPress) alarmMinute = (alarmMinute - 1 + 60) % 60;
  }
  if (backPress) {
    prefs.putBool("alEn", alarmEnabled);
    prefs.putInt("alH", alarmHour);
    prefs.putInt("alM", alarmMinute);
    state = ST_MENU;
  }
  drawAlarmSet();
}

void drawAlarmRinging() {
  display.clearDisplay();
  drawCentered("!! ALARM !!", 20, 2);
  drawCentered("Press any button", 44, 1);
  display.display();
}

void checkAlarmTrigger(struct tm &ti) {
  if (!alarmEnabled) return;
  if (ti.tm_hour == alarmHour && ti.tm_min == alarmMinute) {
    if (lastAlarmFireMinute != ti.tm_min) {
      lastAlarmFireMinute = ti.tm_min;
      state = ST_ALARM_RING;
    }
  } else {
    lastAlarmFireMinute = -1;
  }
}

void handleAlarmRinging() {
  beep(80);
  if (selPress || upPress || downPress || backPress) {
    state = ST_CLOCK;
  }
  drawAlarmRinging();
}

// =====================================================================
//  CALENDAR
// =====================================================================
int daysInMonth(int month, int year) {
  static const int dim[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  int d = dim[month];
  if (month == 1) { // Feb, leap check
    if ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0)) d = 29;
  }
  return d;
}

int firstWeekdayOfMonth(int month, int year) {
  struct tm t = {0};
  t.tm_year = year - 1900;
  t.tm_mon = month;
  t.tm_mday = 1;
  time_t tt = mktime(&t);
  struct tm *res = localtime(&tt);
  return res->tm_wday; // 0=Sun
}

void drawCalendar() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  // Highlighted month/year header
  char hdr[20];
  snprintf(hdr, sizeof(hdr), "%s %04d", monthNames[calMonth], calYear);
  display.setTextSize(1);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(hdr, 0, 0, &x1, &y1, &w, &h);
  int hdrX = (SCREEN_W - (int)w) / 2;
  display.fillRect(hdrX - 3, 0, w + 6, h + 3, SH110X_WHITE);
  display.setTextColor(SH110X_BLACK);
  display.setCursor(hdrX, 1);
  display.print(hdr);
  display.setTextColor(SH110X_WHITE);

  // Highlighted weekday-name row
  const char *wd = "Su Mo Tu We Th Fr Sa";
  display.getTextBounds(wd, 0, 0, &x1, &y1, &w, &h);
  int wdX = (SCREEN_W - (int)w) / 2;
  display.fillRect(0, 11, SCREEN_W, h + 3, SH110X_WHITE);
  display.setTextColor(SH110X_BLACK);
  display.setCursor(wdX, 12);
  display.print(wd);
  display.setTextColor(SH110X_WHITE);

  int fwd = firstWeekdayOfMonth(calMonth, calYear);
  int totalDays = daysInMonth(calMonth, calYear);

  struct tm now;
  bool haveNow = getLocalTime(&now, 5);

  const int maxVisibleRows = 4; // how many day-grid rows fit on screen at once

  int col = fwd, row = 0;
  for (int d = 1; d <= totalDays; d++) {
    int visRow = row - calScrollRow;
    if (visRow >= 0 && visRow < maxVisibleRows) {
      int x = 2 + col * 18;
      int y = 24 + visRow * 9;
      bool isToday = haveNow && now.tm_mday == d && now.tm_mon == calMonth && now.tm_year + 1900 == calYear;
      char buf[3]; snprintf(buf, sizeof(buf), "%d", d);
      if (isToday) {
        display.fillRect(x - 1, y - 1, 16, 9, SH110X_WHITE);
        display.setTextColor(SH110X_BLACK);
      } else {
        display.setTextColor(SH110X_WHITE);
      }
      display.setCursor(x, y);
      display.print(buf);
      display.setTextColor(SH110X_WHITE);
    }
    col++;
    if (col > 6) { col = 0; row++; }
  }

  // small scroll hints in the top-right corner when there's more above/below
  if (calScrollRow > 0) { display.setCursor(SCREEN_W - 8, 12); display.print("^"); }
  int totalRows = row + (col > 0 ? 1 : 0);
  if (calScrollRow + maxVisibleRows < totalRows) { display.setCursor(SCREEN_W - 8, 56); display.print("v"); }

  display.display();
}

void handleCalendar() {
  int fwd = firstWeekdayOfMonth(calMonth, calYear);
  int totalDays = daysInMonth(calMonth, calYear);
  int totalRows = (fwd + totalDays + 6) / 7;
  const int maxVisibleRows = 4;

  if (upPress) {
    if (calScrollRow + maxVisibleRows < totalRows) {
      calScrollRow++; // more rows below -- scroll down through them first
    } else {
      calMonth++; if (calMonth > 11) { calMonth = 0; calYear++; }
      calScrollRow = 0; // then advance to the next month
    }
  }
  if (downPress) {
    if (calScrollRow > 0) {
      calScrollRow--; // scroll back up through the current month first
    } else {
      calMonth--; if (calMonth < 0) { calMonth = 11; calYear--; }
      calScrollRow = 0; // then go back to the previous month
    }
  }
  if (backPress) state = ST_MENU;
  drawCalendar();
}

// =====================================================================
//  SET TIME (manual) -- minimal, clock-face style. No labels/instructions;
//  the field currently being edited is shown by inverting it, the same
//  way the alarm screen shows its focused field.
//    editField: 0 year, 1 month, 2 day, 3 hour, 4 min
// =====================================================================
void enterSetTime() {
  struct tm ti;
  if (getLocalTime(&ti, 5)) editTm = ti;
  editField = 0;
}

void drawSetTime() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  // Normalize a scratch copy just to get an accurate weekday name for
  // display -- this never touches the real RTC or editTm.
  struct tm tmpCopy = editTm;
  mktime(&tmpCopy);

  char dateBuf[24];
  snprintf(dateBuf, sizeof(dateBuf), "%s %02d %s %04d",
           weekdayNames[tmpCopy.tm_wday], editTm.tm_mday, monthNames[editTm.tm_mon], editTm.tm_year + 1900);

  bool dateSel = (editField <= 2);
  display.setTextSize(1);
  if (dateSel) {
    int16_t x1, y1; uint16_t w, h;
    display.getTextBounds(dateBuf, 0, 0, &x1, &y1, &w, &h);
    int x = (SCREEN_W - (int)w) / 2;
    display.fillRect(x - 2, 2, w + 4, h + 3, SH110X_WHITE);
    display.setTextColor(SH110X_BLACK);
    display.setCursor(x, 3);
    display.print(dateBuf);
    display.setTextColor(SH110X_WHITE);
  } else {
    drawCentered(dateBuf, 3, 1);
  }

  const int barW = 50, barH = 2;
  const int barX = (SCREEN_W - barW) / 2, barY = 15;
  display.drawRect(barX, barY, barW, barH, SH110X_WHITE);

  char hhBuf[3], mmBuf[3];
  snprintf(hhBuf, sizeof(hhBuf), "%02d", editTm.tm_hour);
  snprintf(mmBuf, sizeof(mmBuf), "%02d", editTm.tm_min);

  const int sBlock   = 3; // big pixel size, same as the clock
  const int digitW   = pixelGlyphWidth('0') * sBlock;
  const int digitGap = sBlock;
  const int fieldW   = digitW * 2 + digitGap;
  const int rowH     = pixelGlyphHeight(sBlock);
  const int dotSize  = sBlock + 3;
  const int colonGap = sBlock;
  const int colonW   = dotSize + colonGap * 2;

  int totalW = fieldW * 2 + colonW;
  int startX = (SCREEN_W - totalW) / 2;
  const int topY = 24;

  int x = startX;
  bool hourSel = (editField == 3);
  bool minSel  = (editField == 4);

  if (hourSel) display.fillRect(x - 2, topY - 2, fieldW + 4, rowH + 4, SH110X_WHITE);
  drawPixelString(hhBuf, x, topY, sBlock, hourSel ? SH110X_BLACK : SH110X_WHITE);
  x += fieldW;

  int cx = x + colonGap;
  display.fillRect(cx, topY + rowH / 3 - dotSize / 2, dotSize, dotSize, SH110X_WHITE);
  display.fillRect(cx, topY + (2 * rowH) / 3 - dotSize / 2, dotSize, dotSize, SH110X_WHITE);
  x += colonW;

  if (minSel) display.fillRect(x - 2, topY - 2, fieldW + 4, rowH + 4, SH110X_WHITE);
  drawPixelString(mmBuf, x, topY, sBlock, minSel ? SH110X_BLACK : SH110X_WHITE);

  display.setTextColor(SH110X_WHITE);
  display.setFont(NULL);
  display.display();
}

void handleSetTime() {
  if (upPress || downPress) {
    int dir = upPress ? 1 : -1;
    switch (editField) {
      case 0: editTm.tm_year += dir; break;
      case 1: editTm.tm_mon = (editTm.tm_mon + dir + 12) % 12; break;
      case 2: {
        int dim = daysInMonth(editTm.tm_mon, editTm.tm_year + 1900);
        editTm.tm_mday += dir;
        if (editTm.tm_mday < 1) editTm.tm_mday = dim;
        if (editTm.tm_mday > dim) editTm.tm_mday = 1;
        break;
      }
      case 3: editTm.tm_hour = (editTm.tm_hour + dir + 24) % 24; break;
      case 4: editTm.tm_min = (editTm.tm_min + dir + 60) % 60; break;
    }
  }
  if (selPress) editField = (editField + 1) % 5;
  if (backPress) {
    editTm.tm_sec = 0;
    time_t t = mktime(&editTm);
    struct timeval tv = { t, 0 };
    settimeofday(&tv, NULL);
    state = ST_MENU;
  }
  drawSetTime();
}

// =====================================================================
//  SETTINGS
// =====================================================================
void drawSettings() {
  display.clearDisplay();
  drawCentered("SETTINGS", 0);
  for (int i = 0; i < settingsCount; i++) {
    int y = 12 + i * 10;
    bool sel = (i == settingsIndex);
    if (sel) { display.fillRect(0, y - 1, SCREEN_W, 9, SH110X_WHITE); display.setTextColor(SH110X_BLACK); }
    else display.setTextColor(SH110X_WHITE);
    display.setCursor(4, y);
    display.print(settingsItems[i]);
    display.setCursor(82, y);
    if (i == 0) display.print(format24h ? "24h" : "12h");
    else if (i == 1) display.print(sleepTimeoutLabels[sleepTimeoutIdx]);
    else if (i == 2) display.print(bleEnabled ? "ON" : "OFF");
    else if (i == 3) display.print((millis() < settingsFlashUntil) ? "DONE" : "");
    else {
      char buf[8]; snprintf(buf, sizeof(buf), "%02d:%02d", alarmHour, alarmMinute);
      display.print(buf);
    }
    display.setTextColor(SH110X_WHITE);
  }
  display.display();
}

void handleSettings() {
  if (upPress) settingsIndex = (settingsIndex - 1 + settingsCount) % settingsCount;
  if (downPress) settingsIndex = (settingsIndex + 1) % settingsCount;
  if (selPress) {
    if (settingsIndex == 0) { format24h = !format24h; prefs.putBool("fmt24", format24h); }
    else if (settingsIndex == 1) { sleepTimeoutIdx = (sleepTimeoutIdx + 1) % sleepTimeoutCount; prefs.putInt("slpIdx", sleepTimeoutIdx); }
    else if (settingsIndex == 2) { setBleEnabled(!bleEnabled); }
    else if (settingsIndex == 3) {
      notifCount = 0;
      notifUnread = 0;
      beep(40);
      settingsFlashUntil = millis() + 1200; // brief "DONE" confirmation next to the row
    }
    else { state = ST_ALARM_SET; alarmEditField = 0; return; }
  }
  if (backPress) state = ST_MENU;
  drawSettings();
}

// =====================================================================
//  ABOUT
// =====================================================================
void drawAbout() {
  display.clearDisplay();
  drawCentered("ABOUT", 0);
  display.setTextSize(1);
  display.setCursor(4, 14);  display.print("Cyber Watch v1.0");
  display.setCursor(4, 24);  display.print("Board: ESP32-C3");
  display.setCursor(4, 34);  display.print("Display: SH1106");
  display.setCursor(4, 44);  display.print("Time: NTP + int. RTC");
  display.display();
}

void handleAbout() {
  if (backPress) state = ST_MENU;
  drawAbout();
}

// =====================================================================
//  SLEEP MODE
// =====================================================================
void wakeFromSleep() {
  display.oled_command(SH110X_DISPLAYON);
  lastActivity = millis();
  state = ST_CLOCK;
}

void enterSleep() {
  crtSleepAnimation();
  display.oled_command(SH110X_DISPLAYOFF); // Power down SH1106 controller & charge pump (<10uA draw)
  state = ST_SLEEP;
}

void handleSleepState() {
  // If Bluetooth is OFF in Settings, enter true hardware Light Sleep!
  if (!bleEnabled) {
    // 1. Configure the 4 buttons as wakeup triggers (LOW level on press)
    gpio_wakeup_enable((gpio_num_t)BTN_SELECT, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_UP,     GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_DOWN,   GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_BACK,   GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();

    // 2. Periodic timer wakeup to check alarm (every 20s)
    esp_sleep_enable_timer_wakeup(20ULL * 1000000ULL);

    // 3. Put CPU and peripherals into light sleep (< 250 uA current)
    esp_light_sleep_start();

    // --- Execution resumes here immediately on wakeup ---
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_GPIO) {
      // Button was pressed: wake up screen and return to clock
      wakeFromSleep();

      // Wait until button is released so the wake press doesn't trigger menu actions
      unsigned long releaseWait = millis();
      while (anyButtonHeld() && (millis() - releaseWait < 1500)) {
        delay(10);
      }
      // Reset button debouncers
      bSel.lastReading = bUp.lastReading = bDown.lastReading = bBack.lastReading = HIGH;
      bSel.stableState = bUp.stableState = bDown.stableState = bBack.stableState = HIGH;
      selPress = upPress = downPress = backPress = false;
    } else {
      // Timer woke us: check alarm
      struct tm ti;
      if (getLocalTime(&ti, 5)) {
        checkAlarmTrigger(ti);
        if (state == ST_ALARM_RING) {
          wakeFromSleep();
        }
      }
    }
  } else {
    // Bluetooth is ON: radio stays on so companion app can push calls and notifications.
    if (selPress || upPress || downPress || backPress) {
      wakeFromSleep();
      return;
    }
    struct tm ti;
    if (getLocalTime(&ti, 5)) {
      checkAlarmTrigger(ti);
      if (state == ST_ALARM_RING) {
        wakeFromSleep();
        return;
      }
    }
    // Yield to FreeRTOS so idle task halts the CPU core via wait-for-interrupt (WFI)
    delay(50);
  }
}

// =====================================================================
//  SETUP
// =====================================================================
void setup() {
  setCpuFrequencyMhz(80); // Drop CPU from 160MHz to 80MHz to save ~40% CPU power
  Serial.begin(115200);

#if USE_BUZZER
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
#endif

  pinMode(BTN_SELECT, INPUT_PULLUP);
  pinMode(BTN_UP, INPUT_PULLUP);
  pinMode(BTN_DOWN, INPUT_PULLUP);
  pinMode(BTN_BACK, INPUT_PULLUP);

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(400000); // 400kHz Fast I2C (draws frames 4x faster, reducing CPU active time)
  display.begin(0x3C, true);
  display.setTextWrap(false); // any line that overruns the screen width just
                               // clips instead of wrapping onto (and mangling)
                               // whatever's drawn on the next line
  display.clearDisplay();
  display.display();

  prefs.begin("cyberwatch", false);
  format24h       = prefs.getBool("fmt24", true);
  sleepTimeoutIdx = prefs.getInt("slpIdx", 2);
  alarmEnabled    = prefs.getBool("alEn", false);
  alarmHour       = prefs.getInt("alH", 7);
  alarmMinute     = prefs.getInt("alM", 0);
  watchFaceIndex  = prefs.getInt("faceIdx", 0);
  if (watchFaceIndex < 0 || watchFaceIndex >= WATCH_FACE_COUNT) watchFaceIndex = 0;
  bleEnabled      = prefs.getBool("bleEn", true);

  runBootSequence();
  // BLE stays on/advertising from here on (for phone connect, notifications
  // & calls) unless the user has switched it off in Settings > Bluetooth.
  if (bleEnabled) setupBleNotifyServer();

  struct tm ti;
  if (getLocalTime(&ti, 5)) { calMonth = ti.tm_mon; calYear = ti.tm_year + 1900; }
  else { calMonth = 0; calYear = 2026; }

  lastActivity = millis();
  state = ST_CLOCK;
}

// =====================================================================
//  MAIN LOOP
// =====================================================================
void loop() {
  pollButtons();

  // UP+DOWN held together for 3s, from anywhere except the boot screen,
  // triggers the hacking / ACCESS GRANTED easter egg.
  bool bothHeld = (bUp.stableState == LOW && bDown.stableState == LOW);
  if (bothHeld && state != ST_BOOT) {
    if (comboHoldStart == 0) comboHoldStart = millis();
    else if (!comboTriggered && (millis() - comboHoldStart) >= COMBO_HOLD_MS) {
      comboTriggered = true;
      runHackingEasterEgg();
    }
  } else {
    comboHoldStart = 0;
    comboTriggered = false;
  }

  // global idle -> sleep, on clock face OR abandoned menu/detail screens
  long timeout = sleepTimeouts[sleepTimeoutIdx];
  if (timeout > 0 && (millis() - lastActivity > (unsigned long)timeout)) {
    if (state == ST_CLOCK) {
      enterSleep();
    } else if (state == ST_MENU || state == ST_CALENDAR || state == ST_NOTIFICATIONS ||
               state == ST_NOTIF_DETAIL || state == ST_SETTINGS || state == ST_ABOUT ||
               state == ST_BLE_DETAIL || state == ST_WIFI_DETAIL) {
      state = ST_CLOCK;
      enterSleep();
    }
  }

  switch (state) {
    case ST_CLOCK: {
      struct tm ti;
      if (getLocalTime(&ti, 5)) checkAlarmTrigger(ti);
      if (selPress) { state = ST_MENU; menuIndex = 0; }
      if (upPress) {
        watchFaceIndex = (watchFaceIndex + 1) % WATCH_FACE_COUNT;
        prefs.putInt("faceIdx", watchFaceIndex);
        faceNameShowUntil = millis() + 900;
      }
      if (downPress) {
        watchFaceIndex = (watchFaceIndex - 1 + WATCH_FACE_COUNT) % WATCH_FACE_COUNT;
        prefs.putInt("faceIdx", watchFaceIndex);
        faceNameShowUntil = millis() + 900;
      }
      drawClock();
      break;
    }
    case ST_MENU: {
      if (upPress) menuIndex = (menuIndex - 1 + menuCount) % menuCount;
      if (downPress) menuIndex = (menuIndex + 1) % menuCount;
      if (backPress) state = ST_CLOCK;
      if (selPress) {
        switch (menuIndex) {
          case 0: swRunning = false; swElapsed = 0; state = ST_STOPWATCH; break;
          case 1: timerRunning = false; timerRinging = false; state = ST_TIMER; break;
          case 2: alarmEditField = 0; state = ST_ALARM_SET; break;
          case 3: {
            struct tm ti;
            if (getLocalTime(&ti, 5)) { calMonth = ti.tm_mon; calYear = ti.tm_year + 1900; }
            calScrollRow = 0;
            state = ST_CALENDAR;
            break;
          }
          case 4: notifScrollIdx = 0; state = ST_NOTIFICATIONS; break;
          case 5: enterWifiAnalyzer(); break;
          case 6: enterBleScan(); break;
          case 7: enterSetTime(); state = ST_SETTIME; break;
          case 8: settingsIndex = 0; state = ST_SETTINGS; break;
          case 9: state = ST_ABOUT; break;
        }
      }
      drawMenu();
      break;
    }
    case ST_STOPWATCH: handleStopwatch(); break;
    case ST_TIMER:      handleTimer(); break;
    case ST_ALARM_SET:  handleAlarmSet(); break;
    case ST_ALARM_RING: handleAlarmRinging(); break;
    case ST_CALENDAR:   handleCalendar(); break;
    case ST_SETTIME:    handleSetTime(); break;
    case ST_SETTINGS:   handleSettings(); break;
    case ST_ABOUT:      handleAbout(); break;
    case ST_WIFI_ANALYZER: handleWifiAnalyzer(); break;
    case ST_WIFI_DETAIL:   handleWifiDetail(); break;
    case ST_BLE_SCAN:      handleBleScan(); break;
    case ST_BLE_DETAIL:    handleBleDetail(); break;
    case ST_NOTIFICATIONS: handleNotifications(); break;
    case ST_NOTIF_DETAIL:  handleNotifDetail(); break;
    case ST_NOTIF_POPUP:   handleNotifPopup(); break;
    case ST_CALL:           handleCallScreen(); break;
    case ST_SLEEP:      handleSleepState(); break;
    default: break;
  }

  delay(15); // small yield, keeps animations smooth without hogging CPU
}
