# TinyBeam-1K-FlashlightDRV

**English** | [简体中文](./README_ZH.md)

**`MCU: ATtiny13A`** · **`Flash: 992 / 1024 B (96.9%)`** · **`SRAM: 0 B static / 12 B peak stack`** · **`EEPROM: 30-slot wear-leveling (62 / 64 B)`** · **`License: MIT`**

An open-source bare-metal replacement firmware written for the ATtiny13A (`1 KB` Flash / `64 B` SRAM / `64 B` EEPROM) PWM-DAC op-amp linear constant-current tail-clicky flashlight driver board sold by Taobao store **StarFish 海星手电筒 (17mm 3A 5-Group Edition)**. This project is an independent open-source rewrite and is not affiliated with the original board manufacturer.

> **AI-Assisted Development Note**: This firmware was developed using the **Antigravity** platform with **Gemini 4** and **GPT-6** series models across hardware path analysis, firmware architecture design, extreme Flash size optimization, serial bench diagnostics, and instruction-level disassembly red-team review. It has passed full functional verification on a real driver PCB under a 2.8 A LED load.

## Core Features

- **Bare-Metal Minimalist Architecture**: Compiled with `-nostartfiles` using a custom `10 B` startup vector table adjacent to the `PROGMEM` mode lookup table. Global interrupts remain disabled for deterministic timing, with `0 B` static `.data/.bss` usage.
- **Capacitor-Free `FCNT + CNT` Tail-Clicky UI**: Operates reliably without a large off-time capacitor—even when power-down to BOD reset takes only `~10 ms`. A single click restores the memorized mode, subsequent short clicks cycle modes, rapid taps within the dark boot window jump directly to Strobe or SOS, and built-in multi-tap gestures support per-mode deletion and factory reset.
- **Dual-Layer Anti-Brick EEPROM Wear-Leveling**: Uses a 30-slot × 2-byte ring buffer (`Addr 4..63`, skipping damaged `Addr 2` on the sample board) for ~3,000,000 write cycles. Writes follow a strict `byte1 (chk + FCNT) → byte0 (CNT + mode) → full 16-bit readback verification → erase old slot` sequence with bad-slot hot-skipping. If EEPROM is completely blank on first boot or fails entirely, the driver safely falls back to 100% output with full LVP and thermal protection (no reset loop).
- **16-Tick Boxcar Low-Voltage Protection (LVP)**: Averages `16` ticks (`~326 ms` = 4 Strobe cycles) to filter PWM/Strobe ripple. Separates the `2.75 V` shutdown threshold from the `2.40 V` EEPROM write guard, includes zero-overhead compile-time 2-point linear calibration, and signals status via `PB3` op-amp blink dips (`20 ms` dark / `180 ms` bright).
- **`49 Hz` NTC Proportional Thermal Foldback**: After a `5 s` startup grace period, samples the NTC every `~20.4 ms` using ratiometric `VCC` reference. Foldback begins at `~55°C` across a `~10°C` proportional band down to a `10%` floor, with fast drop (`-1 LSB / tick`) and slow recovery (`+1 LSB / 8 ticks`). An unsigned 8-bit wraparound shift simultaneously catches both NTC short-circuit and open-circuit/cold-joint faults (clamping output to `10%`), and thermal throttling is decoupled from LVP via `max_pwm`.
- **Standalone Bench Diagnostic Firmware**: Includes a cycle-exact (`125 cycles/bit` inline assembly) `PB0` software-UART 10-bit ADC diagnostic tool that performs zero EEPROM writes, enabling clean per-board LVP calibration.

## Hardware Topology & Pinout

<p align="center">
  <img src="./assets/driver_board.jpg" alt="StarFish 17mm 3A ATtiny13A Flashlight Driver Board" width="380">
</p>

