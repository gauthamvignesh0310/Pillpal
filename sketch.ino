/*
  PillPal - Phase 5 (12-hour display, greetings, Set time before Exit)
  libraries.txt: ESP32Servo, RTClib, Adafruit SSD1306, Adafruit GFX Library, Adafruit BusIO

  Internal time stays 24-hour. Every time shown to the user is 12-hour.
  Home screen greeting:
    4:00 AM to 11:59 AM  Good Morning
    12:00 PM to 4:59 PM  Good Afternoon
    5:00 PM to 6:59 PM   Good Evening
    7:00 PM to 3:59 AM   Have a Good Night
  Settings list: Med A, Med B, Med C, Alarm, Set time, Exit (last).
*/

#include <Wire.h>
#include <Preferences.h>
#include <ESP32Servo.h>
#include <RTClib.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <stdio.h>
#include <string.h>

// ---------- Settings ----------
#define FAST_TEST 0
#if FAST_TEST
const uint32_t FU_WAIT_MS = 30UL * 1000UL;
const uint32_t SNOOZE_MS  = 10UL * 1000UL;
const char* FU_WAIT_TEXT  = "30 seconds";
const char* SNOOZE_TEXT   = "10 seconds";
#else
const uint32_t FU_WAIT_MS = 30UL * 60UL * 1000UL;
const uint32_t SNOOZE_MS  = 10UL * 60UL * 1000UL;
const char* FU_WAIT_TEXT  = "30 minutes";
const char* SNOOZE_TEXT   = "10 minutes";
#endif

const int BOX_COUNT = 3;          // boxes wired right now
const int BOX_MAX = 12;           // maximum boxes the firmware supports
const int LOG_MAX = 50;
const int LOW_STOCK_WARN = 5;
const int MIN_VALID_YEAR = 2024;
const uint32_t STORE_MAGIC = 0x50494C33UL;   // "PIL3"
const uint32_t IDLE_MS = 60000UL;
const uint32_t MSG_MS = 2500UL;
const uint32_t DEBOUNCE_MS = 30UL;
const uint32_t LONG_MS = 1500UL;
const uint32_t REPEAT_START_MS = 600UL;
const uint32_t REPEAT_EVERY_MS = 150UL;
const uint8_t OLED_ADDR = 0x3C;
const int VIS = 5;                // visible list rows on OLED
const uint8_t NONE = 255;

const int BUZZER_PIN = 15;
const int SERVO_PIN[BOX_MAX] = {13, 14, 27, 17, 18, 19, 23, 5, 2, -1, -1, -1};

// Settings list: boxes, then Alarm, Set time, Exit (last)
const int SET_ALARM = BOX_COUNT;
const int SET_TIME  = BOX_COUNT + 1;
const int SET_EXIT  = BOX_COUNT + 2;
const int SET_COUNT = BOX_COUNT + 3;

// Field indexes for set-time screen
const int F_YEAR = 0, F_MONTH = 1, F_DAY = 2, F_HOUR = 3, F_MIN = 4, FIELD_COUNT = 5;

// ---------- Types (all declared before any function) ----------
enum Slot { MORNING, AFTERNOON, NIGHT, CLOSED };
enum Timing { BEFORE_FOOD = 0, AFTER_FOOD = 1 };
enum Screen { SCR_HOME, SCR_PIN, SCR_SETTINGS, SCR_MED, SCR_TIMING, SCR_VALUE, SCR_ALARM, SCR_SETTIME };
enum FuState { FU_NONE, FU_WAIT, FU_RING, FU_SNOOZE };
enum EditKind { EK_TABLETS, EK_STOCK };
enum BtnId { B_BF, B_AF, B_SNOOZE, B_PLUS, B_MINUS, B_SEL, B_COUNT };
enum EvType {
  EV_BOOT, EV_SELFTEST, EV_DOSE, EV_BLOCKED, EV_LOWSTOCK, EV_ALREADY, EV_NOTTIME,
  EV_WRONGPIN, EV_SETTINGS, EV_CLOCK, EV_FU_START, EV_FU_MISSED, EV_AF_TAKEN,
  EV_SNOOZE, EV_FACTORY
};

struct Box {
  bool routine[3][2];      // [slot][timing]
  int tabletsPerDose;
  int stock;
};

struct Store {
  uint32_t magic;
  Box boxes[BOX_MAX];
  char pin[5];
  bool alarmOn;
  long lastDoseDay[2][3]; // [timing][slot]
};

struct LogEntry {
  uint32_t unixTime;
  uint8_t type;
  uint8_t box;
  uint8_t slot;
  uint8_t timing;
};

struct EventLog {
  uint8_t head;
  uint8_t count;
  LogEntry e[LOG_MAX];
};

struct Btn {
  uint8_t pin;
  const char* name;
  char sym;
  bool stable;
  bool raw;
  uint32_t rawSince;
  uint32_t pressedAt;
  uint32_t nextRep;
  bool longDone;
  bool evPress;
  bool evShort;
  bool evLong;
  bool evRepeat;
};

// ---------- Globals ----------
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
RTC_DS1307 rtc;
Preferences prefs;
Servo servo[BOX_MAX];
Store store;
EventLog elog;
Btn btn[B_COUNT];

bool oledOK = false;
bool rtcOK = false;
bool clockValid = false;
bool storeReset = false;
DateTime nowDT(2000, 1, 1, 0, 0, 0);
char boxName[BOX_MAX][8];

Screen scr = SCR_HOME;
char lastKeySym = ' ';
uint32_t lastActivity = 0;

