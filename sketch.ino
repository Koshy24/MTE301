/*
 * ============================================================================
 *  PILL SORTING DISPENSER - 2-CAPSULE WOKWI ARDUINO UNO R3 SIMULATION
 * ============================================================================
 *  Wokwi Hardware (pre-wired in diagram.json):
 *    - 1x Arduino Uno R3 (wokwi-arduino-uno)
 *    - 2x Stepper Motors (Capsule 1 & Capsule 2) via A4988 STEP/DIR Drivers
 *    - 1x IR Pill Sensor on Pin D2 (INT0) — simulated with yellow "IR PILL"
 *         button (click button or press 'P' as a pill drops through the chute)
 *    - 1x 16x2 I2C LCD (SDA=A4, SCL=A5, addr 0x27)
 *    - 5x Interface Pushbuttons: UP, DOWN, OK, BACK, MANUAL
 *         (Keyboard shortcuts: ArrowUp, ArrowDown, Enter, Escape, M)
 *
 *  Wokwi Library (libraries.txt):
 *    - LiquidCrystal I2C
 *
 *  Features:
 *    1. Interactive LCD Menu:
 *       - 1. Manual Dispense (Capsule 1, Capsule 2, or Both + Qty 1..10)
 *       - 2. Set Schedule (4 schedules: ON/OFF, Capsule, HH:MM, Qty,
 *            Daily / Mon-Fri / Sat-Sun / Custom S-M-T-W-T-F-S days)
 *       - 3. Loosen Pills (aggressive CW <-> CCW shaking to clear jams)
 *       - 4. Pill Count (inventory 0..200, auto-decrements, LOW warning <= 14)
 *       - 5. Set Clock (Day + HH:MM for built-in millis() software clock)
 *       - 6. Sim Speed (1x Real / 10x Fast / 60x Demo to test schedules fast!)
 *    2. Motor & IR Verification:
 *       - Motor spins once per pill requested (200 steps = 360 deg).
 *       - If IR sensor does NOT detect a pill coming out, motor automatically
 *         spins ONCE MORE to retry.
 *       - Aggressive CW <-> CCW loosen function available from menu & Serial.
 *    3. EEPROM persistence + Serial Monitor commands (115200 baud).
 * ============================================================================
 */

#include <Wire.h>
#include <EEPROM.h>
#include <LiquidCrystal_I2C.h>

// ============================================================================
//  CONFIGURATION & PINOUT (MATCHES diagram.json)
// ============================================================================

#define NUM_CAPSULES            2
#define NUM_SCHEDULES           4
#define MAX_DOSE_QTY            10
#define MAX_INVENTORY           200
#define LOW_SUPPLY_THRESHOLD    14

// I2C LCD (16x2 default; change to 20 and 4 if using wokwi-lcd2004)
#define LCD_I2C_ADDR            0x27
#define LCD_COLS                16
#define LCD_ROWS                2

// Stepper Motor 1 (Capsule 1) -> A4988 #1
#define M1_STEP_PIN             4
#define M1_DIR_PIN              5

// Stepper Motor 2 (Capsule 2) -> A4988 #2
#define M2_STEP_PIN             6
#define M2_DIR_PIN              7

// Stepper Motion Tuning (tuned for clearly visible animation in Wokwi)
#define STEPS_PER_DISPENSE      200   // 200 steps = 1 full 360-deg revolution
#define DISPENSE_STEP_DELAY_US  8000  // ~1.6s per full revolution in Wokwi

// Aggressive CW/CCW Pill-Loosening ("Unjam") Tuning
#define LOOSEN_CYCLES           6     // Number of aggressive CW/CCW oscillations
#define LOOSEN_SWEEP_STEPS      45    // Sharp sweep angle (~81 deg)
#define LOOSEN_STEP_DELAY_US    3000  // Fast, punchy shaking speed
#define LOOSEN_DIR_PAUSE_MS     40    // Brief reversal pause

// Automatic retry count when IR sensor doesn't detect a pill
#define MAX_RETRY_SPINS         1

// IR Sensor (shared chute) on Pin D2 (hardware interrupt INT0)
#define IR_SENSOR_PIN           2
#define IR_ACTIVE_LOW           true  // LOW when IR pill button/beam triggers
#define IR_DEBOUNCE_MS          40
#define PILL_DROP_WAIT_MS       1800  // Time after spin to click IR PILL in Wokwi

// Interface Pushbuttons (wired to GND, internal pull-ups enabled)
#define BTN_UP_PIN              A0    // Keyboard: ArrowUp
#define BTN_DOWN_PIN            A1    // Keyboard: ArrowDown
#define BTN_SELECT_PIN          A2    // Keyboard: Enter
#define BTN_BACK_PIN            A3    // Keyboard: Escape
#define BTN_MANUAL_PIN          3     // Keyboard: M
#define BTN_DEBOUNCE_MS         40

#define SERIAL_BAUD             115200

// ============================================================================
//  A4988 STEPPER MOTOR DRIVER CLASS
// ============================================================================

class StepperA4988 {
public:
  StepperA4988(uint8_t stepPin, uint8_t dirPin)
      : _stepPin(stepPin), _dirPin(dirPin) {}

  void begin() {
    pinMode(_stepPin, OUTPUT);
    pinMode(_dirPin, OUTPUT);
    digitalWrite(_stepPin, LOW);
    digitalWrite(_dirPin, HIGH);
  }

  // Single step: dir = +1 (CW) or -1 (CCW)
  void stepOne(int8_t dir, unsigned int stepDelayUs) {
    digitalWrite(_dirPin, (dir >= 0) ? HIGH : LOW);
    digitalWrite(_stepPin, HIGH);
    delayMicroseconds(stepDelayUs / 2);
    digitalWrite(_stepPin, LOW);
    delayMicroseconds(stepDelayUs / 2);
  }

  // Move N steps (positive = CW, negative = CCW)
  void moveSteps(int steps, unsigned int stepDelayUs) {
    int8_t dir = (steps >= 0) ? 1 : -1;
    int count = abs(steps);
    digitalWrite(_dirPin, (dir >= 0) ? HIGH : LOW);
    for (int i = 0; i < count; i++) {
      digitalWrite(_stepPin, HIGH);
      delayMicroseconds(stepDelayUs / 2);
      digitalWrite(_stepPin, LOW);
      delayMicroseconds(stepDelayUs / 2);
    }
  }

  // Aggressively oscillate CW and CCW to break up clumped/jammed pills
  void loosenPills(uint8_t cycles, int sweepSteps, unsigned int stepDelayUs,
                   unsigned int dirPauseMs) {
    for (uint8_t c = 0; c < cycles; c++) {
      int currentSweep = (c % 2 == 0) ? sweepSteps : (sweepSteps + sweepSteps / 2);

      // Aggressive clockwise burst
      moveSteps(currentSweep, stepDelayUs);
      delay(dirPauseMs);

      // Aggressive counter-clockwise burst (slightly further to jolt pills)
      moveSteps(-(currentSweep + 8), stepDelayUs);
      delay(dirPauseMs);

      // Snap back to keep overall position centered
      moveSteps(8, stepDelayUs);
    }
  }

private:
  uint8_t _stepPin;
  uint8_t _dirPin;
};

