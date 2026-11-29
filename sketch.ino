/*
 * ============================================================================
 *  PILL SORTING DISPENSER - 2-CAPSULE ARDUINO UNO R3 (WOKWI SIMULATION)
 *  Course: MTE301 - Programming for Mechatronics (Toronto Metropolitan Univ.)
 * ============================================================================
 *  Wokwi Hardware (wired in diagram.json):
 *    - 1x Arduino Uno R3 (wokwi-arduino-uno)
 *    - 2x Stepper Motors (Capsule 1 & Capsule 2) via A4988 STEP/DIR Drivers
 *    - 1x IR Pill Sensor on Pin D2 (INT0) - simulated with yellow "IR PILL"
 *         button (click button or press 'P' when a pill drops)
 *    - 1x 16x2 I2C LCD (SDA=A4, SCL=A5, address 0x27)
 *    - 5x Interface Pushbuttons: UP, DOWN, OK, BACK, MANUAL
 *         (Keyboard shortcuts: ArrowUp, ArrowDown, Enter, Escape, M)
 *
 *  Library Required (libraries.txt):
 *    - LiquidCrystal I2C
 * ============================================================================
 */

#include <Wire.h>
#include <EEPROM.h>
#include <LiquidCrystal_I2C.h>

// ============================================================================
//  CONSTANTS & PIN ASSIGNMENTS (Matches diagram.json)
// ============================================================================

const int kNumCapsules         = 2;
const int kNumSchedules        = 4;
const int kMaxDoseQty          = 10;
const int kMaxInventory        = 200;
const int kLowSupplyThreshold  = 14;

// I2C LCD Settings (16 columns x 2 rows)
const int kLcdI2cAddr          = 0x27;
const int kLcdCols             = 16;
const int kLcdRows             = 2;

// Stepper Motor Pins (A4988 STEP & DIR)
const int kM1StepPin           = 4;   // Capsule 1 STEP
const int kM1DirPin            = 5;   // Capsule 1 DIR
const int kM2StepPin           = 6;   // Capsule 2 STEP
const int kM2DirPin            = 7;   // Capsule 2 DIR

// Stepper Motion Settings
const int kStepsPerDispense           = 200;  // 200 steps = 1 full 360-deg spin
const unsigned int kDispenseStepUs    = 8000; // ~1.6 s per spin in Wokwi

// Aggressive CW/CCW Pill-Loosening ("Unjam") Settings
const int kLoosenCycles               = 6;    // Back-and-forth burst count
const int kLoosenSweepSteps           = 45;   // ~81 deg per burst
const unsigned int kLoosenStepUs      = 3000; // Faster, punchy speed
const unsigned long kLoosenPauseMs    = 40;   // Brief reversal pause

// Retry Setting when IR Sensor Misses a Pill
const int kMaxRetrySpins              = 1;

// IR Sensor (Shared Chute) on Hardware Interrupt Pin D2
const int kIrSensorPin                = 2;
const bool kIrActiveLow               = true; // LOW when beam is broken
const unsigned long kIrDebounceMs     = 40;
const unsigned long kPillDropWaitMs   = 1800; // Window to detect falling pill

// Navigation Pushbutton Pins (wired to GND with INPUT_PULLUP)
const int kBtnUpPin                   = A0;   // Key: ArrowUp
const int kBtnDownPin                 = A1;   // Key: ArrowDown
const int kBtnSelectPin               = A2;   // Key: Enter
const int kBtnBackPin                 = A3;   // Key: Escape
const int kBtnManualPin               = 3;    // Key: M
const unsigned long kBtnDebounceMs    = 40;

const long kSerialBaud                = 115200;
const unsigned int kEepromMagic       = 0x5046;

// Weekly Schedule Bitmasks (Bit 0 = Sun, 1 = Mon ... 6 = Sat)
const unsigned char kMaskDaily        = 0x7F; // 0b01111111 (All 7 days)
const unsigned char kMaskWeekdays     = 0x3E; // 0b00111110 (Mon-Fri)
const unsigned char kMaskWeekends     = 0x41; // 0b01000001 (Sun, Sat)

const char kDayNames[7][4] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
const char kDayShort[7]    = {'S', 'M', 'T', 'W', 'T', 'F', 'S'};

// ============================================================================
//  ENUMERATIONS (Scoped enum class)
// ============================================================================

enum class EButton {
  kNone = 0,
  kUp,
  kDown,
  kSelect,
  kBack,
  kManual
};

enum class EScreen {
  kHome = 0,
  kMainMenu,
  kManualCap,
  kManualQty,
  kManualConfirm,
  kSchedList,
  kSchedEditField,
  kSchedEditCustomDays,
  kLoosenSelect,
  kInvSelect,
  kInvEdit,
  kClockEdit,
  kSimSpeed
};

// ============================================================================
//  OOP CLASSES: STEPPER MOTOR DRIVER & DEBOUNCED BUTTON
// ============================================================================

class TStepperDriver {
private:
  int fStepPin;
  int fDirPin;

public:
  TStepperDriver(int stepPin, int dirPin)
      : fStepPin(stepPin), fDirPin(dirPin) {}

  void Begin() {
    pinMode(fStepPin, OUTPUT);
    pinMode(fDirPin, OUTPUT);
    digitalWrite(fStepPin, LOW);
    digitalWrite(fDirPin, HIGH);
  }

  // Advance motor by 1 step: dir > 0 is CW, dir < 0 is CCW
  void StepOne(int dir, unsigned int stepDelayUs) {
    digitalWrite(fDirPin, (dir >= 0) ? HIGH : LOW);
    digitalWrite(fStepPin, HIGH);
    delayMicroseconds(stepDelayUs / 2);
    digitalWrite(fStepPin, LOW);
    delayMicroseconds(stepDelayUs / 2);
  }

  // Move motor by a signed number of steps (positive = CW, negative = CCW)
  void MoveSteps(int steps, unsigned int stepDelayUs) {
    int dir = (steps >= 0) ? 1 : -1;
    int count = abs(steps);
    digitalWrite(fDirPin, (dir >= 0) ? HIGH : LOW);

    for (int i = 0; i < count; ++i) {
      digitalWrite(fStepPin, HIGH);
      delayMicroseconds(stepDelayUs / 2);
      digitalWrite(fStepPin, LOW);
      delayMicroseconds(stepDelayUs / 2);
    }
  }

  // Aggressively oscillate CW and CCW to break up bridged or jammed pills
  void LoosenPills(int cycles, int sweepSteps, unsigned int stepDelayUs,
                   unsigned long pauseMs) {
    for (int c = 0; c < cycles; ++c) {
      int currentSweep = (c % 2 == 0) ? sweepSteps : (sweepSteps + sweepSteps / 2);

      // Aggressive clockwise burst
      MoveSteps(currentSweep, stepDelayUs);
      delay(pauseMs);

      // Aggressive counter-clockwise burst (slightly further to jolt pills)
      MoveSteps(-(currentSweep + 8), stepDelayUs);
      delay(pauseMs);

      // Snap back to keep disc centered
      MoveSteps(8, stepDelayUs);
    }
  }
};