bool msgActive = false;
uint32_t msgUntil = 0;
char msgLines[4][24];

int setCursor = 0;
int medIdx = 0;
int medCursor = 0;
int timingCursor = 0;
int timingSlot = 0;
EditKind valueKind = EK_TABLETS;
int valueEdit = 0;
int alarmCursor = 0;
char pinEntry[5];
int pinLen = 0;
int pinDigit = 0;
int tf[FIELD_COUNT];
int setField = 0;

FuState fu = FU_NONE;
uint32_t fuAt = 0;

// ---------- Small helpers ----------
bool due(uint32_t at) {
  return (int32_t)(millis() - at) >= 0;
}

int wrapInt(int v, int lo, int hi) {
  if (v > hi) return lo;
  if (v < lo) return hi;
  return v;
}

int daysIn(int y, int m) {
  static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
  return dm[m - 1];
}

// 12-hour text, e.g. "8:05 AM", "12:00 PM", "12:30 AM"
void fmt12(int h, int m, char* out, size_t n) {
  int hh = h % 12;
  if (hh == 0) hh = 12;
  snprintf(out, n, "%d:%02d %s", hh, m, h < 12 ? "AM" : "PM");
}

const char* slotName(int s) {
  switch (s) {
    case MORNING: return "Morning";
    case AFTERNOON: return "Afternoon";
    case NIGHT: return "Night";
  }
  return "Closed";
}

const char* timingName(int t) {
  return t == BEFORE_FOOD ? "BF" : "AF";
}

Slot slotOf(int m) {
  if (m >= 360 && m < 660) return MORNING;
  if (m >= 720 && m < 960) return AFTERNOON;
  if (m >= 1140 || m <= 60) return NIGHT;
  return CLOSED;
}

// Session name by time of day (used by serial "now" output)
const char* sessionLabel(int m) {
  if (m >= 240 && m < 720) return "Morning";
  if (m >= 720 && m < 1020) return "Afternoon";
  if (m >= 1020 && m < 1140) return "Evening";
  return "Night";   // 7:00 PM to 3:59 AM
}

// Greeting shown on the home screen
const char* greetingText(int m) {
  if (m >= 240 && m < 720) return "Good Morning";
  if (m >= 720 && m < 1020) return "Good Afternoon";
  if (m >= 1020 && m < 1140) return "Good Evening";
  return "Have a Good Night";   // 7:00 PM to 3:59 AM
}

// Next allowed window after a CLOSED time
void nextStart(int m, int& startMin, int& slotIdx) {
  if (m < 360) { startMin = 360; slotIdx = MORNING; }
  else if (m >= 660 && m < 720) { startMin = 720; slotIdx = AFTERNOON; }
  else if (m >= 960 && m < 1140) { startMin = 1140; slotIdx = NIGHT; }
  else { startMin = 360; slotIdx = MORNING; }   // next day
}

// Lockout day key. Night doses before 01:00 belong to the previous service day.
long serviceKey(const DateTime& d, Slot s) {
  DateTime k = d;
  if (s == NIGHT && d.hour() * 60 + d.minute() <= 60) {
    k = DateTime(d.unixtime() - 86400UL);
  }
  return (long)k.year() * 10000L + (long)k.month() * 100L + (long)k.day();
}

bool slotHasAF(int s) {
  for (int b = 0; b < BOX_COUNT; b++) {
    if (store.boxes[b].routine[s][AFTER_FOOD]) return true;
  }
  return false;
}

bool boxUsed(int b) {
  for (int s = 0; s < 3; s++)
    for (int t = 0; t < 2; t++)
      if (store.boxes[b].routine[s][t]) return true;
  return false;
}

int listTop(int cursor, int count) {
  int top = cursor - 2;
  if (top > count - VIS) top = count - VIS;
  if (top < 0) top = 0;
  return top;
}

void drawMark(int x, int y, bool on) {
  if (on) {
    oled.drawLine(x, y + 4, x + 3, y + 7, SSD1306_WHITE);
    oled.drawLine(x + 3, y + 7, x + 8, y, SSD1306_WHITE);
  } else {
    oled.drawLine(x, y, x + 7, y + 7, SSD1306_WHITE);
    oled.drawLine(x + 7, y, x, y + 7, SSD1306_WHITE);
  }
}

void beep(int n) {
  for (int i = 0; i < n; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(150);
    digitalWrite(BUZZER_PIN, LOW);
    delay(150);
  }
}

void showMsg(const char* a, const char* b, const char* c, const char* d) {
  const char* src[4] = {a, b, c, d};
  for (int i = 0; i < 4; i++) {
    strncpy(msgLines[i], src[i], sizeof(msgLines[i]) - 1);
    msgLines[i][sizeof(msgLines[i]) - 1] = 0;
  }
  msgActive = true;
  msgUntil = millis() + MSG_MS;
}

const char* evText(uint8_t t) {
  switch (t) {
    case EV_BOOT: return "Boot";
    case EV_SELFTEST: return "Self-test warning";
    case EV_DOSE: return "Dose given";
    case EV_BLOCKED: return "Dose blocked";
    case EV_LOWSTOCK: return "Low stock";
    case EV_ALREADY: return "Already given";
    case EV_NOTTIME: return "Not time yet";
    case EV_WRONGPIN: return "Wrong PIN";
    case EV_SETTINGS: return "Settings saved";
    case EV_CLOCK: return "Clock set";
    case EV_FU_START: return "Follow-up started";
    case EV_FU_MISSED: return "AF missed";
    case EV_AF_TAKEN: return "AF taken";
    case EV_SNOOZE: return "Snoozed";
    case EV_FACTORY: return "Factory reset";
  }
  return "?";
}