// ============================================================================
//  DATA STRUCTURES & PERSISTENT STORAGE
// ============================================================================

struct Schedule {
  uint8_t enabled;       // 0 = OFF, 1 = ON
  uint8_t capsule;       // 0 = Capsule 1, 1 = Capsule 2
  uint8_t hour;          // 0..23
  uint8_t minute;        // 0..59
  uint8_t quantity;      // 1..MAX_DOSE_QTY
  uint8_t dayMask;       // Bit 0=Sun, 1=Mon, 2=Tue, 3=Wed, 4=Thu, 5=Fri, 6=Sat
};

struct SavedData {
  uint16_t magic;
  uint16_t inventory[NUM_CAPSULES];
  Schedule schedules[NUM_SCHEDULES];
  uint8_t  checksum;
};

static const uint16_t EEPROM_MAGIC = 0x5046;

const char DAY_NAMES[7][4] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
const char DAY_SHORT[7]    = {'S', 'M', 'T', 'W', 'T', 'F', 'S'};

static const uint8_t MASK_DAILY    = 0x7F; // Sun..Sat
static const uint8_t MASK_WEEKDAYS = 0x3E; // Mon..Fri
static const uint8_t MASK_WEEKENDS = 0x41; // Sun, Sat

// ============================================================================
//  HARDWARE OBJECTS & GLOBAL STATE
// ============================================================================

LiquidCrystal_I2C lcd(LCD_I2C_ADDR, LCD_COLS, LCD_ROWS);

StepperA4988 motors[NUM_CAPSULES] = {
  StepperA4988(M1_STEP_PIN, M1_DIR_PIN),
  StepperA4988(M2_STEP_PIN, M2_DIR_PIN)
};

SavedData store;

// Built-in millis() software clock (starts MON 08:00:00)
// simSpeed: 1 = Real time (1s/s), 10 = Fast (10s/s), 60 = Demo (1 min/s)
struct SoftClock {
  uint8_t dayOfWeek;     // 0=Sun .. 6=Sat
  uint8_t hour;          // 0..23
  uint8_t minute;        // 0..59
  uint8_t second;        // 0..59
  uint8_t simSpeed;      // 1, 10, or 60
  unsigned long lastTickMs;
} softClock = {1, 8, 0, 0, 1, 0};

int16_t lastTriggeredMin[NUM_SCHEDULES] = {-1, -1, -1, -1};

// IR sensor hardware interrupt flags
volatile bool irArmed = false;
volatile bool irPillDetected = false;
volatile unsigned long irLastTriggerMs = 0;

// ============================================================================
//  BUTTON HANDLING
// ============================================================================

enum ButtonId : uint8_t {
  BTN_NONE = 0,
  BTN_UP,
  BTN_DOWN,
  BTN_SELECT,
  BTN_BACK,
  BTN_MANUAL
};

struct ButtonState {
  uint8_t pin;
  bool lastReading;
  bool stableState;
  unsigned long lastChangeMs;
};

ButtonState buttons[5] = {
  {BTN_UP_PIN,     HIGH, HIGH, 0},
  {BTN_DOWN_PIN,   HIGH, HIGH, 0},
  {BTN_SELECT_PIN, HIGH, HIGH, 0},
  {BTN_BACK_PIN,   HIGH, HIGH, 0},
  {BTN_MANUAL_PIN, HIGH, HIGH, 0}
};

ButtonId serialInjectedBtn = BTN_NONE;

// ============================================================================
//  UI / MENU STATE MACHINE
// ============================================================================

enum ScreenState : uint8_t {
  SCR_HOME = 0,
  SCR_MAIN_MENU,
  SCR_MANUAL_CAP,
  SCR_MANUAL_QTY,
  SCR_MANUAL_CONFIRM,
  SCR_SCHED_LIST,
  SCR_SCHED_EDIT_FIELD,
  SCR_SCHED_EDIT_CUSTOM_DAYS,
  SCR_LOOSEN_SELECT,
  SCR_INV_SELECT,
  SCR_INV_EDIT,
  SCR_CLOCK_EDIT,
  SCR_SIM_SPEED
};

ScreenState currentScreen = SCR_HOME;
bool screenDirty = true;
unsigned long lastClockRedrawMs = 0;

uint8_t mainMenuIdx = 0;
static const uint8_t MAIN_MENU_COUNT = 6;

uint8_t manualCapChoice = 0; // 0=Cap 1, 1=Cap 2, 2=Both
uint8_t manualQty = 1;

uint8_t selectedSchedIdx = 0;
uint8_t schedFieldIdx = 0;   // 0=ON/OFF, 1=Cap, 2=Hour, 3=Min, 4=Qty, 5=Days, 6=Save
uint8_t schedDayMode = 0;    // 0=Daily, 1=Mon-Fri, 2=Sat-Sun, 3=Custom...
uint8_t customDayCursor = 0;
Schedule editSched;

uint8_t loosenChoice = 0;    // 0=Cap 1, 1=Cap 2, 2=Both
uint8_t invCapIdx = 0;
int16_t invEditVal = 30;

uint8_t clockFieldIdx = 0;   // 0=Day, 1=Hour, 2=Min
uint8_t editDay = 1, editHour = 8, editMin = 0;

char serialBuf[44];
uint8_t serialBufIdx = 0;

// ============================================================================
//  FORWARD DECLARATIONS
// ============================================================================
void updateSoftClock();
void checkSchedules();
bool dispenseSinglePill(uint8_t capsuleIdx);
uint8_t dispensePills(uint8_t capsuleIdx, uint8_t qty, const char* reason);
void loosenCapsule(uint8_t capsuleIdx);
void loadSettings();
void saveSettings();
void renderScreen();
void handleButton(ButtonId btn);
void pollSerial();
void printStatusToSerial();

// ============================================================================
//  IR SENSOR INTERRUPT SERVICE ROUTINE (PIN D2 / INT0)
// ============================================================================

void onIrSensorInterrupt() {
  if (!irArmed) return;

  unsigned long now = millis();
  if (now - irLastTriggerMs < IR_DEBOUNCE_MS) return;

  bool pinState = digitalRead(IR_SENSOR_PIN);
  bool active = IR_ACTIVE_LOW ? (pinState == LOW) : (pinState == HIGH);
  if (active) {
    irLastTriggerMs = now;
    irPillDetected = true;
  }
}

void armIrSensor() {
  noInterrupts();
  irPillDetected = false;
  irLastTriggerMs = 0;
  irArmed = true;
  interrupts();
}

void disarmIrSensor() {
  noInterrupts();
  irArmed = false;
  interrupts();
}

bool checkIrDetected() {
  noInterrupts();
  bool detected = irPillDetected;
  interrupts();
  return detected;
}