class TButton {
private:
  int fPin;
  EButton fId;
  bool fLastReading;
  bool fStableState;
  unsigned long fLastChangeMs;

public:
  TButton(int pin, EButton id)
      : fPin(pin),
        fId(id),
        fLastReading(HIGH),
        fStableState(HIGH),
        fLastChangeMs(0) {}

  void Begin() {
    pinMode(fPin, INPUT_PULLUP);
  }

  EButton GetId() const {
    return fId;
  }

  // Non-blocking debounce check; returns true once per button press
  bool WasPressed(unsigned long nowMs) {
    bool reading = digitalRead(fPin);
    if (reading != fLastReading) {
      fLastChangeMs = nowMs;
      fLastReading = reading;
    }
    if ((nowMs - fLastChangeMs) >= kBtnDebounceMs) {
      if (reading != fStableState) {
        fStableState = reading;
        if (reading == LOW) {
          return true;
        }
      }
    }
    return false;
  }
};

// ============================================================================
//  DATA STRUCTURES (SCHEDULES, EEPROM STORAGE, SOFTWARE CLOCK)
// ============================================================================

struct TSchedule {
  bool fEnabled;            // false = OFF, true = ON
  unsigned char fCapsule;   // 0 = Capsule 1, 1 = Capsule 2
  unsigned char fHour;      // 0..23
  unsigned char fMinute;    // 0..59
  unsigned char fQuantity;  // 1..kMaxDoseQty
  unsigned char fDayMask;   // Bit 0=Sun, 1=Mon, 2=Tue, 3=Wed, 4=Thu, 5=Fri, 6=Sat
};

struct TSavedData {
  unsigned int fMagic;
  int fInventory[kNumCapsules];
  TSchedule fSchedules[kNumSchedules];
  unsigned char fChecksum;
};

struct TSoftClock {
  int fDayOfWeek;           // 0 = Sun .. 6 = Sat
  int fHour;                // 0..23
  int fMinute;              // 0..59
  int fSecond;              // 0..59
  int fSimSpeed;            // 1 (real time), 10 (fast), or 60 (1 min/sec)
  unsigned long fLastTickMs;
};

// ============================================================================
//  GLOBAL OBJECTS & SYSTEM STATE
// ============================================================================

LiquidCrystal_I2C gLcd(kLcdI2cAddr, kLcdCols, kLcdRows);

TStepperDriver gMotors[kNumCapsules] = {
  TStepperDriver(kM1StepPin, kM1DirPin),
  TStepperDriver(kM2StepPin, kM2DirPin)
};

TButton gButtons[5] = {
  TButton(kBtnUpPin,     EButton::kUp),
  TButton(kBtnDownPin,   EButton::kDown),
  TButton(kBtnSelectPin, EButton::kSelect),
  TButton(kBtnBackPin,   EButton::kBack),
  TButton(kBtnManualPin, EButton::kManual)
};

TSavedData gStore {};
TSoftClock gClock = {1, 8, 0, 0, 1, 0}; // Starts MON 08:00:00 at 1x speed
int gLastTriggeredMin[kNumSchedules] = {-1, -1, -1, -1};

// Volatile flags shared with the IR hardware interrupt handler
volatile bool gIrArmed = false;
volatile bool gIrPillDetected = false;
volatile unsigned long gIrLastTriggerMs = 0;

// Virtual button pressed from Serial Monitor
EButton gSerialBtn = EButton::kNone;

// Menu & Editor State
EScreen gCurrentScreen = EScreen::kHome;
bool gScreenDirty = true;
unsigned long gLastClockRedrawMs = 0;

int gMainMenuIdx = 0;
const int kMainMenuCount = 6;

int gManualCapChoice = 0; // 0 = Cap 1, 1 = Cap 2, 2 = Both
int gManualQty = 1;

int gSelectedSchedIdx = 0;
int gSchedFieldIdx = 0;   // 0=State, 1=Cap, 2=Hour, 3=Min, 4=Qty, 5=Days, 6=Save
int gSchedDayMode = 0;    // 0=Daily, 1=Mon-Fri, 2=Sat-Sun, 3=Custom
int gCustomDayCursor = 0;
TSchedule gEditSched {};

int gLoosenChoice = 0;    // 0 = Cap 1, 1 = Cap 2, 2 = Both
int gInvCapIdx = 0;
int gInvEditVal = 30;

int gClockFieldIdx = 0;   // 0=Day, 1=Hour, 2=Min
int gEditDay = 1;
int gEditHour = 8;
int gEditMin = 0;

// ============================================================================
//  FUNCTION PROTOTYPES
// ============================================================================

void UpdateSoftClock();
void CheckSchedules();
bool DispenseSinglePill(int capsuleIdx);
int  DispensePills(int capsuleIdx, int qty, const char * reason);
void LoosenCapsule(int capsuleIdx);
void LoadSettings();
void SaveSettings();
void RenderScreen();
void HandleButton(EButton btn);
void PollSerial();
void PrintStatusToSerial();

// ============================================================================
//  IR SENSOR INTERRUPT (PIN D2 / INT0)
// ============================================================================

void OnIrSensorInterrupt() {
  if (!gIrArmed) {
    return;
  }

  unsigned long now = millis();
  if (now - gIrLastTriggerMs < kIrDebounceMs) {
    return;
  }

  bool pinState = digitalRead(kIrSensorPin);
  bool active = kIrActiveLow ? (pinState == LOW) : (pinState == HIGH);
  if (active) {
    gIrLastTriggerMs = now;
    gIrPillDetected = true;
  }
}

void ArmIrSensor() {
  noInterrupts();
  gIrPillDetected = false;
  gIrLastTriggerMs = 0;
  gIrArmed = true;
  interrupts();
}

void DisarmIrSensor() {
  noInterrupts();
  gIrArmed = false;
  interrupts();
}

bool CheckIrDetected() {
  noInterrupts();
  bool detected = gIrPillDetected;
  interrupts();
  return detected;
}

// ============================================================================
//  DISPLAY HELPER FUNCTIONS
// ============================================================================

void PrintTwoDigitsLcd(int val) {
  if (val < 10) {
    gLcd.print('0');
  }
  gLcd.print(val);
}

void PrintTwoDigitsSerial(int val) {
  if (val < 10) {
    Serial.print('0');
  }
  Serial.print(val);
}

void ShowStatusMessage(const char * line1, const char * line2, unsigned long holdMs) {
  gLcd.clear();
  gLcd.setCursor(0, 0);
  gLcd.print(line1);
  if (line2 != nullptr) {
    gLcd.setCursor(0, 1);
    gLcd.print(line2);
  }
  if (holdMs > 0) {
    delay(holdMs);
    gClock.fLastTickMs = millis();
  }
}

