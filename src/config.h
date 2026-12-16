/*
 * ATtiny13A Flashlight Driver - User Configuration & Hardware Mapping
 *
 * Modify calibration constants, thermal thresholds, mode brightness levels,
 * and timing parameters here without touching core driver logic in main.c.
 */

#ifndef CONFIG_H
#define CONFIG_H

#define F_CPU 4800000UL

#include <avr/io.h>
#include <stdint.h>

/* ============================================================================
 * 1. Hardware Pin & ADC Channel Mapping
 *    Pin 1 (PB5/RESET) : External Reset / ISP
 *    Pin 2 (PB3)       : Op-Amp VCC Enable (HIGH = ON, LOW = OFF)
 *    Pin 3 (PB4/ADC2)  : NTC Thermistor (10k pull-up to VCC + ~10k B3950 NTC to GND)
 *    Pin 4 (GND)       : Ground
 *    Pin 5 (PB0/MOSI)  : Unused (NC, driven LOW to eliminate floating input leakage in sleep)
 *    Pin 6 (PB1/OC0B)  : PWM-DAC -> 1M (01E) -> RC + 22.6k (35C) -> Op-Amp IN+
 *    Pin 7 (PB2/ADC1)  : Battery Divider 22k + 4.7k (LVP ADC)
 *    Pin 8 (VCC)       : 2.80V LDO (XC6206P282MR)
 * ============================================================================ */
#define OPAMP_EN_PIN    PB3
#define PWM_PIN         PB1
#define MUX_VBAT        (_BV(REFS0) | _BV(ADLAR) | 1U) /* 1.1V internal ref, ADC1 (PB2) */
#define MUX_NTC         (_BV(ADLAR) | 2U)              /* VCC ratiometric ref, ADC2 (PB4) */

/* ============================================================================
 * 2. Brightness Modes (8-bit Phase-Correct PWM, TOP=255, ~1176.5 Hz @ 4.8 MHz)
 * ============================================================================ */
#define NUM_MODES      7U
#define MODE_STROBE    0x80U  /* Signed int8 < 0 skips LVP steady step-down */
#define MODE_SOS       0x81U
#define MODE_ALL_MASK  0x7FU
#define MODE_50_IDX    4U
#define MODE_25_IDX    3U
#define MODE_10_IDX    2U

#define MODE_PWM_TABLE { \
    1,    /* 0: ~0.4% (min 8-bit step = 1/255) */ \
    10,   /* 1: ~4%   (10/255 = 3.92%)         */ \
    26,   /* 2: 10%                            */ \
    64,   /* 3: 25%                            */ \
    128,  /* 4: 50%                            */ \
    191,  /* 5: 75%                            */ \
    255   /* 6: 100%                           */ \
}

/* ============================================================================
 * 3. Board-Calibrated 2-Point LVP Linear Fit (compile-time constant folding)
 *    Measured on target PCB (22k + 4.7k divider, ~1.113V internal bandgap):
 *      Point 1: 3.287 V -> 10-bit ADC mean 526.464 (sum64 * 10 / 64 = 5265)
 *      Point 2: 4.184 V -> 10-bit ADC mean 671.701 (sum64 * 10 / 64 = 6717)
 *    Because ADCH (ADLAR=1) truncates to floor(adc10/4), `vbat < N` triggers
 *    right at adc10 = 4*N (actual: 3.198 / 3.099 / 3.000 / 2.753 / 2.407 V).
 * ============================================================================ */
#define CAL_V1_MV      3287L
#define CAL_ADC1_X40   5265L   /* 526.464 * 10 */
#define CAL_V2_MV      4184L
#define CAL_ADC2_X40   6717L   /* 671.701 * 10 */

#define VBAT_MV_TO_ADCH(mv) ((uint8_t)( \
    ((CAL_ADC1_X40 * (CAL_V2_MV - CAL_V1_MV)) + \
     ((int32_t)(mv) - CAL_V1_MV) * (CAL_ADC2_X40 - CAL_ADC1_X40) + \
     20L * (CAL_V2_MV - CAL_V1_MV)) / \
    (40L * (CAL_V2_MV - CAL_V1_MV))))

#define ADC_VBAT_3V2   VBAT_MV_TO_ADCH(3200) /* -> 128 (3.198 V) */
#define ADC_VBAT_3V1   VBAT_MV_TO_ADCH(3100) /* -> 124 (3.099 V) */
#define ADC_VBAT_3V0   VBAT_MV_TO_ADCH(3000) /* -> 120 (3.000 V) */
#define ADC_VBAT_2V75  VBAT_MV_TO_ADCH(2750) /* -> 110 (2.753 V) -> LVP shutdown */
#define ADC_VBAT_2V4   VBAT_MV_TO_ADCH(2400) /* -> 96  (2.407 V) -> E2P write guard */

/* ============================================================================
 * 4. NTC Proportional Foldback (10k pull-up to VCC + 10k B3950 NTC to GND)
 *    t = ~ADCH = 255 - round(256 * R_ntc / (10k + R_ntc))
 *    ~55C (2.98k): ADCH=59 -> t=196 (THERM_START)
 *    ~65C (2.08k): ADCH=44 -> t=211 (over=15 -> THERM_MIN_PWM = 26 = 10%)
 *    NTC open-circuit (ADCH >= 254 -> ~ADCH <= 1) wraps to 254..255 via -2 shift -> 10%
 * ============================================================================ */
#define THERM_START     196U
#define THERM_MIN_PWM   26U

/* ============================================================================
 * 5. UI Counters & Timing (nominal @ 4.8 MHz: 1 ovf = 850 us, 1 tick = 20.4 ms)
 * ============================================================================ */
#define FCNT_MAX          3U    /* 1 = steady, 2 = Strobe, 3 = SOS */
#define CNT_MAX           21U

#define OVF_PER_TICK      24U
#define OVF_BOOT_DBNC     47U   /* 47 * 0.85 ms = 39.95 ms (~40 ms) boot debounce before E2P write */
#define OVF_FCNT_WIN      217U  /* 217 * 0.85 ms = 184.45 ms (47+217=264 ovf = 224.4 ms total) */
#define TICKS_MEM_SAVE    46U   /* ~938 ms (< 1.0 s) memory/delete/reset delay */
#define TICKS_LVP_GRACE   245U  /* ~5.00 s LVP & thermal grace period */
#define TICKS_MON_WIN     16U   /* 16 * 20.4 ms = 326.4 ms (= 4 Strobe cycles) LVP boxcar window */
#define OVF_DIP_OFF       24U   /* 24 * 0.85 ms = 20.4 ms (~20 ms) crisp dark blink dip */
#define OVF_DIP_ON        212U  /* 212 * 0.85 ms = 180.2 ms (~180 ms) recovery (200.6 ms/cycle) */
#define TICKS_SOS_UNIT    10U   /* ~204 ms initial SOS dot */
#define STROBE_HALF_TICKS 2U    /* 2 * 20.4 ms = 40.8 ms -> 12.25 Hz, 50% duty */

/* ============================================================================
 * 6. EEPROM Wear-Leveling Layout (64 bytes total, Addr 2 skipped)
 * ============================================================================ */
#define EE_MASK_ADDR      0U
#define EE_MASK_CHK_ADDR  1U
#define EE_RING_START     4U
#define EE_RING_END       64U
#define EE_MASK_XOR       0xA5U
#define EE_STATE_XOR      0x15U
#define EE_SLOT_REG       OCR0A

#endif /* CONFIG_H */
