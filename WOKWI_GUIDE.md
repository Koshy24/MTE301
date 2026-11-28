# 2-Capsule Pill Sorting Dispenser — Wokwi Simulation Guide

## How to Run in Wokwi (30 Seconds)
1. Go to **[wokwi.com](https://wokwi.com/projects/new/arduino-uno)** and start a new **Arduino Uno** project.
2. Copy and paste:
   - **`sketch.ino`** → `sketch.ino` tab
   - **`diagram.json`** → `diagram.json` tab
   - Add **`LiquidCrystal I2C`** in Wokwi's **Library Manager** tab (or paste `libraries.txt` in VS Code Wokwi)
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

## Demo Walkthrough

### 1. Manual Dispense + IR Confirmation
1. Press **MANUAL** (`M`).
2. Pick **Capsule 1**, **Capsule 2**, or **Both**, pick **Quantity** (`1–10`), and press **OK** to confirm.
3. Watch the stepper motor arrow + degree display (`0° → 360°`) rotate smoothly.
4. **Click `IR PILL` (or press `P`)** while it spins or right after → LCD shows `Pill 1/1 OK!` and decrements the capsule count.

### 2. IR Sensor Miss → Automatic Extra Spin (Retry)
1. Start a dispense, and **do NOT press `IR PILL` (`P`)**.
2. After the first spin, LCD shows **`No pill! Retry..`** and the motor **automatically spins once more** (`360° → 720°`).
3. Click `IR PILL` (`P`) on the second spin to succeed — or leave it unpressed to see **`ERR:Jam/Empty!`** + **`Try Loosen Pills`**.

### 3. Aggressive CW & CCW Pill Loosening
1. Press **OK** → **`3.Loosen Pills`** → pick **Capsule 1**, **Capsule 2**, or **Both** → press **OK**.
2. Watch the motor aggressively oscillate back and forth CW ↔ CCW.

### 4. Weekly / Daily Scheduling (With Fast Sim Speed!)
1. Press **OK** → **`2.Set Schedule`** → select Schedules `#1`–`#4`.
2. Step through **State (`ON`) → Pill (`Cap 1`/`Cap 2`) → Hour → Min → Qty → Days (`Daily`, `Mon-Fri`, `Sat-Sun`, or `Custom..`) → `>> SAVE SCHED <<`**.
3. Make sure you press **OK** on **`>> SAVE SCHED <<`** — the LCD will confirm **`Sched #X Saved!`** and return to the Home screen.
4. **To see it trigger right away without waiting in real time:**
   - Open **OK → `6.Sim Speed`** and pick **`10x (1m = 6s)`** or **`60x (1m = 1s)`**, **OR**
   - Type `TIME 1 8 0 55` in the Serial Monitor to jump 5 seconds before Schedule `#1` (`08:01`), **OR**
   - Type `SPEED 60` in the Serial Monitor!
