/*
 * ATtiny13A Constant-Current Op-Amp Flashlight Firmware (v8 - Calibrated LVP + 49 Hz Thermal + Fail-Safe)
 *
 * Fuses:
 *   LFUSE = 0x75 (4.8 MHz internal RC, CKDIV8=1, EESAVE=1, SPIEN=0)
 *   HFUSE = 0xFD (BOD = 1.8V nominal [1.7..2.0V], safe with 2.8V LDO)
 *   CPU = 4.8 MHz (undivided), Timer0 /8 -> ~1.18 kHz PWM
 *
 * User-tunable parameters (pins, LVP 2-point calibration, NTC thresholds,
 * brightness modes, timing, EEPROM layout) live in config.h.
 */

#include "config.h"
#include <avr/pgmspace.h>

static const uint8_t mode_pwm[NUM_MODES] PROGMEM = MODE_PWM_TABLE;

/* Minimal startup at 0x0000: all interrupts stay disabled (SREG=0), reclaiming dead vector slots */
__attribute__((section(".vectors"), naked, used, externally_visible)) void __vectors(void) {
    __asm__ __volatile__(
        "eor r1, r1\n\t"
        "out %0, r1\n\t"
        "ldi r28, %2\n\t"
        "out %1, r28\n\t"
        "rjmp main\n\t"
        :
        : "I" (_SFR_IO_ADDR(SREG)),
          "I" (_SFR_IO_ADDR(SPL)),
          "M" (RAMEND)
    );
}

/*
 * Dual-reference 8-bit ADC read:
 * Switching between VCC (NTC) and 1.1V bandgap (VBAT) requires up to 70 us bandgap settling
 * and discarding the first conversion (ATtiny13A datasheet 14.6/14.8.2). At 150 kHz ADC clock,
 * 1 dummy conversion takes 86.7 us (> 70 us), so the 2nd reading is fully settled.
 */
static __attribute__((noinline)) uint8_t adc_read8(uint8_t mux) {
    ADMUX = mux;
    for (uint8_t i = 2U; i--; ) {
        ADCSRA |= _BV(ADSC);
        while (ADCSRA & _BV(ADSC)) {
        }
    }
    return ADCH;
}

static __attribute__((noinline)) uint8_t ee_read(uint8_t addr) {
    while (EECR & _BV(EEPE)) {
    }
    EEARL = addr;
    EECR |= _BV(EERE);
    return EEDR;
}

static __attribute__((noinline)) void ee_write(uint8_t addr, uint8_t val) {
    if (ee_read(addr) == val) {
        return;
    }
    /* EEARL already holds addr from ee_read(addr); EECR is guaranteed 0 (EEPM/EERIE unused, EEPE/EERE/EEMPE clear) */
    EEDR = val;
    EECR |= _BV(EEMPE);
    EECR |= _BV(EEPE);
}

static __attribute__((noinline)) uint8_t ee_pack_b1(uint8_t b0, uint8_t fcnt) {
    uint8_t chk = (uint8_t)((b0 ^ (b0 >> 2) ^ fcnt ^ EE_STATE_XOR) << 2);
    return (uint8_t)(chk | fcnt);
}

static __attribute__((noinline)) uint8_t ee_commit(uint8_t b0, uint8_t fcnt) {
    if (adc_read8(MUX_VBAT) < ADC_VBAT_2V4) {
        return 0U;
    }
    uint8_t old_slot = EE_SLOT_REG;
    uint8_t next = old_slot;
    uint8_t b1 = ee_pack_b1(b0, fcnt);
    /* Write-readback bad-slot hot-skip across all 30 ring slots before erasing old_slot */
    do {
        next += 2U;
        if (next >= EE_RING_END) {
            next = EE_RING_START;
        }
        /* Write checksum/fcnt byte (b1) before active marker (b0) */
        ee_write(next + 1U, b1);
        ee_write(next, b0);
        if (ee_read(next) == b0 && ee_read(next + 1U) == b1) {
            if (old_slot != next) {
                ee_write(old_slot, 0xFFU);
                while (EECR & _BV(EEPE)) {
                }
            }
            EE_SLOT_REG = next;
            return 1U;
        }
    } while (next != old_slot);
    return 0U;
}

static __attribute__((noinline)) uint8_t next_enabled_mode(uint8_t cur, uint8_t mask);

static void ee_write_mask(uint8_t mask) {
    ee_write(EE_MASK_ADDR, mask);
    ee_write(EE_MASK_CHK_ADDR, (uint8_t)(mask ^ EE_MASK_XOR));
}

static void ee_reset_with_mask(uint8_t cur_m, uint8_t new_mask) {
    uint8_t next_m = 0U;
    if (!new_mask) {
        new_mask = MODE_ALL_MASK;
    } else {
        next_m = next_enabled_mode(cur_m, new_mask);
    }
    if (ee_commit(next_m, 0U)) {
        ee_write_mask(new_mask);
        __asm__ __volatile__("rjmp __vectors");
    }
}