// ============================================================================
//  EEPROM PERSISTENCE (WITH SIMPLE XOR CHECKSUM)
// ============================================================================

unsigned char ComputeChecksum(const TSavedData & data) {
  unsigned char sum = static_cast<unsigned char>(data.fMagic ^ (data.fMagic >> 8));
  for (int i = 0; i < kNumCapsules; ++i) {
    sum ^= static_cast<unsigned char>(data.fInventory[i]);
  }
  for (int i = 0; i < kNumSchedules; ++i) {
    const TSchedule & sc = data.fSchedules[i];
    sum ^= static_cast<unsigned char>(sc.fEnabled);
    sum ^= sc.fCapsule;
    sum ^= sc.fHour;
    sum ^= sc.fMinute;
    sum ^= sc.fQuantity;
    sum ^= sc.fDayMask;
  }
  return sum;
}

void InitDefaultSettings() {
  gStore.fMagic = kEepromMagic;
  gStore.fInventory[0] = 30;
  gStore.fInventory[1] = 30;

  // Schedule #1: Capsule 1, Daily at 08:01, 1 pill (ON for easy demo)
  gStore.fSchedules[0] = {true,  0, 8,  1, 1, kMaskDaily};
  // Schedule #2: Capsule 2, Daily at 08:02, 2 pills
  gStore.fSchedules[1] = {false, 1, 8,  2, 2, kMaskDaily};
  // Schedule #3: Capsule 1, Weekdays (Mon-Fri) at 20:00, 1 pill
  gStore.fSchedules[2] = {false, 0, 20, 0, 1, kMaskWeekdays};
  // Schedule #4: Capsule 2, Weekly (Monday only) at 20:00, 1 pill
  gStore.fSchedules[3] = {false, 1, 20, 0, 1, static_cast<unsigned char>(1 << 1)};

  gStore.fChecksum = ComputeChecksum(gStore);
}

void LoadSettings() {
  EEPROM.get(0, gStore);
  if (gStore.fMagic != kEepromMagic || gStore.fChecksum != ComputeChecksum(gStore)) {
    InitDefaultSettings();
    SaveSettings();
    Serial.println(F("[EEPROM] Initialized default 2-capsule settings."));
  } else {
    Serial.println(F("[EEPROM] Loaded saved schedules and pill counts."));
  }
}

void SaveSettings() {
  gStore.fMagic = kEepromMagic;
  gStore.fChecksum = ComputeChecksum(gStore);
  EEPROM.put(0, gStore);
}

// ============================================================================
//  SOFTWARE CLOCK (MILLIS-BASED, SUPPORTS 1x / 10x / 60x SIM SPEED)
// ============================================================================

void UpdateSoftClock() {
  unsigned long msPerSimSec = 1000UL / static_cast<unsigned long>(gClock.fSimSpeed);
  if (msPerSimSec < 10UL) {
    msPerSimSec = 10UL;
  }

  unsigned long now = millis();
  int maxSteps = 60;
  while ((now - gClock.fLastTickMs >= msPerSimSec) && maxSteps > 0) {
    gClock.fLastTickMs += msPerSimSec;
    --maxSteps;
    ++gClock.fSecond;

    if (gClock.fSecond >= 60) {
      gClock.fSecond = 0;
      ++gClock.fMinute;
      if (gClock.fMinute >= 60) {
        gClock.fMinute = 0;
        ++gClock.fHour;
        if (gClock.fHour >= 24) {
          gClock.fHour = 0;
          gClock.fDayOfWeek = (gClock.fDayOfWeek + 1) % 7;
        }
      }
      // Pause right on a new minute so CheckSchedules() never skips a minute
      break;
    }
  }
}

// ============================================================================
//  MOTOR CONTROL & DISPENSING LOGIC
// ============================================================================

// Spins motor once and checks if IR sensor detects a pill coming out
bool SpinOnceAndCheckIr(int capsuleIdx) {
  ArmIrSensor();

  // Rotate one full dispense revolution (200 steps = 360 deg)
  for (int s = 0; s < kStepsPerDispense; ++s) {
    gMotors[capsuleIdx].StepOne(1, kDispenseStepUs);
  }

  // Wait briefly for the pill to finish sliding past the IR sensor
  unsigned long waitStart = millis();
  while (millis() - waitStart < kPillDropWaitMs) {
    if (CheckIrDetected()) {
      break;
    }
    bool pinState = digitalRead(kIrSensorPin);
    bool active = kIrActiveLow ? (pinState == LOW) : (pinState == HIGH);
    if (active) {
      delay(5);
      pinState = digitalRead(kIrSensorPin);
      active = kIrActiveLow ? (pinState == LOW) : (pinState == HIGH);
      if (active) {
        gIrPillDetected = true;
        break;
      }
    }
    delay(5);
  }

  bool detected = CheckIrDetected();
  DisarmIrSensor();
  return detected;
}

// Dispense ONE pill: spin once, and if IR didn't detect a pill, spin once more
bool DispenseSinglePill(int capsuleIdx) {
  if (capsuleIdx < 0 || capsuleIdx >= kNumCapsules) {
    return false;
  }

  Serial.print(F("[DISPENSE] Capsule "));
  Serial.print(capsuleIdx + 1);
  Serial.println(F(": Spinning once... (Click yellow IR PILL or press 'P')"));

  if (SpinOnceAndCheckIr(capsuleIdx)) {
    Serial.println(F("[IR] Pill detected on first spin!"));
    return true;
  }

  // No pill detected -> spin once more automatically
  for (int retry = 1; retry <= kMaxRetrySpins; ++retry) {
    Serial.print(F("[IR] No pill detected! Retrying spin "));
    Serial.print(retry);
    Serial.print('/');
    Serial.println(kMaxRetrySpins);

    gLcd.setCursor(0, 1);
    gLcd.print(F("No pill! Retry.."));

    if (SpinOnceAndCheckIr(capsuleIdx)) {
      Serial.println(F("[IR] Pill detected on retry spin!"));
      return true;
    }
  }

  Serial.print(F("[WARN] Capsule "));
  Serial.print(capsuleIdx + 1);
  Serial.println(F(": No pill after retry (jammed or empty)."));
  return false;
}