- **MCU**: ATtiny13A (`4.8 MHz` internal RC oscillator, undivided, `1.8 V` BOD enabled).
- **Power Rail**: `Battery+` → reverse-polarity diode → `XC6206P282MR` (`2.80 V` LDO) → MCU `VCC`.
- **Constant-Current Stage**: `PB1 (OC0B)` PWM → `1 MΩ (01E)` + RC low-pass filter + `22.6 kΩ (35C)` pulldown → SOT-23-5 op-amp `IN+` → MOSFET + `20 mΩ` current-sense resistor (`~2.8 A` full load).
- **Battery Voltage Sense**: Tapped **before** the reverse-polarity diode through a `22 kΩ + 4.7 kΩ` resistor divider → `PB2 (ADC1)` (measured against `1.1 V` internal reference).
- **Thermal Sense**: `10 kΩ` pull-up to `VCC` + `10 kΩ (B3950)` NTC to `GND` → `PB4 (ADC2)` (ratiometric to `VCC`).

| Pin | Port / Function | Role | Notes |
| :-: | :--- | :--- | :--- |
| 1 | `PB5 / RESET` | ISP Reset | Standard AVR ISP reset |
| 2 | `PB3` | Op-Amp `VCC` Enable | Driven HIGH to enable LED current; pulsed LOW for `20 ms` blink dips |
| 3 | `PB4 / ADC2` | NTC Thermal Sense | Digital input buffer disabled (`ADC2D`) |
| 4 | `GND` | Ground | Common ground |
| 5 | `PB0 / MOSI` | ISP / Soft-UART TX | NC on PCB; driven LOW in production firmware, TX output in diagnostic firmware |
| 6 | `PB1 / OC0B / MISO` | PWM-DAC Output | 8-bit Phase-Correct PWM (`/8`, `~1.18 kHz` nominal) |
| 7 | `PB2 / ADC1 / SCK` | Battery Voltage Sense | `22 kΩ + 4.7 kΩ` divider; digital input buffer disabled (`ADC1D`) |
| 8 | `VCC` | `2.80 V` LDO Supply | Powered by `XC6206P282MR` |

## Modes & Tail-Clicky UI

### User Operation Flowchart

```mermaid
flowchart LR
    OFF(["OFF"]) --> TAP{"Tail-Switch Press"}

    TAP -->|"2 rapid taps (<224 ms dark window)"| STRB["12.25 Hz Strobe (100%)"]
    TAP -->|"3+ rapid taps (<224 ms dark window)"| SOS["Morse SOS (100%)"]
    TAP -->|"1 normal click (hold on)"| ON["Light Up Memorized Mode"]

    ON -->|"Stay on (~1 s)"| MEM["1x Dark Dip (20 ms) -> Mode Memorized"]
    ON -->|"Short half-press within 1 s (1..9x)"| CYC["Cycle Next Enabled Steady Mode"]
    CYC --> ON

    ON -->|"10..19 half-presses within 1 s, then hold"| DEL["3x Warning Dips -> Delete Current Mode & Reboot"]
    ON -->|"20+ half-presses within 1 s, then hold"| RST["5x Warning Dips -> Factory Reset All 7 Modes & Reboot"]

    MEM --> RUN["Active Run (>5 s): 16-Tick LVP + 49 Hz NTC Thermal"]
    STRB --> RUN
    SOS --> RUN
    RUN -->|"<2.75 V (all modes)"| SLP(["3x Dips -> Permanent Sleep"])
```

### Software State Machine

Editable source (EN & ZH): [`尾按手电逻辑.drawio`](./尾按手电逻辑.drawio)

<p align="center">
  <img src="./assets/state_machine_en.png" alt="TinyBeam-1K-FlashlightDRV Software State Machine" width="900">
</p>

### 7 Steady Brightness Levels (`mode_pwm[7]`)

| Index | `0` | `1` | `2` | `3` | `4` | `5` | `6` |
| :-: | :-: | :-: | :-: | :-: | :-: | :-: | :-: |
| PWM Value | `1` | `10` | `26` | `64` | `128` | `191` | `255` |
| Nominal Output | `~0.4%` (Moonlight) | `~4%` | `10%` | `25%` | `50%` | `75%` | `100%` |

### Tail-Clicky Quick Reference