static inline uint8_t get_mode_pwm(uint8_t m) {
    return pgm_read_byte(&mode_pwm[m]);
}

static __attribute__((noinline)) void wait_ovf(uint8_t left) {
    do {
        while (!(TIFR0 & _BV(TOV0))) {
        }
        TIFR0 = _BV(TOV0);
    } while (--left);
}

static __attribute__((noinline)) void blink_dip(uint8_t count) {
    while (count--) {
        PORTB = 0;
        wait_ovf(OVF_DIP_OFF);
        PORTB = _BV(OPAMP_EN_PIN);
        wait_ovf(OVF_DIP_ON);
    }
}

static __attribute__((noinline)) uint8_t mode_bit(uint8_t idx) {
    uint8_t b = 1U;
    while (idx--) {
        b <<= 1;
    }
    return b;
}

static __attribute__((noinline)) uint8_t next_enabled_mode(uint8_t cur, uint8_t mask) {
    do {
        if (++cur >= NUM_MODES) {
            cur = 0U;
        }
    } while (!(mask & mode_bit(cur)));
    return cur;
}

static __attribute__((noreturn)) void enter_permanent_sleep(void) {
    TCCR0A = 0;
    PORTB = 0;
    ADCSRA = 0;
    MCUCR = _BV(SM1) | _BV(SE);
    for (;;) {
        __asm__ __volatile__("sleep");
    }
}