int DispensePills(int capsuleIdx, int qty, const char * reason) {
  if (capsuleIdx < 0 || capsuleIdx >= kNumCapsules || qty <= 0) {
    return 0;
  }

  int confirmed = 0;

  for (int i = 1; i <= qty; ++i) {
    gLcd.clear();
    gLcd.setCursor(0, 0);
    gLcd.print(reason);
    gLcd.print(F(" Cap "));
    gLcd.print(capsuleIdx + 1);

    gLcd.setCursor(0, 1);
    gLcd.print(F("Pill "));
    gLcd.print(i);
    gLcd.print('/');
    gLcd.print(qty);
    gLcd.print(F(" Spin..."));

    if (DispenseSinglePill(capsuleIdx)) {
      ++confirmed;
      if (gStore.fInventory[capsuleIdx] > 0) {
        --gStore.fInventory[capsuleIdx];
      }
      gLcd.setCursor(0, 1);
      gLcd.print(F("Pill "));
      gLcd.print(i);
      gLcd.print('/');
      gLcd.print(qty);
      gLcd.print(F(" OK!    "));
      delay(500);
    } else {
      gLcd.setCursor(0, 1);
      gLcd.print(F("ERR:Jam/Empty!  "));
      delay(1400);
      break;
    }
  }

  SaveSettings();

  gLcd.clear();
  gLcd.setCursor(0, 0);
  gLcd.print(F("Cap "));
  gLcd.print(capsuleIdx + 1);
  gLcd.print(F(" Done: "));
  gLcd.print(confirmed);
  gLcd.print('/');
  gLcd.print(qty);

  gLcd.setCursor(0, 1);
  if (confirmed < qty) {
    gLcd.print(F("Try Loosen Pills"));
  } else if (gStore.fInventory[capsuleIdx] <= kLowSupplyThreshold) {
    gLcd.print(F("LOW SUPPLY: "));
    gLcd.print(gStore.fInventory[capsuleIdx]);
  } else {
    gLcd.print(F("Left: "));
    gLcd.print(gStore.fInventory[capsuleIdx]);
    gLcd.print(F(" pills"));
  }
  delay(1400);

  gClock.fLastTickMs = millis();
  gScreenDirty = true;
  return confirmed;
}

// Aggressive CW and CCW oscillation to loosen stuck pills
void LoosenCapsule(int capsuleIdx) {
  if (capsuleIdx < 0 || capsuleIdx >= kNumCapsules) {
    return;
  }

  Serial.print(F("[LOOSEN] Aggressively spinning Capsule "));
  Serial.print(capsuleIdx + 1);
  Serial.println(F(" CW <-> CCW..."));

  gLcd.clear();
  gLcd.setCursor(0, 0);
  gLcd.print(F("Loosening Cap "));
  gLcd.print(capsuleIdx + 1);
  gLcd.setCursor(0, 1);
  gLcd.print(F("CW <-> CCW ...  "));

  gMotors[capsuleIdx].LoosenPills(
      kLoosenCycles,
      kLoosenSweepSteps,
      kLoosenStepUs,
      kLoosenPauseMs);

  gLcd.setCursor(0, 1);
  gLcd.print(F("Loosen Complete!"));
  delay(900);

  gClock.fLastTickMs = millis();
  Serial.println(F("[LOOSEN] Complete."));
  gScreenDirty = true;
}

// ============================================================================
//  WEEKLY & DAILY SCHEDULER CHECK
// ============================================================================

void CheckSchedules() {
  int currentDayMinute = gClock.fHour * 60 + gClock.fMinute;
  unsigned char todayBit = static_cast<unsigned char>(1 << gClock.fDayOfWeek);

  for (int i = 0; i < kNumSchedules; ++i) {
    const TSchedule & sc = gStore.fSchedules[i];
    if (!sc.fEnabled) {
      continue;
    }
    if ((sc.fDayMask & todayBit) == 0) {
      continue;
    }

    if (sc.fHour == gClock.fHour && sc.fMinute == gClock.fMinute) {
      if (gLastTriggeredMin[i] != currentDayMinute) {
        gLastTriggeredMin[i] = currentDayMinute;

        Serial.print(F("[SCHED] Firing Schedule #"));
        Serial.print(i + 1);
        Serial.print(F(" -> Capsule "));
        Serial.print(sc.fCapsule + 1);
        Serial.print(F(" x"));
        Serial.println(sc.fQuantity);

        DispensePills(sc.fCapsule, sc.fQuantity, "AUTO");
        gCurrentScreen = EScreen::kHome;
        gScreenDirty = true;
      }
    } else {
      gLastTriggeredMin[i] = -1;
    }
  }
}

// ============================================================================
//  BUTTON POLLING
// ============================================================================

EButton ReadButtonPress() {
  if (gSerialBtn != EButton::kNone) {
    EButton btn = gSerialBtn;
    gSerialBtn = EButton::kNone;
    return btn;
  }

  unsigned long now = millis();
  for (int i = 0; i < 5; ++i) {
    if (gButtons[i].WasPressed(now)) {
      return gButtons[i].GetId();
    }
  }
  return EButton::kNone;
}

// ============================================================================
//  16x2 LCD MENU RENDERING (ALL LINES <= 16 CHARACTERS)
// ============================================================================

void RenderHomeScreen() {
  gLcd.setCursor(0, 0);
  gLcd.print(kDayNames[gClock.fDayOfWeek]);
  gLcd.print(' ');
  PrintTwoDigitsLcd(gClock.fHour);
  gLcd.print(':');
  PrintTwoDigitsLcd(gClock.fMinute);
  gLcd.print(':');
  PrintTwoDigitsLcd(gClock.fSecond);

  bool lowSupply = (gStore.fInventory[0] <= kLowSupplyThreshold) ||
                   (gStore.fInventory[1] <= kLowSupplyThreshold);
  if (lowSupply) {
    gLcd.print(F(" LOW"));
  } else if (gClock.fSimSpeed == 60) {
    gLcd.print(F(" 60x"));
  } else if (gClock.fSimSpeed == 10) {
    gLcd.print(F(" 10x"));
  } else {
    gLcd.print(F(" OK "));
  }

  gLcd.setCursor(0, 1);
  gLcd.print(F("C1:"));
  gLcd.print(gStore.fInventory[0]);
  if (gStore.fInventory[0] < 10)       gLcd.print(F("  "));
  else if (gStore.fInventory[0] < 100) gLcd.print(' ');

  gLcd.print(F(" C2:"));
  gLcd.print(gStore.fInventory[1]);
  if (gStore.fInventory[1] < 10)       gLcd.print(F("  "));
  else if (gStore.fInventory[1] < 100) gLcd.print(' ');

  gLcd.print(F(" OK"));
}