// ============================================================================
//  LCD HELPER UTILITIES
// ============================================================================

void printTwoDigits(uint8_t val) {
  if (val < 10) lcd.print('0');
  lcd.print(val);
}

void printTwoDigitsSerial(uint8_t val) {
  if (val < 10) Serial.print('0');
  Serial.print(val);
}

void showStatusMessage(const __FlashStringHelper* line1,
                       const __FlashStringHelper* line2,
                       uint16_t holdMs) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(line1);
  if (line2 != nullptr && LCD_ROWS >= 2) {
    lcd.setCursor(0, 1);
    lcd.print(line2);
  }
  if (holdMs > 0) {
    delay(holdMs);
    softClock.lastTickMs = millis();
  }
}

// ============================================================================
//  EEPROM PERSISTENCE
// ============================================================================

uint8_t computeChecksum(const SavedData& data) {
  const uint8_t* ptr = reinterpret_cast<const uint8_t*>(&data);
  uint8_t sum = 0;
  for (size_t i = 0; i < sizeof(SavedData) - 1; i++) {
    sum ^= ptr[i];
  }
  return sum;
}

void initDefaultSettings() {
  store.magic = EEPROM_MAGIC;
  store.inventory[0] = 30;
  store.inventory[1] = 30;

  // Schedule 1: Capsule 1, Daily at 08:01, 1 pill (ON by default for quick demo!)
  store.schedules[0] = {1, 0, 8,  1, 1, MASK_DAILY};
  // Schedule 2: Capsule 2, Daily at 08:02, 2 pills (OFF until enabled)
  store.schedules[1] = {0, 1, 8,  2, 2, MASK_DAILY};
  // Schedule 3: Capsule 1, Weekdays (Mon-Fri) at 20:00, 1 pill
  store.schedules[2] = {0, 0, 20, 0, 1, MASK_WEEKDAYS};
  // Schedule 4: Capsule 2, Weekly (Mon only) at 20:00, 1 pill
  store.schedules[3] = {0, 1, 20, 0, 1, (uint8_t)(1 << 1)};

  store.checksum = computeChecksum(store);
}

void loadSettings() {
  EEPROM.get(0, store);
  if (store.magic != EEPROM_MAGIC || store.checksum != computeChecksum(store)) {
    initDefaultSettings();
    saveSettings();
    Serial.println(F("[EEPROM] Initialized default 2-capsule settings."));
  } else {
    Serial.println(F("[EEPROM] Loaded saved schedules and pill counts."));
  }
}

void saveSettings() {
  store.magic = EEPROM_MAGIC;
  store.checksum = computeChecksum(store);
  EEPROM.put(0, store);
}

// ============================================================================
//  SOFTWARE CLOCK (SUPPORTS 1x, 10x, 60x SIM SPEED FOR EASY WOKWI DEMOS)
// ============================================================================

void updateSoftClock() {
  unsigned long msPerSimSec = 1000UL / softClock.simSpeed;
  if (msPerSimSec < 10UL) msPerSimSec = 10UL;

  unsigned long now = millis();
  // Advance at most 60 simulated seconds per call so we never skip over a minute
  uint8_t maxSteps = 60;
  while ((now - softClock.lastTickMs >= msPerSimSec) && maxSteps > 0) {
    softClock.lastTickMs += msPerSimSec;
    maxSteps--;
    softClock.second++;
    if (softClock.second >= 60) {
      softClock.second = 0;
      softClock.minute++;
      if (softClock.minute >= 60) {
        softClock.minute = 0;
        softClock.hour++;
        if (softClock.hour >= 24) {
          softClock.hour = 0;
          softClock.dayOfWeek = (softClock.dayOfWeek + 1) % 7;
        }
      }
      // Return right on a new minute so checkSchedules() runs immediately!
      break;
    }
  }
}

// ============================================================================
//  MOTOR CONTROL & DISPENSING ENGINE
// ============================================================================

// Spins motor once while monitoring IR sensor, then waits briefly for pill drop.
bool spinOnceAndCheckIr(uint8_t capsuleIdx) {
  armIrSensor();

  // Spin motor ONE full dispense cycle (360 deg = 200 steps)
  for (int s = 0; s < STEPS_PER_DISPENSE; s++) {
    motors[capsuleIdx].stepOne(1, DISPENSE_STEP_DELAY_US);
  }

  // Wait briefly for pill to pass the IR sensor (click yellow IR PILL or 'P')
  unsigned long waitStart = millis();
  while (millis() - waitStart < PILL_DROP_WAIT_MS) {
    if (checkIrDetected()) {
      break;
    }
    bool pinState = digitalRead(IR_SENSOR_PIN);
    bool active = IR_ACTIVE_LOW ? (pinState == LOW) : (pinState == HIGH);
    if (active) {
      delay(5);
      pinState = digitalRead(IR_SENSOR_PIN);
      active = IR_ACTIVE_LOW ? (pinState == LOW) : (pinState == HIGH);
      if (active) {
        irPillDetected = true;
        break;
      }
    }
    delay(5);
  }

  bool detected = checkIrDetected();
  disarmIrSensor();
  return detected;
}

// Dispense ONE pill:
//   1. Motor spins once.
//   2. If IR sensor didn't detect a pill coming out, motor spins ONCE MORE.
bool dispenseSinglePill(uint8_t capsuleIdx) {
  if (capsuleIdx >= NUM_CAPSULES) return false;

  Serial.print(F("[DISPENSE] Capsule "));
  Serial.print(capsuleIdx + 1);
  Serial.println(F(": Spinning once... (Click yellow IR PILL or press 'P' to confirm)"));

  if (spinOnceAndCheckIr(capsuleIdx)) {
    Serial.println(F("[IR] Pill detected on first spin!"));
    return true;
  }

  // IR did NOT detect a pill -> automatically spin once more
  for (uint8_t retry = 1; retry <= MAX_RETRY_SPINS; retry++) {
    Serial.print(F("[IR] No pill detected! Spinning once more (retry "));
    Serial.print(retry);
    Serial.print('/');
    Serial.print(MAX_RETRY_SPINS);
    Serial.println(F(")..."));

    lcd.setCursor(0, 1);
    lcd.print(F("No pill! Retry.."));

    if (spinOnceAndCheckIr(capsuleIdx)) {
      Serial.println(F("[IR] Pill detected on retry spin!"));
      return true;
    }
  }

  Serial.print(F("[WARN] Capsule "));
  Serial.print(capsuleIdx + 1);
  Serial.println(F(": No pill detected after retry (jammed or empty)."));
  return false;
}