// ---------- Clock ----------
void refreshClock() {
  clockValid = false;
  if (!rtcOK || !rtc.isrunning()) return;
  nowDT = rtc.now();
  clockValid = nowDT.year() >= MIN_VALID_YEAR;
}

// ---------- Storage ----------
void setDefaults(Store& s) {
  memset(&s, 0, sizeof(s));
  s.magic = STORE_MAGIC;
  for (int b = 0; b < BOX_MAX; b++) {
    s.boxes[b].tabletsPerDose = 1;
    s.boxes[b].stock = 0;
  }
  // Med A: BF Morning and Night, 1 tablet
  s.boxes[0].routine[MORNING][BEFORE_FOOD] = true;
  s.boxes[0].routine[NIGHT][BEFORE_FOOD] = true;
  s.boxes[0].tabletsPerDose = 1;
  s.boxes[0].stock = 30;
  // Med B: AF Morning and Afternoon, 1 tablet
  s.boxes[1].routine[MORNING][AFTER_FOOD] = true;
  s.boxes[1].routine[AFTERNOON][AFTER_FOOD] = true;
  s.boxes[1].tabletsPerDose = 1;
  s.boxes[1].stock = 30;
  // Med C: BF Afternoon, 2 tablets
  s.boxes[2].routine[AFTERNOON][BEFORE_FOOD] = true;
  s.boxes[2].tabletsPerDose = 2;
  s.boxes[2].stock = 30;
  strcpy(s.pin, "1234");
  s.alarmOn = true;
}

void saveStore() {
  prefs.putBytes("store", &store, sizeof(store));
}

// Returns true if stored settings were valid; false means defaults were written.
bool loadStore() {
  if (prefs.getBytesLength("store") == sizeof(Store)) {
    prefs.getBytes("store", &store, sizeof(store));
    if (store.magic == STORE_MAGIC) return true;
  }
  setDefaults(store);
  saveStore();
  return false;
}

void loadLog() {
  memset(&elog, 0, sizeof(elog));
  if (prefs.getBytesLength("log") == sizeof(elog)) {
    prefs.getBytes("log", &elog, sizeof(elog));
  }
  if (elog.head >= LOG_MAX || elog.count > LOG_MAX) memset(&elog, 0, sizeof(elog));
}

void addEvent(uint8_t type, uint8_t box, uint8_t slot, uint8_t timing) {
  refreshClock();
  LogEntry& e = elog.e[elog.head];
  e.unixTime = clockValid ? nowDT.unixtime() : 0;
  e.type = type;
  e.box = box;
  e.slot = slot;
  e.timing = timing;
  elog.head = (elog.head + 1) % LOG_MAX;
  if (elog.count < LOG_MAX) elog.count++;
  prefs.putBytes("log", &elog, sizeof(elog));
}

void saveSettings() {
  saveStore();
  addEvent(EV_SETTINGS, NONE, NONE, NONE);
}

// ---------- Buttons ----------
void initButtons() {
  const uint8_t pins[B_COUNT] = {25, 26, 33, 4, 16, 32};
  const char* names[B_COUNT] = {"BF", "AF", "SNOOZE", "PLUS", "MINUS", "SEL"};
  const char syms[B_COUNT] = {'B', 'A', 'N', '+', '-', 'S'};
  for (int i = 0; i < B_COUNT; i++) {
    memset(&btn[i], 0, sizeof(Btn));
    btn[i].pin = pins[i];
    btn[i].name = names[i];
    btn[i].sym = syms[i];
    pinMode(pins[i], INPUT_PULLUP);
  }
}

void readButtons() {
  uint32_t now = millis();
  for (int i = 0; i < B_COUNT; i++) {
    Btn& b = btn[i];
    bool r = digitalRead(b.pin) == LOW;
    if (r != b.raw) {
      b.raw = r;
      b.rawSince = now;
    }
    if (b.raw != b.stable && now - b.rawSince >= DEBOUNCE_MS) {
      b.stable = b.raw;
      if (b.stable) {
        b.evPress = true;
        b.pressedAt = now;
        b.longDone = false;
        b.nextRep = now + REPEAT_START_MS;
        lastKeySym = b.sym;
        lastActivity = now;
        Serial.print("Button ");
        Serial.println(b.name);
      } else {
        if (!b.longDone) b.evShort = true;
      }
    }
    if (b.stable) {
      if ((i == B_PLUS || i == B_MINUS) && now >= b.nextRep) {
        b.evRepeat = true;
        b.nextRep = now + REPEAT_EVERY_MS;
        lastActivity = now;
      }
      if (i == B_SEL && !b.longDone && now - b.pressedAt >= LONG_MS) {
        b.longDone = true;
        b.evLong = true;
        lastActivity = now;
      }
    }
  }
}

void clearEvents() {
  for (int i = 0; i < B_COUNT; i++) {
    btn[i].evPress = false;
    btn[i].evShort = false;
    btn[i].evLong = false;
    btn[i].evRepeat = false;
  }
}

bool upHit() { return btn[B_PLUS].evPress || btn[B_PLUS].evRepeat; }
bool downHit() { return btn[B_MINUS].evPress || btn[B_MINUS].evRepeat; }
bool flipHit() { return btn[B_PLUS].evPress || btn[B_MINUS].evPress; }
bool selShort() { return btn[B_SEL].evShort; }
bool selLong() { return btn[B_SEL].evLong; }