| Action | Gesture / Trigger | Visual Feedback | Behavior |
| :--- | :--- | :--- | :--- |
| **Normal Turn-On & Auto Memory** | Turn on from OFF and stay on | `~224 ms` dark window (`40 ms` debounce + `184 ms` decision), then `1` dark dip (`20 ms`) at `~1 s` | Restores memorized steady mode; commits mode & resets tap counter at `~1 s` |
| **Mode Cycling** | Short off-on (`< 1 s`) while on (`CNT = 1..9`) | Lights up in next enabled mode | Advances cyclically through enabled steady modes |
| **Strobe / SOS** | From OFF, rapid taps within the `~224 ms` dark window | Immediate Strobe (`2` taps) or SOS (`≥ 3` taps) | `2` taps = `12.25 Hz` Strobe; `≥ 3` taps = standard Morse SOS. Clears `CNT` without overwriting memorized steady mode |
| **Delete Current Mode** | `10 ~ 19` short half-presses within `1 s` window, then hold | `3` warning dips at `~1 s` (cut power during dips to abort) | Writes updated mode mask to EEPROM and soft-resets to next enabled mode; if all modes are deleted, auto-restores all 7 |
| **Factory Reset** | `≥ 20` short half-presses within `1 s` window, then hold | `5` warning dips at `~1 s` | Restores all 7 steady modes to default mask and soft-resets |
| **Low-Voltage Protection (LVP)** | Automatic after `5 s` grace period (16-tick `~326 ms` average) | `3` warning dips per step-down or shutdown | Steady modes `< 3.20 / 3.10 / 3.00 V` cap output to `50% / 25% / 10%`; all modes (incl. Strobe/SOS) `< 2.75 V` enter permanent Power-down sleep (physical power-cycle to reset) |

## Resource Breakdown

Measured from `build/firmware.elf` and `build/firmware.lss` compiled with `avr-gcc 16.1.0` (`-Os -flto -nostartfiles -Wl,--gc-sections`):

| Subsystem | Components | Size (B) | % of Code | % of 1 KB Flash |
| :--- | :--- | :-: | :-: | :-: |
| **EEPROM Storage, Wear-Leveling & Fail-Safe** | `ee_commit` (114) + `ee_pack_b1` (24) + `ee_write` (20) + `ee_read` (12) + boot ring scan (132) + Layer-1 fallback (36) | **338 B** | 34.1% | 33.0% |
| **Mode State Machine & UI** | `mode_pwm` + align (8) + `mode_bit` (16) + `next_enabled_mode` (32) + 4-branch decision & light-up (138) + 1 s save/delete/reset (106) | **300 B** | 30.2% | 29.3% |
| **Shared HAL & Startup** | `__vectors` (10) + peripheral init/debounce (26) + `adc_read8` (18) + `wait_ovf` (16) + `blink_dip` (32) | **102 B** | 10.3% | 10.0% |
| **LVP & Permanent Sleep** | 16-tick boxcar (34) + 3-tier step-down (44) + `< 2.75 V` sleep (22) | **100 B** | 10.1% | 9.8% |
| **Strobe & SOS Engine** | `12.25 Hz` Strobe + `0x6B` Morse SOS (72) + main loop tick (8) | **80 B** | 8.1% | 7.8% |
| **`49 Hz` NTC Thermal Foldback** | Open/short `-2` wraparound + `swap/com` foldback + fast-drop/slow-rise (72) | **72 B** | 7.3% | 7.0% |
| **Total** | `.data = 0 B`, `.bss = 0 B`, **`32 B` Flash free** | **992 / 1024 B** | **100.0%** | **96.9%** |

- **SRAM**: `0 B` static variables; **`12 / 64 B` (`18.8%`)** worst-case stack depth (`main → ee_commit → ee_write → ee_read`).
- **EEPROM**: **`62 / 64 B`** utilized (`Addr 0~1` mode mask + checksum `2 B`, `Addr 4~63` 30-slot ring buffer `60 B`; skips damaged `Addr 2` + unused `Addr 3` = `2 B`).

## Build & Flash Guide