uint8_t dispensePills(uint8_t capsuleIdx, uint8_t qty, const char* reason) {
  if (capsuleIdx >= NUM_CAPSULES || qty == 0) return 0;

  uint8_t confirmed = 0;

  for (uint8_t i = 1; i <= qty; i++) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(reason);
    lcd.print(F(" Cap "));
    lcd.print(capsuleIdx + 1);

    lcd.setCursor(0, 1);
    lcd.print(F("Pill "));
    lcd.print(i);
    lcd.print('/');
    lcd.print(qty);
    lcd.print(F(" Spin..."));

    bool ok = dispenseSinglePill(capsuleIdx);
    if (ok) {
      confirmed++;
      if (store.inventory[capsuleIdx] > 0) {
        store.inventory[capsuleIdx]--;
      }
      lcd.setCursor(0, 1);
      lcd.print(F("Pill "));
      lcd.print(i);
      lcd.print('/');
      lcd.print(qty);
      lcd.print(F(" OK!    "));
      delay(500);
    } else {
      lcd.setCursor(0, 1);
      lcd.print(F("ERR:Jam/Empty!  "));
      delay(1400);
      break;
    }
  }

  saveSettings();

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(F("Cap "));
  lcd.print(capsuleIdx + 1);
  lcd.print(F(" Done: "));
  lcd.print(confirmed);
  lcd.print('/');
  lcd.print(qty);

  lcd.setCursor(0, 1);
  if (confirmed < qty) {
    lcd.print(F("Try Loosen Pills"));
  } else if (store.inventory[capsuleIdx] <= LOW_SUPPLY_THRESHOLD) {
    lcd.print(F("LOW SUPPLY: "));
    lcd.print(store.inventory[capsuleIdx]);
  } else {
    lcd.print(F("Left: "));
    lcd.print(store.inventory[capsuleIdx]);
    lcd.print(F(" pills"));
  }
  delay(1400);

  // Resync clock tick so fast simSpeed doesn't jump ahead after dispensing
  softClock.lastTickMs = millis();
  screenDirty = true;
  return confirmed;
}

// Aggressive CW and CCW oscillation to loosen stuck pills
void loosenCapsule(uint8_t capsuleIdx) {
  if (capsuleIdx >= NUM_CAPSULES) return;

  Serial.print(F("[LOOSEN] Aggressively spinning Capsule "));
  Serial.print(capsuleIdx + 1);
  Serial.println(F(" CW <-> CCW..."));

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(F("Loosening Cap "));
  lcd.print(capsuleIdx + 1);
  lcd.setCursor(0, 1);
  lcd.print(F("CW <-> CCW ...  "));

  motors[capsuleIdx].loosenPills(
      LOOSEN_CYCLES,
      LOOSEN_SWEEP_STEPS,
      LOOSEN_STEP_DELAY_US,
      LOOSEN_DIR_PAUSE_MS);

  lcd.setCursor(0, 1);
  lcd.print(F("Loosen Complete!"));
  delay(900);

  softClock.lastTickMs = millis();
  Serial.println(F("[LOOSEN] Complete."));
  screenDirty = true;
}

// ============================================================================
//  WEEKLY / DAILY SCHEDULER CHECK
// ============================================================================

void checkSchedules() {
  int16_t currentDayMinute = (int16_t)softClock.hour * 60 + softClock.minute;
  uint8_t todayBit = (uint8_t)(1 << softClock.dayOfWeek);

  for (uint8_t i = 0; i < NUM_SCHEDULES; i++) {
    const Schedule& sc = store.schedules[i];
    if (!sc.enabled) continue;
    if ((sc.dayMask & todayBit) == 0) continue;

    if (sc.hour == softClock.hour && sc.minute == softClock.minute) {
      if (lastTriggeredMin[i] != currentDayMinute) {
        lastTriggeredMin[i] = currentDayMinute;

        Serial.print(F("[SCHED] Firing Schedule #"));
        Serial.print(i + 1);
        Serial.print(F(" -> Capsule "));
        Serial.print(sc.capsule + 1);
        Serial.print(F(" x"));
        Serial.println(sc.quantity);

        dispensePills(sc.capsule, sc.quantity, "AUTO");
        currentScreen = SCR_HOME;
        screenDirty = true;
      }
    } else {
      // Clear guard once clock moves to a different minute so it fires next day
      lastTriggeredMin[i] = -1;
    }
  }
}

// ============================================================================
//  BUTTON POLLING WITH DEBOUNCE
// ============================================================================

ButtonId readButtonPress() {
  if (serialInjectedBtn != BTN_NONE) {
    ButtonId b = serialInjectedBtn;
    serialInjectedBtn = BTN_NONE;
    return b;
  }

  unsigned long now = millis();
  for (uint8_t i = 0; i < 5; i++) {
    bool reading = digitalRead(buttons[i].pin);
    if (reading != buttons[i].lastReading) {
      buttons[i].lastChangeMs = now;
      buttons[i].lastReading = reading;
    }
    if ((now - buttons[i].lastChangeMs) >= BTN_DEBOUNCE_MS) {
      if (reading != buttons[i].stableState) {
        buttons[i].stableState = reading;
        if (reading == LOW) {
          return static_cast<ButtonId>(i + 1);
        }
      }
    }
  }
  return BTN_NONE;
}

// ============================================================================
//  LCD INTERFACE RENDERING
// ============================================================================

void renderHomeScreen() {
  lcd.setCursor(0, 0);
  lcd.print(DAY_NAMES[softClock.dayOfWeek]);
  lcd.print(' ');
  printTwoDigits(softClock.hour);
  lcd.print(':');
  printTwoDigits(softClock.minute);
  lcd.print(':');
  printTwoDigits(softClock.second);

  bool lowSupply = (store.inventory[0] <= LOW_SUPPLY_THRESHOLD) ||
                   (store.inventory[1] <= LOW_SUPPLY_THRESHOLD);
  if (lowSupply) {
    lcd.print(F(" LOW"));
  } else if (softClock.simSpeed == 60) {
    lcd.print(F(" 60x"));
  } else if (softClock.simSpeed == 10) {
    lcd.print(F(" 10x"));
  } else {
    lcd.print(F(" OK "));
  }

  lcd.setCursor(0, 1);
  lcd.print(F("C1:"));
  lcd.print(store.inventory[0]);
  if (store.inventory[0] < 10) lcd.print(F("  "));
  else if (store.inventory[0] < 100) lcd.print(' ');

  lcd.print(F(" C2:"));
  lcd.print(store.inventory[1]);
  if (store.inventory[1] < 10) lcd.print(F("  "));
  else if (store.inventory[1] < 100) lcd.print(' ');

  lcd.print(F(" MENU"));
}