// ---------- Follow-up alarm ----------
void startFollowUp() {
  fu = FU_WAIT;
  fuAt = millis() + FU_WAIT_MS;
  addEvent(EV_FU_START, NONE, NONE, NONE);
}

void cancelFollowUp() {
  fu = FU_NONE;
  digitalWrite(BUZZER_PIN, LOW);
}

void handleSnooze() {
  if (fu == FU_RING) {
    fu = FU_SNOOZE;
    fuAt = millis() + SNOOZE_MS;
    digitalWrite(BUZZER_PIN, LOW);
    addEvent(EV_SNOOZE, NONE, NONE, NONE);
    showMsg("Snoozed", "Rings again in", SNOOZE_TEXT, "");
  } else {
    showMsg("No alarm", "to silence", "", "");
  }
}

void updateFollowUp() {
  if (!store.alarmOn) {
    if (fu != FU_NONE) cancelFollowUp();
    return;
  }
  if ((fu == FU_WAIT || fu == FU_SNOOZE) && due(fuAt)) {
    fu = FU_RING;
    addEvent(EV_FU_MISSED, NONE, NONE, NONE);
    showMsg("AF missed!", "Press AF", "now", "");
  }
  digitalWrite(BUZZER_PIN, fu == FU_RING ? HIGH : LOW);
}

// ---------- Dispensing ----------
void dropOne(int b) {
  if (SERVO_PIN[b] < 0) return;
  servo[b].write(90);
  delay(400);
  servo[b].write(0);
  delay(400);
}

void dispenseFlow(Timing t) {
  refreshClock();

  if (!clockValid) {
    showMsg("Clock not", "set yet", "Ask family", "");
    addEvent(EV_BLOCKED, NONE, NONE, t);
    beep(2);
    return;
  }

  int m = nowDT.hour() * 60 + nowDT.minute();
  Slot s = slotOf(m);

  if (s == CLOSED) {
    int sm, si;
    nextStart(m, sm, si);
    char tb[16], nb[24];
    fmt12(sm / 60, sm % 60, tb, sizeof(tb));
    snprintf(nb, sizeof(nb), "%s %s", slotName(si), tb);
    showMsg("Not time", "yet", "Next dose:", nb);
    addEvent(EV_NOTTIME, NONE, NONE, t);
    beep(1);
    return;
  }

  long key = serviceKey(nowDT, s);
  if (store.lastDoseDay[t][s] == key) {
    showMsg("Already", "given", "this slot", "");
    addEvent(EV_ALREADY, NONE, s, t);
    beep(3);
    return;
  }

  int idx[BOX_MAX];
  int n = 0;
  for (int b = 0; b < BOX_COUNT; b++) {
    if (store.boxes[b].routine[s][t]) idx[n++] = b;
  }
  if (n == 0) {
    showMsg("No tablets", "this slot", "", "");
    addEvent(EV_BLOCKED, NONE, s, t);
    beep(2);
    return;
  }

  // Refuse the whole dose if any matching box is short
  for (int k = 0; k < n; k++) {
    int b = idx[k];
    Box& bx = store.boxes[b];
    if (bx.stock < bx.tabletsPerDose) {
      char l2[24];
      snprintf(l2, sizeof(l2), "%d left", bx.stock);
      showMsg("Low stock", boxName[b], l2, "Not given");
      addEvent(EV_LOWSTOCK, b, s, t);
      beep(3);
      return;
    }
  }

  if (t == AFTER_FOOD && fu != FU_NONE) {
    addEvent(EV_AF_TAKEN, NONE, s, t);
  }

  // Lockout saved before any drop
  store.lastDoseDay[t][s] = key;
  saveStore();

  for (int k = 0; k < n; k++) {
    int b = idx[k];
    Box& bx = store.boxes[b];
    for (int d = 0; d < bx.tabletsPerDose; d++) {
      dropOne(b);
      bx.stock--;
      saveStore();
    }
    addEvent(EV_DOSE, b, s, t);
  }

  if (t == BEFORE_FOOD && store.alarmOn && slotHasAF(s)) {
    startFollowUp();
    showMsg("Done", "Take AF in", FU_WAIT_TEXT, "");
    beep(1);
    return;
  }

  if (t == AFTER_FOOD) cancelFollowUp();

  char l2[24] = "", l3[24] = "", l4[24] = "";
  if (n >= 1) snprintf(l2, sizeof(l2), "%s x%d", boxName[idx[0]], store.boxes[idx[0]].tabletsPerDose);
  if (n >= 2) snprintf(l3, sizeof(l3), "%s x%d", boxName[idx[1]], store.boxes[idx[1]].tabletsPerDose);
  if (n == 3) snprintf(l4, sizeof(l4), "%s x%d", boxName[idx[2]], store.boxes[idx[2]].tabletsPerDose);
  if (n > 3) snprintf(l4, sizeof(l4), "+%d more", n - 2);
  showMsg("Done", l2, l3, l4);
}

// ---------- Screen handlers ----------
void startSetTime() {
  if (clockValid) {
    tf[F_YEAR] = nowDT.year();
    tf[F_MONTH] = nowDT.month();
    tf[F_DAY] = nowDT.day();
    tf[F_HOUR] = nowDT.hour();
    tf[F_MIN] = nowDT.minute();
  } else {
    tf[F_YEAR] = 2025;
    tf[F_MONTH] = 1;
    tf[F_DAY] = 1;
    tf[F_HOUR] = 8;
    tf[F_MIN] = 0;
  }
  setField = 0;
  scr = SCR_SETTIME;
}

