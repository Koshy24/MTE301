# Pill Sorting Dispenser (2-Capsule Edition)

**Course:** MTE301 — Final Course Project  
**Institution:** Toronto Metropolitan University (TMU)  
**Live Wokwi Simulation:** https://wokwi.com/projects/481970440293954561

---

## Team Members
| Name | Student Number |
|---|---|
| Aaryan Jain | 501375705 |
| Kosh Kohli | 501362373 |
| Andy Lam | 501257466 |
| Haroon Usman | 501358850 |

---

## Project Overview
Nearly 40% of senior citizens in Canada take at least one prescription medication (CIHI, 2022). Standard pill bottles can be difficult to open and handle, while traditional weekly pill organizers require tediously sorting individual pills into compartments by hand.

The **Pill Sorting Dispenser** solves this by allowing users or caregivers to pour medication directly into bulk-storage capsules. Each capsule uses a stepper-driven rotating slotted disc to release a single pill at a time down a shared chute past an IR sensor and into the front output tray. This prototype implements a **2-capsule** Arduino Uno R3 firmware and interactive Wokwi hardware simulation.

---

## Key Features

### LCD User Interface (`16x2` I2C LCD + Pushbuttons)
- **Home Screen:** Live day-of-week & time (`MON 08:00:00`), Capsule 1 & 2 pill counts, `LOW` supply indicator, and simulation speed readout.
- **Manual Dispense:** Dedicated quick-access button (`MANUAL`) or menu option to pick **Capsule 1, Capsule 2, or Both** and select the exact quantity (`1–10` pills).
- **Weekly & Daily Scheduler:** Supports **4 independent schedules**, each configurable with:
  - State (`ON` / `OFF`)
  - Target Capsule (`Capsule 1` or `Capsule 2`)
  - Time (`HH:MM`, 24-hour)
  - Pill Quantity (`1–10`)
  - Repeat Days (`Daily`, `Mon-Fri`, `Sat-Sun`, or custom individual `S M T W T F S` days)
- **Pill Inventory & Low-Supply Alert:** Tracks remaining pills per capsule (`0–200`), auto-decrements on every IR-confirmed pill, and displays a `LOW` warning when `<= 14` pills remain.
- **Built-In Clock & Sim Speed:** Rollover-safe `millis()` software clock (no external RTC required) with selectable **`1x` (Real Time), `10x` (1 min = 6 s), and `60x` (1 min = 1 s)** speed modes for fast schedule demonstrations.
- **EEPROM Persistence:** Schedules and pill inventory counts are stored in Arduino EEPROM with checksum validation so settings survive power interruptions.

### Motor & IR Sensor Control
- **Single-Pill Dispense Spin:** The selected capsule's stepper motor spins one full dispensing revolution (`200` steps = `360°`) per pill requested.
- **Interrupt-Driven IR Verification & Automatic Retry:** An IR sensor on hardware interrupt pin `D2` (`INT0`) monitors the shared output chute with debounce filtering. If no pill is detected after a spin, the motor **automatically spins once more** (`No pill! Retry..`). If still undetected, the system alerts `ERR:Jam/Empty!` safely without restarting.
- **Aggressive Pill-Loosening Mode (`Loosen Pills`):** Rapidly oscillates the selected capsule's stepper motor clockwise and counter-clockwise (`CW <-> CCW`) to break up bridged or jammed pills.

---

## Hardware & Pinout (Wokwi Simulation)

| Component | Qty | Arduino Uno Pin(s) | Notes |
|---|---|---|---|
| **Arduino Uno R3** | 1 | — | Main controller (`wokwi-arduino-uno`) |
| **I2C LCD (`16x2`)** | 1 | `A4` (SDA), `A5` (SCL) | Address `0x27` (`LiquidCrystal I2C`) |
| **Stepper Motor 1 + A4988** (Capsule 1) | 1 | `D4` (STEP), `D5` (DIR) | `200` steps/rev, live angle display |
| **Stepper Motor 2 + A4988** (Capsule 2) | 1 | `D6` (STEP), `D7` (DIR) | `200` steps/rev, live angle display |
| **IR Sensor (Shared Chute)** | 1 | `D2` (`INT0`) | Simulated via yellow **`IR PILL`** button (`P`) |
| **Navigation Buttons** | 5 | `A0` (UP), `A1` (DOWN), `A2` (OK), `A3` (BACK), `D3` (MANUAL) | Active-LOW with `INPUT_PULLUP` |