void renderScreen() {
  if (!screenDirty) return;
  screenDirty = false;

  if (currentScreen == SCR_HOME) {
    lcd.clear();
    renderHomeScreen();
    return;
  }

  lcd.clear();

  switch (currentScreen) {
    case SCR_MAIN_MENU:
      lcd.setCursor(0, 0);
      lcd.print(F("== MAIN MENU =="));
      lcd.setCursor(0, 1);
      lcd.print('>');
      switch (mainMenuIdx) {
        case 0: lcd.print(F("1.Manual Disp ")); break;
        case 1: lcd.print(F("2.Set Schedule")); break;
        case 2: lcd.print(F("3.Loosen Pills")); break;
        case 3: lcd.print(F("4.Pill Count  ")); break;
        case 4: lcd.print(F("5.Set Clock   ")); break;
        case 5: lcd.print(F("6.Sim Speed   ")); break;
      }
      break;

    case SCR_MANUAL_CAP:
      lcd.setCursor(0, 0);
      lcd.print(F("Manual: Pick Cap"));
      lcd.setCursor(0, 1);
      lcd.print('>');
      if (manualCapChoice == 0)      lcd.print(F("Capsule 1      "));
      else if (manualCapChoice == 1) lcd.print(F("Capsule 2      "));
      else                           lcd.print(F("Both (Cap 1&2) "));
      break;

    case SCR_MANUAL_QTY:
      lcd.setCursor(0, 0);
      if (manualCapChoice == 0)      lcd.print(F("Cap 1: How many?"));
      else if (manualCapChoice == 1) lcd.print(F("Cap 2: How many?"));
      else                           lcd.print(F("Both: Qty each? "));
      lcd.setCursor(0, 1);
      lcd.print(F("Qty: "));
      lcd.print(manualQty);
      lcd.print(F("  (OK=Next)"));
      break;

    case SCR_MANUAL_CONFIRM:
      lcd.setCursor(0, 0);
      lcd.print(F("Dispense "));
      lcd.print(manualQty);
      lcd.print(F(" from"));
      lcd.setCursor(0, 1);
      if (manualCapChoice == 0)      lcd.print(F("Cap 1?  OK / BCK"));
      else if (manualCapChoice == 1) lcd.print(F("Cap 2?  OK / BCK"));
      else                           lcd.print(F("Both?   OK / BCK"));
      break;

    case SCR_SCHED_LIST: {
      const Schedule& sc = store.schedules[selectedSchedIdx];
      lcd.setCursor(0, 0);
      lcd.print(F("Sched #"));
      lcd.print(selectedSchedIdx + 1);
      lcd.print(sc.enabled ? F(" [ON] ") : F(" [OFF]"));
      lcd.setCursor(0, 1);
      lcd.print('C');
      lcd.print(sc.capsule + 1);
      lcd.print(' ');
      printTwoDigits(sc.hour);
      lcd.print(':');
      printTwoDigits(sc.minute);
      lcd.print(F(" x"));
      lcd.print(sc.quantity);
      lcd.print(F(" OK"));
      break;
    }

    case SCR_SCHED_EDIT_FIELD:
      lcd.setCursor(0, 0);
      lcd.print(F("Edit Sched #"));
      lcd.print(selectedSchedIdx + 1);
      lcd.setCursor(0, 1);
      switch (schedFieldIdx) {
        case 0:
          lcd.print(F("State: "));
          lcd.print(editSched.enabled ? F("ON ") : F("OFF"));
          break;
        case 1:
          lcd.print(F("Pill : Capsule "));
          lcd.print(editSched.capsule + 1);
          break;
        case 2:
          lcd.print(F("Hour : "));
          printTwoDigits(editSched.hour);
          lcd.print(F(" (24h)"));
          break;
        case 3:
          lcd.print(F("Min  : "));
          printTwoDigits(editSched.minute);
          break;
        case 4:
          lcd.print(F("Qty  : "));
          lcd.print(editSched.quantity);
          lcd.print(F(" pill(s)"));
          break;
        case 5:
          lcd.print(F("Days : "));
          if (schedDayMode == 0)      lcd.print(F("Daily   "));
          else if (schedDayMode == 1) lcd.print(F("Mon-Fri "));
          else if (schedDayMode == 2) lcd.print(F("Sat-Sun "));
          else                        lcd.print(F("Custom.."));
          break;
        case 6:
          lcd.print(F(">> SAVE SCHED <<"));
          break;
      }
      break;

    case SCR_SCHED_EDIT_CUSTOM_DAYS:
      lcd.setCursor(0, 0);
      lcd.print(F("Days: "));
      for (uint8_t d = 0; d < 7; d++) {
        lcd.print((editSched.dayMask & (1 << d)) ? DAY_SHORT[d] : '-');
      }
      lcd.setCursor(0, 1);
      lcd.print(DAY_NAMES[customDayCursor]);
      lcd.print((editSched.dayMask & (1 << customDayCursor)) ? F(":ON ") : F(":OFF"));
      lcd.print(F(" UP/DN OK"));
      break;

    case SCR_LOOSEN_SELECT:
      lcd.setCursor(0, 0);
      lcd.print(F("Loosen/Unjam Cap"));
      lcd.setCursor(0, 1);
      lcd.print('>');
      if (loosenChoice == 0)      lcd.print(F("Capsule 1      "));
      else if (loosenChoice == 1) lcd.print(F("Capsule 2      "));
      else                        lcd.print(F("Both (Cap 1&2) "));
      break;

    case SCR_INV_SELECT:
      lcd.setCursor(0, 0);
      lcd.print(F("Set Pill Count:"));
      lcd.setCursor(0, 1);
      lcd.print(F(">Cap "));
      lcd.print(invCapIdx + 1);
      lcd.print(F(" (Now:"));
      lcd.print(store.inventory[invCapIdx]);
      lcd.print(')');
      break;

    case SCR_INV_EDIT:
      lcd.setCursor(0, 0);
      lcd.print(F("Cap "));
      lcd.print(invCapIdx + 1);
      lcd.print(F(" Pill Count"));
      lcd.setCursor(0, 1);
      lcd.print(F("Pills: "));
      lcd.print(invEditVal);
      lcd.print(F(" OK=Save"));
      break;

    case SCR_CLOCK_EDIT:
      lcd.setCursor(0, 0);
      lcd.print(F("Set Clock "));
      lcd.print(DAY_NAMES[editDay]);
      lcd.print(' ');
      printTwoDigits(editHour);
      lcd.print(':');
      printTwoDigits(editMin);
      lcd.setCursor(0, 1);
      if (clockFieldIdx == 0)      lcd.print(F("Edit: DAY  UP/DN"));
      else if (clockFieldIdx == 1) lcd.print(F("Edit: HOUR UP/DN"));
      else                         lcd.print(F("Edit: MIN  OK=SV"));
      break;

    case SCR_SIM_SPEED:
      lcd.setCursor(0, 0);
      lcd.print(F("Clock Sim Speed:"));
      lcd.setCursor(0, 1);
      if (softClock.simSpeed == 1)       lcd.print(F(">1x (Real Time) "));
      else if (softClock.simSpeed == 10) lcd.print(F(">10x (1m = 6s)  "));
      else                               lcd.print(F(">60x (1m = 1s)  "));
      break;

    default:
      break;
  }
}

// ============================================================================
//  BUTTON NAVIGATION LOGIC
// ============================================================================

uint8_t detectDayMode(uint8_t mask) {
  if (mask == MASK_DAILY)    return 0;
  if (mask == MASK_WEEKDAYS) return 1;
  if (mask == MASK_WEEKENDS) return 2;
  return 3; // Custom
}