void handleHome() {
  if (btn[B_BF].evPress) dispenseFlow(BEFORE_FOOD);
  else if (btn[B_AF].evPress) dispenseFlow(AFTER_FOOD);
  else if (selLong()) {
    scr = SCR_PIN;
    pinLen = 0;
    pinDigit = 0;
  }
}

void handlePin() {
  if (selLong()) {
    scr = SCR_HOME;
    return;
  }
  if (upHit()) pinDigit = (pinDigit + 1) % 10;
  if (downHit()) pinDigit = (pinDigit + 9) % 10;
  if (selShort()) {
    pinEntry[pinLen++] = (char)('0' + pinDigit);
    pinDigit = 0;
    if (pinLen == 4) {
      pinEntry[4] = 0;
      if (strcmp(pinEntry, store.pin) == 0) {
        scr = SCR_SETTINGS;
        setCursor = 0;
      } else {
        addEvent(EV_WRONGPIN, NONE, NONE, NONE);
        showMsg("Wrong PIN", "", "", "");
        scr = SCR_HOME;
      }
      pinLen = 0;
    }
  }
}

void handleSettings() {
  if (selLong()) {
    startSetTime();
    return;
  }
  if (upHit()) setCursor = (setCursor + 1) % SET_COUNT;
  if (downHit()) setCursor = (setCursor + SET_COUNT - 1) % SET_COUNT;
  if (selShort()) {
    if (setCursor < BOX_COUNT) {
      medIdx = setCursor;
      medCursor = 0;
      scr = SCR_MED;
    } else if (setCursor == SET_ALARM) {
      alarmCursor = 0;
      scr = SCR_ALARM;
    } else if (setCursor == SET_TIME) {
      startSetTime();
    } else {
      scr = SCR_HOME;   // SET_EXIT
    }
  }
}

void handleMed() {
  if (selLong()) {
    startSetTime();
    return;
  }
  const int count = 6;   // Morning, Afternoon, Night, Tablets, Stock, Back
  if (upHit()) medCursor = (medCursor + 1) % count;
  if (downHit()) medCursor = (medCursor + count - 1) % count;
  if (selShort()) {
    Box& bx = store.boxes[medIdx];
    if (medCursor <= 2) {
      timingSlot = medCursor;
      timingCursor = 0;
      scr = SCR_TIMING;
    } else if (medCursor == 3) {
      valueKind = EK_TABLETS;
      valueEdit = bx.tabletsPerDose;
      scr = SCR_VALUE;
    } else if (medCursor == 4) {
      valueKind = EK_STOCK;
      valueEdit = bx.stock;
      scr = SCR_VALUE;
    } else {
      setCursor = medIdx;
      scr = SCR_SETTINGS;
    }
  }
}

void handleTiming() {
  if (flipHit() && timingCursor < 2) {
    Box& bx = store.boxes[medIdx];
    bx.routine[timingSlot][timingCursor] = !bx.routine[timingSlot][timingCursor];
    saveSettings();
  }
  if (selShort()) {
    timingCursor++;
    if (timingCursor >= 3) {
      timingCursor = 0;
      scr = SCR_MED;
    }
  }
}

void handleValue() {
  int lo = (valueKind == EK_TABLETS) ? 1 : 0;
  int hi = (valueKind == EK_TABLETS) ? 5 : 500;
  if (upHit() && valueEdit < hi) valueEdit++;
  if (downHit() && valueEdit > lo) valueEdit--;
  if (selShort()) {
    Box& bx = store.boxes[medIdx];
    if (valueKind == EK_TABLETS) bx.tabletsPerDose = valueEdit;
    else bx.stock = valueEdit;
    saveSettings();
    medCursor = (valueKind == EK_TABLETS) ? 3 : 4;
    scr = SCR_MED;
  }
}

void handleAlarm() {
  if (flipHit() && alarmCursor == 0) {
    store.alarmOn = !store.alarmOn;
    saveSettings();
    if (!store.alarmOn) cancelFollowUp();
  }
  if (selShort()) {
    if (alarmCursor == 0) {
      alarmCursor = 1;
    } else {
      setCursor = SET_ALARM;
      scr = SCR_SETTINGS;
    }
  }
}

void changeField(int d) {
  switch (setField) {
    case F_YEAR:
      tf[F_YEAR] = wrapInt(tf[F_YEAR] + d, 2024, 2099);
      break;
    case F_MONTH:
      tf[F_MONTH] = wrapInt(tf[F_MONTH] + d, 1, 12);
      break;
    case F_DAY:
      tf[F_DAY] = wrapInt(tf[F_DAY] + d, 1, daysIn(tf[F_YEAR], tf[F_MONTH]));
      break;
    case F_HOUR:
      tf[F_HOUR] = wrapInt(tf[F_HOUR] + d, 0, 23);
      break;
    case F_MIN:
      tf[F_MIN] = wrapInt(tf[F_MIN] + d, 0, 59);
      break;
  }
  int dim = daysIn(tf[F_YEAR], tf[F_MONTH]);
  if (tf[F_DAY] > dim) tf[F_DAY] = dim;
}