void RenderScreen() {
  if (!gScreenDirty) {
    return;
  }
  gScreenDirty = false;

  if (gCurrentScreen == EScreen::kHome) {
    gLcd.clear();
    RenderHomeScreen();
    return;
  }

  gLcd.clear();

  switch (gCurrentScreen) {
    case EScreen::kMainMenu:
      gLcd.setCursor(0, 0);
      gLcd.print(F("== MAIN MENU =="));
      gLcd.setCursor(0, 1);
      gLcd.print('>');
      switch (gMainMenuIdx) {
        case 0: gLcd.print(F("1.Manual Disp ")); break;
        case 1: gLcd.print(F("2.Set Schedule")); break;
        case 2: gLcd.print(F("3.Loosen Pills")); break;
        case 3: gLcd.print(F("4.Pill Count  ")); break;
        case 4: gLcd.print(F("5.Set Clock   ")); break;
        case 5: gLcd.print(F("6.Sim Speed   ")); break;
      }
      break;

    case EScreen::kManualCap:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Manual: Pick Cap"));
      gLcd.setCursor(0, 1);
      gLcd.print('>');
      if (gManualCapChoice == 0)      gLcd.print(F("Capsule 1      "));
      else if (gManualCapChoice == 1) gLcd.print(F("Capsule 2      "));
      else                            gLcd.print(F("Both (Cap 1&2) "));
      break;

    case EScreen::kManualQty:
      gLcd.setCursor(0, 0);
      if (gManualCapChoice == 0)      gLcd.print(F("Cap 1: How many?"));
      else if (gManualCapChoice == 1) gLcd.print(F("Cap 2: How many?"));
      else                            gLcd.print(F("Both: Qty each? "));
      gLcd.setCursor(0, 1);
      gLcd.print(F("Qty: "));
      gLcd.print(gManualQty);
      gLcd.print(F("  OK=Next"));
      break;

    case EScreen::kManualConfirm:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Dispense "));
      gLcd.print(gManualQty);
      gLcd.print(F(" from"));
      gLcd.setCursor(0, 1);
      if (gManualCapChoice == 0)      gLcd.print(F("Cap 1?  OK / BCK"));
      else if (gManualCapChoice == 1) gLcd.print(F("Cap 2?  OK / BCK"));
      else                            gLcd.print(F("Both?   OK / BCK"));
      break;

    case EScreen::kSchedList: {
      const TSchedule & sc = gStore.fSchedules[gSelectedSchedIdx];
      gLcd.setCursor(0, 0);
      gLcd.print(F("Sched #"));
      gLcd.print(gSelectedSchedIdx + 1);
      gLcd.print(sc.fEnabled ? F(" [ON] ") : F(" [OFF]"));
      gLcd.setCursor(0, 1);
      gLcd.print('C');
      gLcd.print(sc.fCapsule + 1);
      gLcd.print(' ');
      PrintTwoDigitsLcd(sc.fHour);
      gLcd.print(':');
      PrintTwoDigitsLcd(sc.fMinute);
      gLcd.print(F(" x"));
      gLcd.print(sc.fQuantity);
      gLcd.print(F(" OK"));
      break;
    }

    case EScreen::kSchedEditField:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Edit Sched #"));
      gLcd.print(gSelectedSchedIdx + 1);
      gLcd.setCursor(0, 1);
      switch (gSchedFieldIdx) {
        case 0:
          gLcd.print(F("State: "));
          gLcd.print(gEditSched.fEnabled ? F("ON ") : F("OFF"));
          break;
        case 1:
          gLcd.print(F("Pill : Capsule "));
          gLcd.print(gEditSched.fCapsule + 1);
          break;
        case 2:
          gLcd.print(F("Hour : "));
          PrintTwoDigitsLcd(gEditSched.fHour);
          gLcd.print(F(" (24h)"));
          break;
        case 3:
          gLcd.print(F("Min  : "));
          PrintTwoDigitsLcd(gEditSched.fMinute);
          break;
        case 4:
          gLcd.print(F("Qty  : "));
          gLcd.print(gEditSched.fQuantity);
          gLcd.print(F(" pill(s)"));
          break;
        case 5:
          gLcd.print(F("Days : "));
          if (gSchedDayMode == 0)      gLcd.print(F("Daily   "));
          else if (gSchedDayMode == 1) gLcd.print(F("Mon-Fri "));
          else if (gSchedDayMode == 2) gLcd.print(F("Sat-Sun "));
          else                         gLcd.print(F("Custom.."));
          break;
        case 6:
          gLcd.print(F(">> SAVE SCHED <<"));
          break;
      }
      break;

    case EScreen::kSchedEditCustomDays:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Days: "));
      for (int d = 0; d < 7; ++d) {
        gLcd.print((gEditSched.fDayMask & (1 << d)) ? kDayShort[d] : '-');
      }
      gLcd.setCursor(0, 1);
      gLcd.print(kDayNames[gCustomDayCursor]);
      gLcd.print((gEditSched.fDayMask & (1 << gCustomDayCursor)) ? F(":ON ") : F(":OFF"));
      gLcd.print(F(" UP/DN OK"));
      break;

    case EScreen::kLoosenSelect:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Loosen/Unjam Cap"));
      gLcd.setCursor(0, 1);
      gLcd.print('>');
      if (gLoosenChoice == 0)      gLcd.print(F("Capsule 1      "));
      else if (gLoosenChoice == 1) gLcd.print(F("Capsule 2      "));
      else                         gLcd.print(F("Both (Cap 1&2) "));
      break;

    case EScreen::kInvSelect:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Set Pill Count:"));
      gLcd.setCursor(0, 1);
      gLcd.print(F(">Cap "));
      gLcd.print(gInvCapIdx + 1);
      gLcd.print(F(" (Now:"));
      gLcd.print(gStore.fInventory[gInvCapIdx]);
      gLcd.print(')');
      break;

    case EScreen::kInvEdit:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Cap "));
      gLcd.print(gInvCapIdx + 1);
      gLcd.print(F(" Pill Count"));
      gLcd.setCursor(0, 1);
      gLcd.print(F("Pills:"));
      gLcd.print(gInvEditVal);
      gLcd.print(F(" OK=Sv"));
      break;

    case EScreen::kClockEdit:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Clock: "));
      gLcd.print(kDayNames[gEditDay]);
      gLcd.print(' ');
      PrintTwoDigitsLcd(gEditHour);
      gLcd.print(':');
      PrintTwoDigitsLcd(gEditMin);
      gLcd.setCursor(0, 1);
      if (gClockFieldIdx == 0)      gLcd.print(F("Edit: DAY  UP/DN"));
      else if (gClockFieldIdx == 1) gLcd.print(F("Edit: HOUR UP/DN"));
      else                          gLcd.print(F("Edit: MIN  OK=SV"));
      break;

    case EScreen::kSimSpeed:
      gLcd.setCursor(0, 0);
      gLcd.print(F("Clock Sim Speed:"));
      gLcd.setCursor(0, 1);
      if (gClock.fSimSpeed == 1)       gLcd.print(F(">1x (Real Time) "));
      else if (gClock.fSimSpeed == 10) gLcd.print(F(">10x (1m = 6s)  "));
      else                             gLcd.print(F(">60x (1m = 1s)  "));
      break;

    default:
      break;
  }
}

