# 2-Capsule Pill Sorting Dispenser — Wokwi Simulation Guide

## How to Run in Wokwi (30 Seconds)
1. Go to **[wokwi.com](https://wokwi.com/projects/new/arduino-uno)** and start a new **Arduino Uno** project.
2. Copy and paste these 3 files into the matching tabs in Wokwi:
   - **`sketch.ino`** → paste into the `sketch.ino` tab
   - **`diagram.json`** → paste into the `diagram.json` tab
   - **`libraries.txt`** → click the **Library Manager** tab and add **`LiquidCrystal I2C`** (or paste `libraries.txt` if using Wokwi in VS Code)
3. Click the green **Start Simulation** button!

---

## Controls (Click Buttons or Use Keyboard)
Make sure the circuit area is clicked/focused to use keyboard shortcuts:

| Button | Color | Keyboard Key | Pin | Function |
|---|---|---|---|---|
| **UP** | Blue | `ArrowUp` | `A0` | Scroll menu up / increase value |
| **DOWN** | Blue | `ArrowDown` | `A1` | Scroll menu down / decrease value |
| **OK** | Green | `Enter` | `A2` | Open Main Menu / confirm |
| **BACK** | Red | `Escape` | `A3` | Go back / cancel |
| **MANUAL** | Magenta | `M` | `D3` | Jump straight to Manual Dispense |
| **IR PILL** | Yellow | `P` | `D2` (`INT0`) | Simulate a pill passing the IR sensor beam |

---

## Demo Walkthrough (All Project Requirements)

### 1. Manual Dispense + IR Confirmation
1. Press **MANUAL** (`M`).
2. Pick **Capsule 1**, **Capsule 2**, or **Both** (`UP`/`DOWN`, then `OK`).
3. Pick **Quantity** (`1–10`, then `OK` twice to confirm).
4. Watch the stepper motor spin 1 full revolution (`360°`).
5. **Click `IR PILL` (or press `P`)** while it spins or right after -> LCD displays `Pill 1/1 OK!` and decrements the capsule count.

### 2. IR Sensor Miss → Automatic Extra Spin (Retry)
1. Start a dispense, and **do NOT press `IR PILL` (`P`)**.
2. After the first spin, the LCD displays **`No pill! Retry..`** and the motor **automatically spins once more**.
3. Click **`IR PILL` (`P`)** on the second spin to succeed — or leave it unpressed to see **`ERR:Jam/Empty!`** + **`Try Loosen Pills`** (handles jams safely without restarting).

### 3. Aggressive CW & CCW Pill Loosening
1. Press **OK** → scroll to **`3.Loosen Pills`** → press **OK**.
2. Pick **Capsule 1**, **Capsule 2**, or **Both** → press **OK**.
3. Watch the stepper motor aggressively oscillate back and forth CW ↔ CCW to loosen jammed pills.

### 4. Weekly / Daily Scheduling
1. Press **OK** → **`2.Set Schedule`** → select Schedules `#1`–`#4`.
2. Set **ON/OFF**, **Capsule 1 or 2**, **Hour (24h)**, **Minute**, **Quantity**, and **Days** (`Daily`, `Mon-Fri`, `Sat-Sun`, or press `OK` on Days to toggle individual `S M T W T F S` days).
3. **Fast demo tip:** Schedule `#1` is pre-enabled for **08:01 Daily (Capsule 1, 1 pill)** and the clock starts at **MON 08:00:00**. Either wait 1 minute, OR type `TIME 1 8 0 55` in the Wokwi Serial Monitor to jump 5 seconds before the scheduled dispense!

---

## Serial Monitor Shortcuts (Optional)
- `DISP 1 2` — Dispense 2 pills from Capsule 1
- `LOOSEN 2` — Run aggressive CW/CCW loosen on Capsule 2
- `TIME 1 8 0 55` — Set clock to Monday `08:00:55` (5 seconds before Schedule #1!)
- `STATUS` — Print clock, inventory, and all 4 schedules