void handleSetTime() {
  if (selLong()) {
    scr = SCR_HOME;
    return;
  }
  if (upHit()) changeField(1);
  if (downHit()) changeField(-1);
  if (selShort()) {
    setField++;
    if (setField >= FIELD_COUNT) {
      if (rtcOK) {
        rtc.adjust(DateTime(tf[F_YEAR], tf[F_MONTH], tf[F_DAY], tf[F_HOUR], tf[F_MIN], 0));
      }
      refreshClock();
      addEvent(EV_CLOCK, NONE, NONE, NONE);
      showMsg("Time saved", "", "", "");
      scr = SCR_HOME;
    }
  }
}

void checkIdle() {
  if (scr != SCR_HOME && (uint32_t)(millis() - lastActivity) > IDLE_MS) {
    scr = SCR_HOME;
    showMsg("Settings", "closed", "(idle)", "");
  }
}

// ---------- Drawing ----------
void drawHome() {
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print("PillPal");

  oled.setTextSize(2);
  oled.setCursor(0, 20);
  if (clockValid) {
    char tb[16];
    fmt12(nowDT.hour(), nowDT.minute(), tb, sizeof(tb));
    oled.print(tb);
  } else {
    oled.print("--:--");
  }

  oled.setTextSize(1);
  oled.setCursor(0, 50);
  if (clockValid) oled.print(greetingText(nowDT.hour() * 60 + nowDT.minute()));
  else oled.print("Set clock");
}

void drawPin() {
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print("Enter PIN");
  oled.setTextSize(2);
  for (int i = 0; i < 4; i++) {
    char c;
    if (i < pinLen) c = pinEntry[i];
    else if (i == pinLen) c = (char)('0' + pinDigit);
    else c = '_';
    oled.setCursor(10 + i * 28, 20);
    oled.print(c);
  }
  oled.setTextSize(1);
  oled.setCursor(0, 50);
  oled.print("+/-: digit SEL: next");
}

void drawSettings() {
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print("Settings");
  int top = listTop(setCursor, SET_COUNT);
  for (int r = 0; r < VIS && top + r < SET_COUNT; r++) {
    int i = top + r;
    oled.setCursor(0, 10 + r * 10);
    oled.print(i == setCursor ? '>' : ' ');
    oled.print(' ');
    if (i < BOX_COUNT) {
      oled.print(boxName[i]);
    } else if (i == SET_ALARM) {
      oled.print("Alarm  ");
      oled.print(store.alarmOn ? "ON" : "OFF");
    } else if (i == SET_TIME) {
      oled.print("Set time");
    } else {
      oled.print("Exit");
    }
  }
}

void drawMed() {
  const char* labels[6] = {"Morning", "Afternoon", "Night", "Tablets", "Stock", "Back"};
  Box& bx = store.boxes[medIdx];
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(boxName[medIdx]);
  int top = listTop(medCursor, 6);
  for (int r = 0; r < VIS && top + r < 6; r++) {
    int i = top + r;
    int y = 10 + r * 10;
    oled.setCursor(0, y);
    oled.print(i == medCursor ? '>' : ' ');
    oled.print(' ');
    oled.print(labels[i]);
    if (i <= 2) {
      oled.setCursor(72, y);
      oled.print("BF:");
      oled.print(bx.routine[i][BEFORE_FOOD] ? 'Y' : 'N');
      oled.print(" AF:");
      oled.print(bx.routine[i][AFTER_FOOD] ? 'Y' : 'N');
    } else if (i == 3) {
      oled.setCursor(96, y);
      oled.print(bx.tabletsPerDose);
    } else if (i == 4) {
      oled.setCursor(96, y);
      oled.print(bx.stock);
    }
  }
}

void drawTiming() {
  Box& bx = store.boxes[medIdx];
  const char* rows[3] = {"Before food", "After food", "Back"};
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(slotName(timingSlot));
  for (int r = 0; r < 3; r++) {
    int y = 14 + r * 16;
    oled.setCursor(0, y);
    oled.print(r == timingCursor ? '>' : ' ');
    oled.print(' ');
    oled.print(rows[r]);
    if (r < 2) drawMark(110, y, bx.routine[timingSlot][r]);
  }
}

void drawValue() {
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(valueKind == EK_TABLETS ? "Tablets" : "Stock");
  oled.setTextSize(2);
  oled.setCursor(0, 20);
  oled.print(valueEdit);
  oled.setTextSize(1);
  oled.setCursor(0, 50);
  oled.print("+/-: change SEL: save");
}

void drawAlarm() {
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print("Follow-up");
  oled.setCursor(0, 14);
  oled.print(alarmCursor == 0 ? '>' : ' ');
  oled.print(' ');
  oled.print("Reminder");
  drawMark(110, 14, store.alarmOn);
  oled.setCursor(0, 30);
  oled.print(alarmCursor == 1 ? '>' : ' ');
  oled.print(' ');
  oled.print("Back");
}

void drawSetTime() {
  const char* labels[FIELD_COUNT] = {"Year", "Month", "Day", "Hour", "Minute"};
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print("Set time");
  for (int i = 0; i < FIELD_COUNT; i++) {
    int y = 10 + i * 10;
    oled.setCursor(0, y);
    oled.print(i == setField ? '>' : ' ');
    oled.print(' ');
    oled.print(labels[i]);
    char v[12];
    if (i == F_YEAR) {
      snprintf(v, sizeof(v), "%d", tf[i]);
    } else if (i == F_HOUR) {
      int hh = tf[i] % 12;
      if (hh == 0) hh = 12;
      snprintf(v, sizeof(v), "%d %s", hh, tf[i] < 12 ? "AM" : "PM");
    } else {
      snprintf(v, sizeof(v), "%02d", tf[i]);
    }
    oled.setCursor(60, y);
    oled.print(v);
  }
}