// ============================================================================
//  BUTTON NAVIGATION LOGIC
// ============================================================================

int DetectDayMode(unsigned char mask) {
  if (mask == kMaskDaily)    return 0;
  if (mask == kMaskWeekdays) return 1;
  if (mask == kMaskWeekends) return 2;
  return 3; // Custom
}

void HandleButton(EButton btn) {
  if (btn == EButton::kNone) {
    return;
  }

  // Dedicated MANUAL button jumps straight to Manual Dispense
  if (btn == EButton::kManual) {
    gManualCapChoice = 0;
    gManualQty = 1;
    gCurrentScreen = EScreen::kManualCap;
    gScreenDirty = true;
    return;
  }

  switch (gCurrentScreen) {
    case EScreen::kHome:
      if (btn == EButton::kSelect) {
        gCurrentScreen = EScreen::kMainMenu;
        gScreenDirty = true;
      }
      break;

    case EScreen::kMainMenu:
      if (btn == EButton::kUp) {
        gMainMenuIdx = (gMainMenuIdx + kMainMenuCount - 1) % kMainMenuCount;
      } else if (btn == EButton::kDown) {
        gMainMenuIdx = (gMainMenuIdx + 1) % kMainMenuCount;
      } else if (btn == EButton::kBack) {
        gCurrentScreen = EScreen::kHome;
      } else if (btn == EButton::kSelect) {
        switch (gMainMenuIdx) {
          case 0:
            gManualCapChoice = 0;
            gManualQty = 1;
            gCurrentScreen = EScreen::kManualCap;
            break;
          case 1:
            gCurrentScreen = EScreen::kSchedList;
            break;
          case 2:
            gLoosenChoice = 0;
            gCurrentScreen = EScreen::kLoosenSelect;
            break;
          case 3:
            gInvCapIdx = 0;
            gCurrentScreen = EScreen::kInvSelect;
            break;
          case 4:
            gEditDay = gClock.fDayOfWeek;
            gEditHour = gClock.fHour;
            gEditMin = gClock.fMinute;
            gClockFieldIdx = 0;
            gCurrentScreen = EScreen::kClockEdit;
            break;
          case 5:
            gCurrentScreen = EScreen::kSimSpeed;
            break;
        }
      }
      gScreenDirty = true;
      break;

    case EScreen::kManualCap:
      if (btn == EButton::kUp)          gManualCapChoice = (gManualCapChoice + 2) % 3;
      else if (btn == EButton::kDown)   gManualCapChoice = (gManualCapChoice + 1) % 3;
      else if (btn == EButton::kBack)   gCurrentScreen = EScreen::kMainMenu;
      else if (btn == EButton::kSelect) gCurrentScreen = EScreen::kManualQty;
      gScreenDirty = true;
      break;

    case EScreen::kManualQty:
      if (btn == EButton::kUp && gManualQty < kMaxDoseQty) ++gManualQty;
      else if (btn == EButton::kDown && gManualQty > 1)    --gManualQty;
      else if (btn == EButton::kBack)   gCurrentScreen = EScreen::kManualCap;
      else if (btn == EButton::kSelect) gCurrentScreen = EScreen::kManualConfirm;
      gScreenDirty = true;
      break;

    case EScreen::kManualConfirm:
      if (btn == EButton::kBack) {
        gCurrentScreen = EScreen::kManualQty;
      } else if (btn == EButton::kSelect) {
        if (gManualCapChoice == 0) {
          DispensePills(0, gManualQty, "MAN");
        } else if (gManualCapChoice == 1) {
          DispensePills(1, gManualQty, "MAN");
        } else {
          DispensePills(0, gManualQty, "MAN");
          DispensePills(1, gManualQty, "MAN");
        }
        gCurrentScreen = EScreen::kHome;
      }
      gScreenDirty = true;
      break;

    case EScreen::kSchedList:
      if (btn == EButton::kUp) {
        gSelectedSchedIdx = (gSelectedSchedIdx + kNumSchedules - 1) % kNumSchedules;
      } else if (btn == EButton::kDown) {
        gSelectedSchedIdx = (gSelectedSchedIdx + 1) % kNumSchedules;
      } else if (btn == EButton::kBack) {
        gCurrentScreen = EScreen::kMainMenu;
      } else if (btn == EButton::kSelect) {
        gEditSched = gStore.fSchedules[gSelectedSchedIdx];
        gSchedDayMode = DetectDayMode(gEditSched.fDayMask);
        gSchedFieldIdx = 0;
        gCurrentScreen = EScreen::kSchedEditField;
      }
      gScreenDirty = true;
      break;

    case EScreen::kSchedEditField:
      if (btn == EButton::kUp || btn == EButton::kDown) {
        int delta = (btn == EButton::kUp) ? 1 : -1;
        switch (gSchedFieldIdx) {
          case 0: gEditSched.fEnabled = !gEditSched.fEnabled; break;
          case 1: gEditSched.fCapsule = (gEditSched.fCapsule + 1) % kNumCapsules; break;
          case 2: gEditSched.fHour = (gEditSched.fHour + 24 + delta) % 24; break;
          case 3: gEditSched.fMinute = (gEditSched.fMinute + 60 + delta) % 60; break;
          case 4:
            if (delta > 0 && gEditSched.fQuantity < kMaxDoseQty) ++gEditSched.fQuantity;
            else if (delta < 0 && gEditSched.fQuantity > 1)      --gEditSched.fQuantity;
            break;
          case 5:
            gSchedDayMode = (gSchedDayMode + 4 + delta) % 4;
            if (gSchedDayMode == 0)      gEditSched.fDayMask = kMaskDaily;
            else if (gSchedDayMode == 1) gEditSched.fDayMask = kMaskWeekdays;
            else if (gSchedDayMode == 2) gEditSched.fDayMask = kMaskWeekends;
            break;
          case 6:
            if (delta < 0) gSchedFieldIdx = 5;
            break;
        }
      } else if (btn == EButton::kBack) {
        if (gSchedFieldIdx > 0) --gSchedFieldIdx;
        else gCurrentScreen = EScreen::kSchedList;
      } else if (btn == EButton::kSelect) {
        if (gSchedFieldIdx == 5 && gSchedDayMode == 3) {
          gCustomDayCursor = 0;
          gCurrentScreen = EScreen::kSchedEditCustomDays;
        } else if (gSchedFieldIdx < 6) {
          ++gSchedFieldIdx;
        } else {
          gStore.fSchedules[gSelectedSchedIdx] = gEditSched;
          gLastTriggeredMin[gSelectedSchedIdx] = -1;
          SaveSettings();

          Serial.print(F("[SCHED] Saved #"));
          Serial.print(gSelectedSchedIdx + 1);
          Serial.print(gEditSched.fEnabled ? F(" [ON] ") : F(" [OFF] "));
          Serial.print(F("Cap "));
          Serial.print(gEditSched.fCapsule + 1);
          Serial.print(' ');
          PrintTwoDigitsSerial(gEditSched.fHour);
          Serial.print(':');
          PrintTwoDigitsSerial(gEditSched.fMinute);
          Serial.print(F(" x"));
          Serial.println(gEditSched.fQuantity);

          gLcd.clear();
          gLcd.setCursor(0, 0);
          gLcd.print(F("Sched #"));
          gLcd.print(gSelectedSchedIdx + 1);
          gLcd.print(F(" Saved!"));
          gLcd.setCursor(0, 1);
          gLcd.print('C');
          gLcd.print(gEditSched.fCapsule + 1);
          gLcd.print(' ');
          PrintTwoDigitsLcd(gEditSched.fHour);
          gLcd.print(':');
          PrintTwoDigitsLcd(gEditSched.fMinute);
          gLcd.print(gEditSched.fEnabled ? F(" [ON]") : F(" [OFF]"));
          delay(1100);
          gClock.fLastTickMs = millis();

          gCurrentScreen = EScreen::kHome;
        }
      }
      gScreenDirty = true;
      break;

    case EScreen::kSchedEditCustomDays:
      if (btn == EButton::kUp || btn == EButton::kDown) {
        gEditSched.fDayMask ^= static_cast<unsigned char>(1 << gCustomDayCursor);
      } else if (btn == EButton::kSelect) {
        if (gCustomDayCursor < 6) {
          ++gCustomDayCursor;
        } else {
          gSchedFieldIdx = 6;
          gCurrentScreen = EScreen::kSchedEditField;
        }
      } else if (btn == EButton::kBack) {
        if (gCustomDayCursor > 0) --gCustomDayCursor;
        else gCurrentScreen = EScreen::kSchedEditField;
      }
      gScreenDirty = true;
      break;

    case EScreen::kLoosenSelect:
      if (btn == EButton::kUp)          gLoosenChoice = (gLoosenChoice + 2) % 3;
      else if (btn == EButton::kDown)   gLoosenChoice = (gLoosenChoice + 1) % 3;
      else if (btn == EButton::kBack)   gCurrentScreen = EScreen::kMainMenu;
      else if (btn == EButton::kSelect) {
        if (gLoosenChoice == 0) {
          LoosenCapsule(0);
        } else if (gLoosenChoice == 1) {
          LoosenCapsule(1);
        } else {
          LoosenCapsule(0);
          LoosenCapsule(1);
        }
        gCurrentScreen = EScreen::kHome;
      }
      gScreenDirty = true;
      break;

    case EScreen::kInvSelect:
      if (btn == EButton::kUp || btn == EButton::kDown) {
        gInvCapIdx = (gInvCapIdx + 1) % kNumCapsules;
      } else if (btn == EButton::kBack) {
        gCurrentScreen = EScreen::kMainMenu;
      } else if (btn == EButton::kSelect) {
        gInvEditVal = gStore.fInventory[gInvCapIdx];
        gCurrentScreen = EScreen::kInvEdit;
      }
      gScreenDirty = true;
      break;

    case EScreen::kInvEdit:
      if (btn == EButton::kUp && gInvEditVal < kMaxInventory)  gInvEditVal += 5;
      else if (btn == EButton::kDown && gInvEditVal > 0)       gInvEditVal -= 5;
      else if (btn == EButton::kBack) gCurrentScreen = EScreen::kInvSelect;
      else if (btn == EButton::kSelect) {
        gInvEditVal = constrain(gInvEditVal, 0, kMaxInventory);
        gStore.fInventory[gInvCapIdx] = gInvEditVal;
        SaveSettings();
        ShowStatusMessage("Count Updated!", "Saved to EEPROM", 700);
        gCurrentScreen = EScreen::kInvSelect;
      }
      gInvEditVal = constrain(gInvEditVal, 0, kMaxInventory);
      gScreenDirty = true;
      break;

    case EScreen::kClockEdit:
      if (btn == EButton::kUp || btn == EButton::kDown) {
        int delta = (btn == EButton::kUp) ? 1 : -1;
        if (gClockFieldIdx == 0)      gEditDay  = (gEditDay + 7 + delta) % 7;
        else if (gClockFieldIdx == 1) gEditHour = (gEditHour + 24 + delta) % 24;
        else                          gEditMin  = (gEditMin + 60 + delta) % 60;
      } else if (btn == EButton::kBack) {
        if (gClockFieldIdx > 0) --gClockFieldIdx;
        else gCurrentScreen = EScreen::kMainMenu;
      } else if (btn == EButton::kSelect) {
        if (gClockFieldIdx < 2) {
          ++gClockFieldIdx;
        } else {
          gClock.fDayOfWeek = gEditDay;
          gClock.fHour = gEditHour;
          gClock.fMinute = gEditMin;
          gClock.fSecond = 0;
          gClock.fLastTickMs = millis();
          ShowStatusMessage("Clock Updated!", nullptr, 700);
          gCurrentScreen = EScreen::kHome;
        }
      }
      gScreenDirty = true;
      break;

    case EScreen::kSimSpeed:
      if (btn == EButton::kUp || btn == EButton::kDown) {
        if (gClock.fSimSpeed == 1)       gClock.fSimSpeed = 10;
        else if (gClock.fSimSpeed == 10) gClock.fSimSpeed = 60;
        else                             gClock.fSimSpeed = 1;
        gClock.fLastTickMs = millis();
      } else if (btn == EButton::kSelect || btn == EButton::kBack) {
        gCurrentScreen = EScreen::kHome;
      }
      gScreenDirty = true;
      break;
  }
}