void handleButton(ButtonId btn) {
  if (btn == BTN_NONE) return;

  if (btn == BTN_MANUAL) {
    manualCapChoice = 0;
    manualQty = 1;
    currentScreen = SCR_MANUAL_CAP;
    screenDirty = true;
    return;
  }

  switch (currentScreen) {
    case SCR_HOME:
      if (btn == BTN_SELECT) {
        currentScreen = SCR_MAIN_MENU;
        screenDirty = true;
      }
      break;

    case SCR_MAIN_MENU:
      if (btn == BTN_UP) {
        mainMenuIdx = (mainMenuIdx + MAIN_MENU_COUNT - 1) % MAIN_MENU_COUNT;
      } else if (btn == BTN_DOWN) {
        mainMenuIdx = (mainMenuIdx + 1) % MAIN_MENU_COUNT;
      } else if (btn == BTN_BACK) {
        currentScreen = SCR_HOME;
      } else if (btn == BTN_SELECT) {
        switch (mainMenuIdx) {
          case 0:
            manualCapChoice = 0;
            manualQty = 1;
            currentScreen = SCR_MANUAL_CAP;
            break;
          case 1:
            currentScreen = SCR_SCHED_LIST;
            break;
          case 2:
            loosenChoice = 0;
            currentScreen = SCR_LOOSEN_SELECT;
            break;
          case 3:
            invCapIdx = 0;
            currentScreen = SCR_INV_SELECT;
            break;
          case 4:
            editDay = softClock.dayOfWeek;
            editHour = softClock.hour;
            editMin = softClock.minute;
            clockFieldIdx = 0;
            currentScreen = SCR_CLOCK_EDIT;
            break;
          case 5:
            currentScreen = SCR_SIM_SPEED;
            break;
        }
      }
      screenDirty = true;
      break;

    case SCR_MANUAL_CAP:
      if (btn == BTN_UP)          manualCapChoice = (manualCapChoice + 2) % 3;
      else if (btn == BTN_DOWN)   manualCapChoice = (manualCapChoice + 1) % 3;
      else if (btn == BTN_BACK)   currentScreen = SCR_MAIN_MENU;
      else if (btn == BTN_SELECT) currentScreen = SCR_MANUAL_QTY;
      screenDirty = true;
      break;

    case SCR_MANUAL_QTY:
      if (btn == BTN_UP && manualQty < MAX_DOSE_QTY) manualQty++;
      else if (btn == BTN_DOWN && manualQty > 1)     manualQty--;
      else if (btn == BTN_BACK)   currentScreen = SCR_MANUAL_CAP;
      else if (btn == BTN_SELECT) currentScreen = SCR_MANUAL_CONFIRM;
      screenDirty = true;
      break;

    case SCR_MANUAL_CONFIRM:
      if (btn == BTN_BACK) {
        currentScreen = SCR_MANUAL_QTY;
      } else if (btn == BTN_SELECT) {
        if (manualCapChoice == 0) {
          dispensePills(0, manualQty, "MAN");
        } else if (manualCapChoice == 1) {
          dispensePills(1, manualQty, "MAN");
        } else {
          dispensePills(0, manualQty, "MAN");
          dispensePills(1, manualQty, "MAN");
        }
        currentScreen = SCR_HOME;
      }
      screenDirty = true;
      break;

    case SCR_SCHED_LIST:
      if (btn == BTN_UP) {
        selectedSchedIdx = (selectedSchedIdx + NUM_SCHEDULES - 1) % NUM_SCHEDULES;
      } else if (btn == BTN_DOWN) {
        selectedSchedIdx = (selectedSchedIdx + 1) % NUM_SCHEDULES;
      } else if (btn == BTN_BACK) {
        currentScreen = SCR_MAIN_MENU;
      } else if (btn == BTN_SELECT) {
        editSched = store.schedules[selectedSchedIdx];
        schedDayMode = detectDayMode(editSched.dayMask);
        schedFieldIdx = 0;
        currentScreen = SCR_SCHED_EDIT_FIELD;
      }
      screenDirty = true;
      break;

    case SCR_SCHED_EDIT_FIELD:
      if (btn == BTN_UP || btn == BTN_DOWN) {
        int8_t delta = (btn == BTN_UP) ? 1 : -1;
        switch (schedFieldIdx) {
          case 0: editSched.enabled = !editSched.enabled; break;
          case 1: editSched.capsule = (editSched.capsule + 1) % NUM_CAPSULES; break;
          case 2: editSched.hour = (editSched.hour + 24 + delta) % 24; break;
          case 3: editSched.minute = (editSched.minute + 60 + delta) % 60; break;
          case 4:
            if (delta > 0 && editSched.quantity < MAX_DOSE_QTY) editSched.quantity++;
            else if (delta < 0 && editSched.quantity > 1)       editSched.quantity--;
            break;
          case 5:
            schedDayMode = (schedDayMode + 4 + delta) % 4;
            if (schedDayMode == 0)      editSched.dayMask = MASK_DAILY;
            else if (schedDayMode == 1) editSched.dayMask = MASK_WEEKDAYS;
            else if (schedDayMode == 2) editSched.dayMask = MASK_WEEKENDS;
            break;
          case 6:
            if (delta < 0) schedFieldIdx = 5;
            break;
        }
      } else if (btn == BTN_BACK) {
        if (schedFieldIdx > 0) schedFieldIdx--;
        else currentScreen = SCR_SCHED_LIST;
      } else if (btn == BTN_SELECT) {
        if (schedFieldIdx == 5 && schedDayMode == 3) {
          // Only enter 7-day picker when user explicitly picks "Custom.."
          customDayCursor = 0;
          currentScreen = SCR_SCHED_EDIT_CUSTOM_DAYS;
        } else if (schedFieldIdx < 6) {
          schedFieldIdx++;
        } else {
          // Save schedule to RAM & EEPROM and jump straight to Home!
          store.schedules[selectedSchedIdx] = editSched;
          lastTriggeredMin[selectedSchedIdx] = -1;
          saveSettings();
          Serial.print(F("[SCHED] Saved #"));
          Serial.print(selectedSchedIdx + 1);
          Serial.print(editSched.enabled ? F(" [ON] ") : F(" [OFF] "));
          Serial.print(F("Cap "));
          Serial.print(editSched.capsule + 1);
          Serial.print(' ');
          printTwoDigitsSerial(editSched.hour);
          Serial.print(':');
          printTwoDigitsSerial(editSched.minute);
          Serial.print(F(" x"));
          Serial.println(editSched.quantity);

          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print(F("Sched #"));
          lcd.print(selectedSchedIdx + 1);
          lcd.print(F(" Saved!"));
          lcd.setCursor(0, 1);
          lcd.print('C');
          lcd.print(editSched.capsule + 1);
          lcd.print(' ');
          printTwoDigits(editSched.hour);
          lcd.print(':');
          printTwoDigits(editSched.minute);
          lcd.print(editSched.enabled ? F(" [ON]") : F(" [OFF]"));
          delay(1100);
          softClock.lastTickMs = millis();

          currentScreen = SCR_HOME;
        }
      }
      screenDirty = true;
      break;

    case SCR_SCHED_EDIT_CUSTOM_DAYS:
      if (btn == BTN_UP || btn == BTN_DOWN) {
        editSched.dayMask ^= (uint8_t)(1 << customDayCursor);
      } else if (btn == BTN_SELECT) {
        if (customDayCursor < 6) {
          customDayCursor++;
        } else {
          schedFieldIdx = 6;
          currentScreen = SCR_SCHED_EDIT_FIELD;
        }
      } else if (btn == BTN_BACK) {
        if (customDayCursor > 0) customDayCursor--;
        else currentScreen = SCR_SCHED_EDIT_FIELD;
      }
      screenDirty = true;
      break;

    case SCR_LOOSEN_SELECT:
      if (btn == BTN_UP)          loosenChoice = (loosenChoice + 2) % 3;
      else if (btn == BTN_DOWN)   loosenChoice = (loosenChoice + 1) % 3;
      else if (btn == BTN_BACK)   currentScreen = SCR_MAIN_MENU;
      else if (btn == BTN_SELECT) {
        if (loosenChoice == 0) {
          loosenCapsule(0);
        } else if (loosenChoice == 1) {
          loosenCapsule(1);
        } else {
          loosenCapsule(0);
          loosenCapsule(1);
        }
        currentScreen = SCR_HOME;
      }
      screenDirty = true;
      break;

    case SCR_INV_SELECT:
      if (btn == BTN_UP || btn == BTN_DOWN) {
        invCapIdx = (invCapIdx + 1) % NUM_CAPSULES;
      } else if (btn == BTN_BACK) {
        currentScreen = SCR_MAIN_MENU;
      } else if (btn == BTN_SELECT) {
        invEditVal = store.inventory[invCapIdx];
        currentScreen = SCR_INV_EDIT;
      }
      screenDirty = true;
      break;

    case SCR_INV_EDIT:
      if (btn == BTN_UP && invEditVal < MAX_INVENTORY)   invEditVal += 5;
      else if (btn == BTN_DOWN && invEditVal > 0)        invEditVal -= 5;
      else if (btn == BTN_BACK) currentScreen = SCR_INV_SELECT;
      else if (btn == BTN_SELECT) {
        if (invEditVal < 0) invEditVal = 0;
        if (invEditVal > MAX_INVENTORY) invEditVal = MAX_INVENTORY;
        store.inventory[invCapIdx] = (uint16_t)invEditVal;
        saveSettings();
        showStatusMessage(F("Count Updated!"), F("Saved to EEPROM"), 700);
        currentScreen = SCR_INV_SELECT;
      }
      if (invEditVal > MAX_INVENTORY) invEditVal = MAX_INVENTORY;
      if (invEditVal < 0) invEditVal = 0;
      screenDirty = true;
      break;

    case SCR_CLOCK_EDIT:
      if (btn == BTN_UP || btn == BTN_DOWN) {
        int8_t delta = (btn == BTN_UP) ? 1 : -1;
        if (clockFieldIdx == 0)      editDay  = (editDay + 7 + delta) % 7;
        else if (clockFieldIdx == 1) editHour = (editHour + 24 + delta) % 24;
        else                         editMin  = (editMin + 60 + delta) % 60;
      } else if (btn == BTN_BACK) {
        if (clockFieldIdx > 0) clockFieldIdx--;
        else currentScreen = SCR_MAIN_MENU;
      } else if (btn == BTN_SELECT) {
        if (clockFieldIdx < 2) {
          clockFieldIdx++;
        } else {
          softClock.dayOfWeek = editDay;
          softClock.hour = editHour;
          softClock.minute = editMin;
          softClock.second = 0;
          softClock.lastTickMs = millis();
          showStatusMessage(F("Clock Updated!"), nullptr, 700);
          currentScreen = SCR_HOME;
        }
      }
      screenDirty = true;
      break;

    case SCR_SIM_SPEED:
      if (btn == BTN_UP || btn == BTN_DOWN) {
        if (softClock.simSpeed == 1)       softClock.simSpeed = 10;
        else if (softClock.simSpeed == 10) softClock.simSpeed = 60;
        else                               softClock.simSpeed = 1;
        softClock.lastTickMs = millis();
      } else if (btn == BTN_SELECT || btn == BTN_BACK) {
        currentScreen = SCR_HOME;
      }
      screenDirty = true;
      break;
  }
}