void render() {
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);

  if (msgActive) {
    if (due(msgUntil)) {
      msgActive = false;
    } else {
      oled.setTextSize(1);
      for (int i = 0; i < 4; i++) {
        oled.setCursor(0, 4 + i * 15);
        oled.print(msgLines[i]);
      }
      oled.display();
      return;
    }
  }

  switch (scr) {
    case SCR_HOME: drawHome(); break;
    case SCR_PIN: drawPin(); break;
    case SCR_SETTINGS: drawSettings(); break;
    case SCR_MED: drawMed(); break;
    case SCR_TIMING: drawTiming(); break;
    case SCR_VALUE: drawValue(); break;
    case SCR_ALARM: drawAlarm(); break;
    case SCR_SETTIME: drawSetTime(); break;
  }

  if (scr != SCR_HOME) {
    oled.setTextSize(1);
    oled.setCursor(120, 0);
    oled.print(lastKeySym);
  }
  oled.display();
}

// ---------- Boot self-test ----------
void runSelfTest() {
  char l[7][24];
  bool critical = false;
  int warnings = 0;

  snprintf(l[0], sizeof(l[0]), "PILLPAL SELF-TEST");
  snprintf(l[1], sizeof(l[1]), "Display: %s", oledOK ? "OK" : "FAIL");

  if (!rtcOK) {
    snprintf(l[2], sizeof(l[2]), "Clock: NO RTC");
    critical = true;
  } else if (!clockValid) {
    snprintf(l[2], sizeof(l[2]), "Clock: not set");
    warnings++;
  } else {
    snprintf(l[2], sizeof(l[2]), "Clock: OK");
  }

  if (storeReset) {
    snprintf(l[3], sizeof(l[3]), "Store: reset");
    warnings++;
  } else {
    snprintf(l[3], sizeof(l[3]), "Store: OK");
  }

  bool noPin = false;
  for (int b = 0; b < BOX_COUNT; b++) {
    if (SERVO_PIN[b] < 0) noPin = true;
  }
  if (noPin) {
    snprintf(l[4], sizeof(l[4]), "Servo: pin missing");
    warnings++;
  } else {
    snprintf(l[4], sizeof(l[4]), "Servo: OK");
  }

  int low = 0;
  for (int b = 0; b < BOX_COUNT; b++) {
    if (boxUsed(b) && store.boxes[b].stock < LOW_STOCK_WARN) low++;
  }
  if (low > 0) {
    snprintf(l[5], sizeof(l[5]), "Stock: %d low", low);
    warnings++;
  } else {
    snprintf(l[5], sizeof(l[5]), "Stock: OK");
  }

  bool held = false;
  for (int i = 0; i < B_COUNT; i++) {
    if (digitalRead(btn[i].pin) == LOW) held = true;
  }
  if (held) {
    snprintf(l[6], sizeof(l[6]), "Buttons: held?");
    warnings++;
  } else {
    snprintf(l[6], sizeof(l[6]), "Buttons: OK");
  }

  oled.clearDisplay();
  oled.setTextSize(1);
  for (int i = 0; i < 7; i++) {
    oled.setCursor(0, i * 9);
    oled.print(l[i]);
    Serial.println(l[i]);
  }
  oled.display();
  delay(4000);

  if (critical) {
    beep(5);
    addEvent(EV_SELFTEST, NONE, NONE, NONE);
  } else if (warnings > 0) {
    beep(2);
    addEvent(EV_SELFTEST, NONE, NONE, NONE);
  }
}

// ---------- Serial tools ----------
void printNow() {
  refreshClock();
  if (!clockValid) {
    Serial.println("Clock not set");
    return;
  }
  char tb[16], line[64];
  fmt12(nowDT.hour(), nowDT.minute(), tb, sizeof(tb));
  snprintf(line, sizeof(line), "Now: %04d-%02d-%02d %s (%s)",
           nowDT.year(), nowDT.month(), nowDT.day(), tb,
           sessionLabel(nowDT.hour() * 60 + nowDT.minute()));
  Serial.println(line);
}

void printLog() {
  Serial.println("--- Event log (oldest first) ---");
  if (elog.count == 0) {
    Serial.println("(empty)");
    return;
  }
  int start = (elog.head + LOG_MAX - elog.count) % LOG_MAX;
  for (int i = 0; i < elog.count; i++) {
    LogEntry& e = elog.e[(start + i) % LOG_MAX];
    char when[32];
    snprintf(when, sizeof(when), "no clock");
    if (e.unixTime != 0) {
      DateTime d(e.unixTime);
      char tb[16];
      fmt12(d.hour(), d.minute(), tb, sizeof(tb));
      snprintf(when, sizeof(when), "%04d-%02d-%02d %s", d.year(), d.month(), d.day(), tb);
    }
    Serial.print(when);
    Serial.print("  ");
    Serial.print(evText(e.type));
    if (e.box < BOX_MAX) {
      Serial.print(" ");
      Serial.print(boxName[e.box]);
    }
    if (e.slot < 3) {
      Serial.print(" ");
      Serial.print(slotName(e.slot));
    }
    if (e.timing <= 1) {
      Serial.print(" ");
      Serial.print(timingName(e.timing));
    }
    Serial.println();
  }
}