// ============================================================================
//  SERIAL MONITOR INTERFACE (EASY TESTING COMMANDS)
// ============================================================================

void PrintHelpToSerial() {
  Serial.println(F("\n=== PILL DISPENSER SERIAL COMMANDS ==="));
  Serial.println(F("  DISP <cap 1-2> <qty>       : Dispense pills (e.g. DISP 1 2)"));
  Serial.println(F("  LOOSEN <cap 1-2>           : Aggressive CW/CCW loosen"));
  Serial.println(F("  TIME <dow 0-6> <h> <m> [s] : Set clock (e.g. TIME 1 8 0 55)"));
  Serial.println(F("  SPEED <1|10|60>            : Set clock speed"));
  Serial.println(F("  INV <cap 1-2> <count>      : Set capsule pill count"));
  Serial.println(F("  u / d / s / b / m          : Press UP / DOWN / OK / BACK / MANUAL"));
  Serial.println(F("  STATUS / HELP              : Show status or help\n"));
}

void PrintStatusToSerial() {
  Serial.print(F("Clock: "));
  Serial.print(kDayNames[gClock.fDayOfWeek]);
  Serial.print(' ');
  PrintTwoDigitsSerial(gClock.fHour);
  Serial.print(':');
  PrintTwoDigitsSerial(gClock.fMinute);
  Serial.print(':');
  PrintTwoDigitsSerial(gClock.fSecond);
  Serial.print(F(" ("));
  Serial.print(gClock.fSimSpeed);
  Serial.println(F("x)"));

  Serial.print(F("Inventory -> Cap 1: "));
  Serial.print(gStore.fInventory[0]);
  Serial.print(F(" | Cap 2: "));
  Serial.println(gStore.fInventory[1]);

  for (int i = 0; i < kNumSchedules; ++i) {
    const TSchedule & sc = gStore.fSchedules[i];
    Serial.print(F("  Sched #"));
    Serial.print(i + 1);
    Serial.print(sc.fEnabled ? F(" [ON ] ") : F(" [OFF] "));
    Serial.print(F("Cap "));
    Serial.print(sc.fCapsule + 1);
    Serial.print(' ');
    PrintTwoDigitsSerial(sc.fHour);
    Serial.print(':');
    PrintTwoDigitsSerial(sc.fMinute);
    Serial.print(F(" x"));
    Serial.print(sc.fQuantity);
    Serial.print(F(" Days:"));
    for (int d = 0; d < 7; ++d) {
      Serial.print((sc.fDayMask & (1 << d)) ? kDayShort[d] : '-');
    }
    Serial.println();
  }
}