// ============================================================================
//  SERIAL MONITOR COMMANDS (GREAT FOR LIVE WOKWI DEMOS)
// ============================================================================

void printHelpToSerial() {
  Serial.println(F("\n=== WOKWI PILL DISPENSER COMMANDS ==="));
  Serial.println(F("  DISP <cap 1-2> <qty>       : Dispense pills (e.g. DISP 1 2)"));
  Serial.println(F("  LOOSEN <cap 1-2>           : Aggressive CW/CCW loosen (e.g. LOOSEN 1)"));
  Serial.println(F("  TIME <dow 0-6> <h> <m> [s] : Jump clock (e.g. TIME 1 8 0 55)"));
  Serial.println(F("  SPEED <1|10|60>            : Clock speed (60 = 1 sim min/sec!)"));
  Serial.println(F("  SCHED <id 1-4> <on> <cap> <h> <m> <qty> <mask>"));
  Serial.println(F("                             : Set schedule (mask 127=Daily, 62=Mon-Fri)"));
  Serial.println(F("  INV <cap 1-2> <count>      : Set pill count"));
  Serial.println(F("  u / d / s / b / m          : Press UP / DOWN / OK / BACK / MANUAL"));
  Serial.println(F("  STATUS / HELP              : Show system state or help"));
  Serial.println(F("  TIP: Click yellow 'IR PILL' button (or press 'P') during spin!\n"));
}

void printStatusToSerial() {
  Serial.print(F("Clock: "));
  Serial.print(DAY_NAMES[softClock.dayOfWeek]);
  Serial.print(' ');
  printTwoDigitsSerial(softClock.hour);
  Serial.print(':');
  printTwoDigitsSerial(softClock.minute);
  Serial.print(':');
  printTwoDigitsSerial(softClock.second);
  Serial.print(F(" ("));
  Serial.print(softClock.simSpeed);
  Serial.println(F("x)"));

  Serial.print(F("Inventory -> Cap 1: "));
  Serial.print(store.inventory[0]);
  Serial.print(F(" | Cap 2: "));
  Serial.println(store.inventory[1]);

  for (uint8_t i = 0; i < NUM_SCHEDULES; i++) {
    const Schedule& sc = store.schedules[i];
    Serial.print(F("  Sched #"));
    Serial.print(i + 1);
    Serial.print(sc.enabled ? F(" [ON ] ") : F(" [OFF] "));
    Serial.print(F("Cap "));
    Serial.print(sc.capsule + 1);
    Serial.print(' ');
    printTwoDigitsSerial(sc.hour);
    Serial.print(':');
    printTwoDigitsSerial(sc.minute);
    Serial.print(F(" x"));
    Serial.print(sc.quantity);
    Serial.print(F(" Days:"));
    for (uint8_t d = 0; d < 7; d++) {
      Serial.print((sc.dayMask & (1 << d)) ? DAY_SHORT[d] : '-');
    }
    Serial.println();
  }
}