---

## Files in This Project
- `sketch.ino` — Complete Arduino Uno R3 firmware (LCD UI, motor driver, IR interrupt handler, weekly scheduler, EEPROM storage, and Serial Monitor commands).
- `diagram.json` — Pre-wired Wokwi circuit schematic with button labels and keyboard shortcuts.
- `libraries.txt` — Required Arduino library (`LiquidCrystal I2C`).
- `WOKWI_GUIDE.md` — Step-by-step demonstration guide.
- `README.md` — Project documentation.

---

## Running the Simulation

### Option A: Open Directly in Browser
1. Open the live project: **https://wokwi.com/projects/481970440293954561**
2. Click the green **Start Simulation** button.

### Option B: Import Locally into Wokwi
1. Create a new **Arduino Uno** project at [wokwi.com](https://wokwi.com/projects/new/arduino-uno).
2. Copy `sketch.ino` and `diagram.json` into their matching tabs, add **`LiquidCrystal I2C`** in the Library Manager, and start the simulation.

---

## Controls & Demo Guide

Click the simulation canvas to use keyboard shortcuts, or click the on-screen buttons directly:

| Button | Color | Key | Action |
|---|---|---|---|
| **UP** | Blue | `ArrowUp` | Scroll up / increment |
| **DOWN** | Blue | `ArrowDown` | Scroll down / decrement |
| **OK** | Green | `Enter` | Open menu / confirm |
| **BACK** | Red | `Escape` | Go back / cancel |
| **MANUAL** | Magenta | `M` | Quick-launch Manual Dispense |
| **IR PILL** | Yellow | `P` | Simulate a pill passing the IR sensor |

### Quick Feature Tests
1. **Manual Dispense + IR Detection:** Press **`M`** → pick Capsule & Qty → press **`Enter`** → click **`IR PILL`** (`P`) while the stepper spins to confirm pill delivery (`Pill 1/1 OK!`).
2. **Missed Pill Auto-Retry:** Start a dispense and do **not** press `P` → after the first spin, the LCD displays `No pill! Retry..` and the motor automatically spins once more.
3. **Aggressive Loosen (`CW <-> CCW`):** Press **`Enter` → `3.Loosen Pills`** → pick Capsule 1, 2, or Both → watch the stepper rapidly oscillate CW and CCW.
4. **Weekly/Daily Schedule Demo:** Press **`Enter` → `2.Set Schedule`** → configure & select `>> SAVE SCHED <<`. Switch clock speed via **`Enter` → `6.Sim Speed` → `60x`** (or type `TIME 1 8 0 55` in Serial Monitor) to trigger the scheduled dispense within seconds.

### Serial Monitor Commands (`115200` baud)
- `DISP <cap 1-2> <qty>` — Dispense pills (e.g., `DISP 1 2`)
- `LOOSEN <cap 1-2>` — Run aggressive CW/CCW loosening (e.g., `LOOSEN 1`)
- `TIME <dow 0-6> <h> <m> [s]` — Jump clock (`0=Sun..6=Sat`, e.g., `TIME 1 8 0 55`)
- `SPEED <1|10|60>` — Set simulation clock speed
- `SCHED <id 1-4> <on> <cap> <h> <m> <qty> <mask>` — Configure schedule (`127`=Daily, `62`=Mon–Fri)
- `INV <cap 1-2> <count>` — Set pill count
- `STATUS` / `HELP` — Print system status or command list

---

## Reference
- Canadian Institute for Health Information (CIHI). *Drug Use Among Seniors in Canada, 2021 — Data Tables*. Ottawa, ON: CIHI; 2022.