// Extracts the next integer token from a space-separated String
bool NextIntToken(const String & text, int & pos, int & outValue) {
  int len = text.length();
  while (pos < len && text[pos] == ' ') {
    ++pos;
  }
  if (pos >= len) {
    return false;
  }
  int start = pos;
  while (pos < len && text[pos] != ' ') {
    ++pos;
  }
  outValue = text.substring(start, pos).toInt();
  return true;
}

void PollSerial() {
  if (Serial.available() <= 0) {
    return;
  }

  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) {
    return;
  }

  // Single-letter virtual button shortcuts
  if (line.length() == 1) {
    char c = line[0];
    if (c == 'u' || c == 'U') { gSerialBtn = EButton::kUp;     return; }
    if (c == 'd' || c == 'D') { gSerialBtn = EButton::kDown;   return; }
    if (c == 's' || c == 'S') { gSerialBtn = EButton::kSelect; return; }
    if (c == 'b' || c == 'B') { gSerialBtn = EButton::kBack;   return; }
    if (c == 'm' || c == 'M') { gSerialBtn = EButton::kManual; return; }
  }

  String upper = line;
  upper.toUpperCase();

  if (upper == "HELP") {
    PrintHelpToSerial();
  } else if (upper == "STATUS") {
    PrintStatusToSerial();
  } else if (upper.startsWith("DISP")) {
    int pos = 4;
    int cap = 1;
    int qty = 1;
    if (NextIntToken(line, pos, cap)) {
      NextIntToken(line, pos, qty);
      cap = constrain(cap, 1, kNumCapsules);
      qty = constrain(qty, 1, kMaxDoseQty);
      DispensePills(cap - 1, qty, "SER");
      gCurrentScreen = EScreen::kHome;
      gScreenDirty = true;
    }
  } else if (upper.startsWith("LOOSEN")) {
    int pos = 6;
    int cap = 1;
    if (NextIntToken(line, pos, cap)) {
      cap = constrain(cap, 1, kNumCapsules);
      LoosenCapsule(cap - 1);
    }
  } else if (upper.startsWith("SPEED")) {
    int pos = 5;
    int spd = 1;
    if (NextIntToken(line, pos, spd)) {
      if (spd >= 60)      gClock.fSimSpeed = 60;
      else if (spd >= 10) gClock.fSimSpeed = 10;
      else                gClock.fSimSpeed = 1;
      gClock.fLastTickMs = millis();
      Serial.print(F("[OK] Sim speed = "));
      Serial.print(gClock.fSimSpeed);
      Serial.println('x');
      gScreenDirty = true;
    }
  } else if (upper.startsWith("TIME")) {
    int pos = 4;
    int dow = 1, h = 8, m = 0, s = 0;
    if (NextIntToken(line, pos, dow) &&
        NextIntToken(line, pos, h) &&
        NextIntToken(line, pos, m)) {
      NextIntToken(line, pos, s);
      gClock.fDayOfWeek = constrain(dow, 0, 6);
      gClock.fHour = constrain(h, 0, 23);
      gClock.fMinute = constrain(m, 0, 59);
      gClock.fSecond = constrain(s, 0, 59);
      gClock.fLastTickMs = millis();
      Serial.println(F("[OK] Clock updated."));
      gScreenDirty = true;
    }
  } else if (upper.startsWith("INV")) {
    int pos = 3;
    int cap = 1, cnt = 30;
    if (NextIntToken(line, pos, cap) && NextIntToken(line, pos, cnt)) {
      cap = constrain(cap, 1, kNumCapsules);
      cnt = constrain(cnt, 0, kMaxInventory);
      gStore.fInventory[cap - 1] = cnt;
      SaveSettings();
      Serial.println(F("[OK] Inventory updated."));
      gScreenDirty = true;
    }
  } else {
    Serial.println(F("Unknown command. Type HELP."));
  }
}

// ============================================================================
//  ARDUINO SETUP & MAIN LOOP
// ============================================================================

void setup() {
  Serial.begin(kSerialBaud);
  Serial.setTimeout(20);
  Serial.println(F("\n=== Pill Sorting Dispenser (2-Capsule Wokwi Sim) ==="));

  for (int i = 0; i < kNumCapsules; ++i) {
    gMotors[i].Begin();
  }

  pinMode(kIrSensorPin, INPUT_PULLUP);
  attachInterrupt(
      digitalPinToInterrupt(kIrSensorPin),
      OnIrSensorInterrupt,
      kIrActiveLow ? FALLING : RISING);

  for (int i = 0; i < 5; ++i) {
    gButtons[i].Begin();
  }

  Wire.begin();
  gLcd.init();
  gLcd.backlight();
  ShowStatusMessage("Pill Dispenser", "2-Cap Wokwi Sim", 1000);

  LoadSettings();
  gClock.fLastTickMs = millis();

  PrintHelpToSerial();
  PrintStatusToSerial();

  gScreenDirty = true;
}

void loop() {
  UpdateSoftClock();
  PollSerial();

  EButton btn = ReadButtonPress();
  if (btn != EButton::kNone) {
    HandleButton(btn);
  }

  CheckSchedules();

  unsigned long redrawInterval = (gClock.fSimSpeed > 1) ? 200UL : 1000UL;
  if (gCurrentScreen == EScreen::kHome &&
      (millis() - gLastClockRedrawMs >= redrawInterval)) {
    gLastClockRedrawMs = millis();
    RenderHomeScreen();
  } else {
    RenderScreen();
  }
}