void printPins() {
  for (int i = 0; i < B_COUNT; i++) {
    char l[64];
    snprintf(l, sizeof(l), "%-6s GPIO %2d: %s", btn[i].name, btn[i].pin,
             digitalRead(btn[i].pin) == LOW ? "PRESSED" : "released");
    Serial.println(l);
  }
}

void handleSerialLine(char* line) {
  int y, mo, d, h, mi, b, n;

  if (strncmp(line, "set ", 4) == 0) {
    if (sscanf(line + 4, "%d %d %d %d %d", &y, &mo, &d, &h, &mi) == 5 &&
        y >= 2000 && mo >= 1 && mo <= 12 && d >= 1 && d <= daysIn(y, mo) &&
        h >= 0 && h <= 23 && mi >= 0 && mi <= 59) {
      if (!rtcOK) {
        Serial.println("No RTC chip found");
      } else {
        rtc.adjust(DateTime(y, mo, d, h, mi, 0));
        refreshClock();
        addEvent(EV_CLOCK, NONE, NONE, NONE);
        Serial.println("Clock set");
      }
    } else {
      Serial.println("Usage: set YYYY MM DD HH MM  (24-hour: set 2025 06 14 13 00 = 1:00 PM)");
    }
  }
  else if (strcmp(line, "now") == 0) {
    printNow();
  }
  else if (strncmp(line, "stock ", 6) == 0) {
    if (sscanf(line + 6, "%d %d", &b, &n) == 2 && b >= 1 && b <= BOX_COUNT && n >= 0 && n <= 500) {
      store.boxes[b - 1].stock = n;
      saveSettings();
      Serial.print("Stock of ");
      Serial.print(boxName[b - 1]);
      Serial.print(" set to ");
      Serial.println(n);
    } else {
      Serial.println("Usage: stock BOX N   (BOX 1 to 3, N 0 to 500)");
    }
  }
  else if (strcmp(line, "factory") == 0) {
    setDefaults(store);
    saveStore();
    addEvent(EV_FACTORY, NONE, NONE, NONE);
    scr = SCR_HOME;
    Serial.println("Factory reset done");
  }
  else if (strcmp(line, "pins") == 0) {
    printPins();
  }
  else if (strcmp(line, "beep") == 0) {
    beep(3);
  }
  else if (strcmp(line, "log") == 0) {
    printLog();
  }
  else if (strcmp(line, "selftest") == 0) {
    runSelfTest();
  }
  else if (strcmp(line, "servotest") == 0) {
    for (int i = 0; i < BOX_COUNT; i++) {
      if (SERVO_PIN[i] < 0) {
        Serial.print(boxName[i]);
        Serial.println(": no pin, skipped");
        continue;
      }
      Serial.print("moving ");
      Serial.println(boxName[i]);
      dropOne(i);
    }
    Serial.println("Servo test done");
  }
  else {
    Serial.println("Unknown command. Use: set, now, stock, factory, pins, beep, log, selftest, servotest");
  }
}

void serialPoll() {
  static char buf[64];
  static uint8_t n = 0;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (n > 0) {
        buf[n] = 0;
        handleSerialLine(buf);
        n = 0;
      }
    } else if (n < sizeof(buf) - 1) {
      buf[n++] = c;
    }
  }
}

// ---------- Setup ----------
void buildMenus() {
  for (int b = 0; b < BOX_MAX; b++) {
    snprintf(boxName[b], sizeof(boxName[b]), "Med %c", 'A' + b);
  }
}

void setup() {
  Serial.begin(115200);
  initButtons();
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  Wire.begin(21, 22);
  oledOK = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOK) {
    oled.clearDisplay();
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextSize(1);
    oled.setCursor(0, 0);
    oled.print("PillPal");
    oled.setCursor(0, 16);
    oled.print("starting");
    oled.display();
  }

  rtcOK = rtc.begin();
  buildMenus();

  prefs.begin("pillpal", false);
  storeReset = !loadStore();
  loadLog();
  refreshClock();

  for (int b = 0; b < BOX_COUNT; b++) {
    if (SERVO_PIN[b] >= 0) {
      servo[b].setPeriodHertz(50);
      servo[b].attach(SERVO_PIN[b], 500, 2400);
    }
  }
  for (int b = 0; b < BOX_COUNT; b++) {
    if (SERVO_PIN[b] >= 0) {
      servo[b].write(0);
      delay(300);
    }
  }

  addEvent(EV_BOOT, NONE, NONE, NONE);
  beep(1);
  runSelfTest();

  lastActivity = millis();
  Serial.println("PillPal ready. Serial: set, now, stock, factory, pins, beep, log, selftest, servotest");
}

// ---------- Main loop ----------
void loop() {
  readButtons();

  if (btn[B_SNOOZE].evPress) handleSnooze();

  if (scr != SCR_HOME && (btn[B_BF].evPress || btn[B_AF].evPress)) {
    showMsg("Close", "settings", "first", "");
  } else {
    switch (scr) {
      case SCR_HOME: handleHome(); break;
      case SCR_PIN: handlePin(); break;
      case SCR_SETTINGS: handleSettings(); break;
      case SCR_MED: handleMed(); break;
      case SCR_TIMING: handleTiming(); break;
      case SCR_VALUE: handleValue(); break;
      case SCR_ALARM: handleAlarm(); break;
      case SCR_SETTIME: handleSetTime(); break;
    }
  }

  checkIdle();
  updateFollowUp();

  static uint32_t lastRender = 0;
  if (millis() - lastRender >= 200) {
    lastRender = millis();
    refreshClock();
    render();
  }

  serialPoll();
  clearEvents();
}