void processSerialCommand(char* cmd) {
  size_t len = strlen(cmd);
  while (len > 0 && (cmd[len - 1] == '\r' || cmd[len - 1] == '\n' || cmd[len - 1] == ' ')) {
    cmd[--len] = '\0';
  }
  if (len == 0) return;

  if (len == 1) {
    char c = tolower(cmd[0]);
    if (c == 'u') { serialInjectedBtn = BTN_UP; return; }
    if (c == 'd') { serialInjectedBtn = BTN_DOWN; return; }
    if (c == 's') { serialInjectedBtn = BTN_SELECT; return; }
    if (c == 'b') { serialInjectedBtn = BTN_BACK; return; }
    if (c == 'm') { serialInjectedBtn = BTN_MANUAL; return; }
  }

  if (strncasecmp(cmd, "HELP", 4) == 0) {
    printHelpToSerial();
  } else if (strncasecmp(cmd, "STATUS", 6) == 0) {
    printStatusToSerial();
  } else if (strncasecmp(cmd, "DISP", 4) == 0) {
    int cap = 1, qty = 1;
    if (sscanf(cmd + 4, "%d %d", &cap, &qty) >= 1) {
      cap = constrain(cap, 1, NUM_CAPSULES);
      qty = constrain(qty, 1, MAX_DOSE_QTY);
      dispensePills((uint8_t)(cap - 1), (uint8_t)qty, "SER");
      currentScreen = SCR_HOME;
      screenDirty = true;
    }
  } else if (strncasecmp(cmd, "LOOSEN", 6) == 0) {
    int cap = 1;
    if (sscanf(cmd + 6, "%d", &cap) == 1) {
      cap = constrain(cap, 1, NUM_CAPSULES);
      loosenCapsule((uint8_t)(cap - 1));
    }
  } else if (strncasecmp(cmd, "SPEED", 5) == 0) {
    int spd = 1;
    if (sscanf(cmd + 5, "%d", &spd) == 1) {
      if (spd >= 60)      softClock.simSpeed = 60;
      else if (spd >= 10) softClock.simSpeed = 10;
      else                softClock.simSpeed = 1;
      softClock.lastTickMs = millis();
      Serial.print(F("[OK] Sim speed = "));
      Serial.print(softClock.simSpeed);
      Serial.println('x');
      screenDirty = true;
    }
  } else if (strncasecmp(cmd, "TIME", 4) == 0) {
    int dow = 1, h = 8, m = 0, s = 0;
    int parsed = sscanf(cmd + 4, "%d %d %d %d", &dow, &h, &m, &s);
    if (parsed >= 3) {
      softClock.dayOfWeek = constrain(dow, 0, 6);
      softClock.hour = constrain(h, 0, 23);
      softClock.minute = constrain(m, 0, 59);
      softClock.second = (parsed == 4) ? constrain(s, 0, 59) : 0;
      softClock.lastTickMs = millis();
      Serial.println(F("[OK] Clock updated."));
      screenDirty = true;
    }
  } else if (strncasecmp(cmd, "INV", 3) == 0) {
    int cap = 1, cnt = 30;
    if (sscanf(cmd + 3, "%d %d", &cap, &cnt) == 2) {
      cap = constrain(cap, 1, NUM_CAPSULES);
      cnt = constrain(cnt, 0, MAX_INVENTORY);
      store.inventory[cap - 1] = (uint16_t)cnt;
      saveSettings();
      Serial.println(F("[OK] Inventory updated."));
      screenDirty = true;
    }
  } else if (strncasecmp(cmd, "SCHED", 5) == 0) {
    int id, on, cap, h, m, qty, mask;
    if (sscanf(cmd + 5, "%d %d %d %d %d %d %d", &id, &on, &cap, &h, &m, &qty, &mask) == 7) {
      id = constrain(id, 1, NUM_SCHEDULES) - 1;
      store.schedules[id].enabled  = (on != 0) ? 1 : 0;
      store.schedules[id].capsule  = (uint8_t)(constrain(cap, 1, NUM_CAPSULES) - 1);
      store.schedules[id].hour     = (uint8_t)constrain(h, 0, 23);
      store.schedules[id].minute   = (uint8_t)constrain(m, 0, 59);
      store.schedules[id].quantity = (uint8_t)constrain(qty, 1, MAX_DOSE_QTY);
      store.schedules[id].dayMask  = (uint8_t)(mask & 0x7F);
      lastTriggeredMin[id] = -1;
      saveSettings();
      Serial.println(F("[OK] Schedule updated."));
      screenDirty = true;
    }
  } else {
    Serial.println(F("Unknown command. Type HELP."));
  }
}

void pollSerial() {
  while (Serial.available() > 0) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      serialBuf[serialBufIdx] = '\0';
      processSerialCommand(serialBuf);
      serialBufIdx = 0;
    } else if (serialBufIdx < sizeof(serialBuf) - 1) {
      serialBuf[serialBufIdx++] = c;
    }
  }
}

// ============================================================================
//  ARDUINO SETUP & MAIN LOOP
// ============================================================================

void setup() {
  Serial.begin(SERIAL_BAUD);
  Serial.println(F("\n=== Pill Sorting Dispenser (2-Capsule Wokwi Sim) ==="));

  for (uint8_t i = 0; i < NUM_CAPSULES; i++) {
    motors[i].begin();
  }

  pinMode(IR_SENSOR_PIN, INPUT_PULLUP);
  attachInterrupt(
      digitalPinToInterrupt(IR_SENSOR_PIN),
      onIrSensorInterrupt,
      IR_ACTIVE_LOW ? FALLING : RISING);

  for (uint8_t i = 0; i < 5; i++) {
    pinMode(buttons[i].pin, INPUT_PULLUP);
  }

  Wire.begin();
  lcd.init();
  lcd.backlight();
  showStatusMessage(F("Pill Dispenser"), F("2-Cap Wokwi Sim"), 1000);

  loadSettings();
  softClock.lastTickMs = millis();

  printHelpToSerial();
  printStatusToSerial();

  screenDirty = true;
}

void loop() {
  updateSoftClock();
  pollSerial();

  ButtonId btn = readButtonPress();
  if (btn != BTN_NONE) {
    handleButton(btn);
  }

  checkSchedules();

  unsigned long redrawInterval = (softClock.simSpeed > 1) ? 200UL : 1000UL;
  if (currentScreen == SCR_HOME && (millis() - lastClockRedrawMs >= redrawInterval)) {
    lastClockRedrawMs = millis();
    renderHomeScreen();
  } else {
    renderScreen();
  }
}