__attribute__((OS_main, externally_visible, used)) int main(void) {
    /* Keep op-amp OFF (PB3=0), OC0B disconnected (PB1=0), and unused PB0 driven LOW (no sleep leakage) */
    DDRB = _BV(OPAMP_EN_PIN) | _BV(PWM_PIN) | _BV(PB0);
    PORTB = 0;
    TCCR0A = _BV(WGM00);
    TCCR0B = _BV(CS01); /* /8 -> 1176.5 Hz @ 4.8 MHz */

    DIDR0 = _BV(ADC1D) | _BV(ADC2D);
    ADCSRA = _BV(ADEN) | _BV(ADPS2) | _BV(ADPS0); /* 4.8 MHz / 32 = 150 kHz */

    /* 1. Boot debounce (~40 ms) */
    wait_ovf(OVF_BOOT_DBNC);

    /* 2. Read & verify E2P, then write FCNT + 1 (skipped if < 2.4V) */
    uint8_t mode_mask = ee_read(EE_MASK_ADDR);
    uint8_t saved_mode = 0U;
    uint8_t cnt = 0U;
    uint8_t fcnt = 0xFFU; /* 0xFF sentinel = invalid/corrupted E2P */
    EE_SLOT_REG = EE_RING_END - 2U;

    if (mode_mask != 0U && mode_mask <= MODE_ALL_MASK &&
        ee_read(EE_MASK_CHK_ADDR) == (uint8_t)(mode_mask ^ EE_MASK_XOR)) {
        for (uint8_t a = EE_RING_START; a < EE_RING_END; a += 2U) {
            uint8_t b0 = ee_read(a);
            if (b0 != 0xFFU) {
                uint8_t b1 = ee_read(a + 1U);
                uint8_t f = b1 & 0x03U;
                uint8_t m = b0 & 0x07U;
                if (b1 == ee_pack_b1(b0, f) && m < NUM_MODES) {
                    EE_SLOT_REG = a;
                    saved_mode = m;
                    cnt = b0 >> 3;
                    fcnt = (f < FCNT_MAX) ? (f + 1U) : FCNT_MAX;
                    if (!ee_commit(b0, fcnt)) {
                        fcnt = f ? f : 1U;
                    }
                    break; /* Keeps half-erased old_slot recovery at 0 B extra cost */
                }
            }
        }
    }

    /* 3. Delay ~184 ms dark window (total turn-on wait unchanged at 224.4 ms) */
    wait_ovf(OVF_FCNT_WIN);

    /* 4. Validate E2P state after dark window: fail-safe to 100% (never soft-reset loop) */
    if (fcnt == 0xFFU) {
        if (adc_read8(MUX_VBAT) >= ADC_VBAT_2V4) {
            ee_write_mask(MODE_ALL_MASK);
        }
        mode_mask = MODE_ALL_MASK;
        saved_mode = NUM_MODES - 1U; /* 6: 100% max brightness emergency fallback */
        fcnt = 1U;
    }

    if (!(mode_mask & mode_bit(saved_mode))) {
        saved_mode = next_enabled_mode(saved_mode, mode_mask);
    }

    uint8_t cur_mode;
    uint8_t fx_timer = 0U;
    uint8_t fx_step = 0U;
    uint8_t action = 0U; /* 0=blinky(none), 1=save(1x), 2=delete(3x), 3=reset(5x) */
    uint8_t new_cnt = 0U;

    if (fcnt > 1U) {
        /* Rapid tap blinky branch: light blinky mode, clear FCNT=0 & interrupt/reset CNT=0 */
        if (fcnt == 2U) {
            cur_mode = MODE_STROBE;
            fx_timer = STROBE_HALF_TICKS;
        } else {
            cur_mode = MODE_SOS;
            fx_timer = TICKS_SOS_UNIT;
        }
        OCR0B = 255U;
    } else {
        /* FCNT == 1: clear FCNT=0, advance CNT+1 */
        new_cnt = (cnt < CNT_MAX) ? (cnt + 1U) : CNT_MAX;
        uint8_t m = saved_mode;
        /* Closed continuous CNT intervals matching drawio: 0..9=cycle, 10..19=delete, 20+=reset */
        if (cnt <= 9U) {
            uint8_t n = cnt;
            while (n--) {
                m = next_enabled_mode(m, mode_mask);
            }
            action = 1U;
        } else {
            action = (cnt <= 19U) ? 2U : 3U;
        }
        cur_mode = m;
        OCR0B = get_mode_pwm(m);
    }
    (void)ee_commit((uint8_t)((new_cnt << 3) | saved_mode), 0U);

    /* Light LED cleanly with preloaded OCR0B */
    TCCR0A = _BV(COM0B1) | _BV(WGM00);
    PORTB = _BV(OPAMP_EN_PIN);

    uint8_t max_pwm = OCR0B;
    uint16_t vbat_sum = 0U;
    uint8_t mon_cnt = 0U;
    uint8_t state_ticks = 0U;

    for (;;) {
        wait_ovf(OVF_PER_TICK);

        /* Shared 20.4 ms tick blinky generator: 12.25 Hz Strobe (2 ticks) & Morse SOS */
        if ((int8_t)cur_mode < 0 && --fx_timer == 0U) {
            PINB = _BV(OPAMP_EN_PIN);
            uint8_t d = STROBE_HALF_TICKS;
            if (cur_mode == MODE_SOS) {
                if (++fx_step >= 18U) {
                    fx_step = 0U;
                }
                d = TICKS_SOS_UNIT;
                uint8_t k = fx_step - 5U;
                if (fx_step == 17U) {
                    d = 70U;
                } else if (k < 7U && (mode_bit(k) & 0x6BU)) {
                    d = 30U;
                }
            }
            fx_timer = d;
        }

        if (state_ticks < TICKS_LVP_GRACE) {
            state_ticks++;
            /* delay 1s (~938 ms) action: fires once while state_ticks < 245 */
            if (state_ticks == TICKS_MEM_SAVE && action != 0U) {
                if (ee_commit(cur_mode, 0U)) {
                    blink_dip((uint8_t)((action << 1) - 1U));
                    if (action > 1U) {
                        uint8_t new_mask = (action == 2U) ? (mode_mask & (uint8_t)~mode_bit(cur_mode)) : 0U;
                        ee_reset_with_mask(cur_mode, new_mask);
                    }
                }
            }
        } else {
            /* 16-tick (326.4 ms = 4 Strobe cycles) boxcar LVP average */
            vbat_sum += adc_read8(MUX_VBAT);
            if (!(++mon_cnt & (TICKS_MON_WIN - 1U))) {
                uint8_t vbat = (uint8_t)(vbat_sum >> 4);
                vbat_sum = 0U;
                if (vbat < ADC_VBAT_3V2) {
                    if (vbat < ADC_VBAT_2V75) {
                        blink_dip(3U);
                        enter_permanent_sleep();
                    }
                    uint8_t cap = MODE_10_IDX;
                    if (vbat >= ADC_VBAT_3V0) {
                        cap++;
                    }
                    if (vbat >= ADC_VBAT_3V1) {
                        cap++;
                    }
                    /* Blinky modes (0x80/0x81) are negative as int8_t, so skip steady step-down */
                    if ((int8_t)cur_mode > (int8_t)cap) {
                        cur_mode = cap;
                        max_pwm = get_mode_pwm(cap);
                        if (OCR0B > max_pwm) {
                            OCR0B = max_pwm;
                        }
                        blink_dip(3U);
                    }
                }
            }

            /* 49 Hz proportional NTC foldback + fast-drop / slow-rise slew (-2 shift wraps open NTC ADCH>=254 to 10%) */
            uint8_t t = (uint8_t)(~adc_read8(MUX_NTC) - 2U);
            uint8_t cap = 255U;
            if (t > (uint8_t)(THERM_START - 2U)) {
                uint8_t over = (uint8_t)(t - (uint8_t)(THERM_START - 2U));
                _Static_assert(THERM_MIN_PWM <= 31U, "THERM_MIN_PWM > 31 breaks over>=15 monotonicity");
                cap = (over >= 15U) ? THERM_MIN_PWM : (uint8_t)~(uint8_t)(over << 4);
            }
            if (cap > max_pwm) {
                cap = max_pwm;
            }
            uint8_t pwm = OCR0B;
            if (pwm > cap) {
                pwm--;
            } else if (pwm < cap && !(mon_cnt & 7U)) {
                pwm++;
            }
            OCR0B = pwm;
        }
    }
}