### Prerequisites

- **Toolchain**: `avr-gcc 16.1.0` from [ZakKemble/avr-gcc-build](https://github.com/ZakKemble/avr-gcc-build), extracted to `tools/avr-gcc-16.1.0-x64-windows/` (or update `$GccBin` in `build.ps1`).
- **Programmer**: `avrdude` (`v8.3` recommended) with a `USBasp` programmer (WinUSB driver).

### Building

```powershell
# Build production firmware (outputs build/firmware.hex, .elf, .lss)
.\build.ps1

# Build standalone 10-bit ADC calibration diagnostic firmware
.\build.ps1 src\adc_diag.c

# Build 49 Hz NTC/ADC streaming diagnostic firmware
.\build.ps1 src\adc_diag_49hz.c
```

### Flashing & Fuses

> **Hardware Safety Warning**:
> 1. The driver board runs off a **`2.80 V` LDO**—set your USBasp voltage jumper to **`3.3 V`** (never `5 V`) and always pass `-B 2kHz` to match the slow factory/internal clock.
> 2. Factory StarFish boards ship with lock bits set to **`lock = 0xFC` (Mode 3)**; you **must** perform a chip erase (`-e`) first before programming fuses or Flash.

- **Fuse Settings**:
  - `lfuse = 0x75`: `4.8 MHz` internal RC oscillator, undivided (`CKDIV8` unprogrammed), `EESAVE = 1` (EEPROM erased on chip erase). Use `0x35` if you want to preserve EEPROM across reflashes.
  - `hfuse = 0xFD`: Brown-Out Detection enabled at `1.8 V` (`1.7 ~ 2.0 V`).

```powershell
# 1. Chip erase + program fuses (required on first flash)
avrdude -c usbasp -p t13a -B 2kHz -e -U lfuse:w:0x75:m -U hfuse:w:0xfd:m

# 2. Flash production firmware
avrdude -c usbasp -p t13a -B 2kHz -U flash:w:build/firmware.hex:i
```

## Per-Board LVP Calibration & Thermal Tuning

### Two-Point LVP Calibration

Because the ATtiny13A internal `1.1 V` bandgap reference has a ±9% factory tolerance (which can shift voltage thresholds by up to ±0.2 V), `src/config.h` provides zero-overhead compile-time 2-point linear calibration macros:

```c
#define CAL_V1_MV    3287L
#define CAL_ADC1_X40 5265L
#define CAL_V2_MV    4184L
#define CAL_ADC2_X40 6717L
```

1. **Flash Diagnostic Firmware**: Build and flash `src/adc_diag.c` (`build/adc_diag.hex`). Do **not** use `src/adc_diag_49hz.c` for LVP calibration as it does not output the `VST:` line.
2. **Connect USB-TTL**: Disconnect the USBasp completely. Wire MCU Pin 5 (`PB0/MOSI`) → USB-TTL `RX` and Pin 4 (`GND`) → `GND` (never connect `VCC` or `TX`). Power `B+`/`GND` from a bench power supply with **no LED load** connected. Sweep a custom baud rate between **`31000 ~ 42000 bps`** in `500 ~ 1000 bps` steps (`8N1`; nominal is `38400 bps`, while the sample board at `~4.15 MHz` locked cleanly at `33200 bps`) until lines like `===K32,M0===` and `VST:526,527,33694` appear cleanly.
3. **Measure & Compute**: Set the bench supply near `~3.2 V` and `~4.2 V`, measuring the exact voltage directly at the `B+`/`GND` pads with a multimeter (`CAL_V1_MV`, `CAL_V2_MV`). Record the 3rd field (`sum64`) from `VST:min,max,sum64` under `===K32,M0===`, then compute:
   $$\text{CAL\_ADCx\_X40} = \text{round}\left(\frac{\text{sum64} \times 10}{64}\right)$$
   *Example*: At `3.287 V`, `VST:526,527,33694` gives `33694 × 10 / 64 = 5264.69 ≈ 5265L`. Update `src/config.h` and rebuild with `.\build.ps1`.

> **Without a USB-TTL Adapter**: Each 8-bit ADC step is `1 LSB ≈ 24.7 mV`. You can directly adjust `ADC_VBAT_*` thresholds in `src/config.h`, or shift both `CAL_V1_MV` and `CAL_V2_MV` equally by the observed millivolt offset (e.g., `+70 mV`).

### NTC Thermal Threshold Tuning (`THERM_START`)

For a `10 kΩ` pull-up + `10 kΩ` NTC divider (`±2` counts ≈ `±1.3°C`), adjust `THERM_START` in `src/config.h` using the table below:

| Target Start Temp | B3950 NTC | B3435 NTC |
| :-: | :-: | :-: |
| `50°C` | `187` | `181` |
| `55°C` | **`196`** *(default)* | `189` |
| `60°C` | `204` | **`196`** *(default)* |
| `65°C` | `211` | `203` |

<p align="center">
  <img src="./assets/thermal_test.jpg" alt="Thermal camera bench verification on bare pill (Cen 53.3°C, Max 62.8°C)" width="440"><br>
  <sub>Bare-pill steady-state thermal regulation bench test (<code>THERM_START = 196</code>, ambient 21.6°C → pill 53.3°C, hotspot 62.8°C).</sub>
</p>

## Directory Structure

```text
TinyBeam-1K-FlashlightDRV/
├── assets/
│   ├── driver_board.jpg     # Target 17mm 3A ATtiny13A driver PCB photo
│   ├── state_machine_en.png # English software state-machine diagram
│   └── thermal_test.jpg     # Bare-pill thermal regulation bench photo
├── src/
│   ├── config.h             # User-tunable thresholds, calibration macros, mode PWM table
│   ├── main.c               # Production bare-metal firmware (992 B)
│   ├── adc_diag.c           # Standalone PB0 soft-UART 10-bit ADC calibration tool
│   └── adc_diag_49hz.c      # 49 Hz NTC/ADC streaming diagnostic tool
├── build/                   # Compiled outputs (.hex, .elf, .lss)
├── eeprom_tests/            # EEPROM endurance & wear-leveling test images
├── tools/                   # Local avr-gcc toolchain directory (gitignored)
├── .gitignore
├── LICENSE                  # MIT License
├── build.ps1                # PowerShell build script
├── 尾按手电逻辑.drawio       # Software state machine (ZH & EN editable source)
├── 尾按手电逻辑.drawio.png   # Chinese software state-machine diagram
├── progress.md             # Engineering log & version history
├── README.md               # English documentation (default)
└── README_ZH.md            # Chinese documentation
```

## FAQ

- **`avrdude: target doesn't answer` or Device Signature `00 00 00`**: Check that `-B 2kHz` is passed, verify your SOIC-8 test clip alignment, ensure the USBasp jumper is at `3.3 V`, and remember that factory locked chips require `-e` (chip erase) first.
- **First boot after flashing lights up at 100% brightness**: Expected behavior. A freshly erased EEPROM (`0xFF`) triggers the safe first-boot fallback (100% output with full LVP & thermal protection) and initializes the mode mask/ring buffer after `~1 s`.
- **Garbled serial output from `adc_diag.c`**: The ATtiny13A internal `4.8 MHz` RC oscillator can drift up to ±10% (`~4.1 ~ 5.3 MHz`) across chips and supply voltages. Sweep custom baud rates between `31000 ~ 42000 bps` rather than sticking to `38400 bps`.
- **Does skipping `Addr 2` hurt boards with intact EEPROM?**: No. `Addr 2` was skipped solely because the development sample board had a worn cell there; healthy boards simply use the same 30-slot ring (`Addr 4..63`, ~3,000,000 write cycles) with zero functional downside.

## Disclaimer

Lithium-ion batteries and high-current LED flashlights can generate significant heat and carry fire or over-discharge risks if mishandled. Always verify polarity, thermal contact, and LVP thresholds on a bench power supply before installing a live Li-ion cell. You build, flash, and use this firmware entirely at your own risk.
