/*
 * ATtiny13A 49 Hz Production-Cadence Dual-Reference Switching Diagnostic
 *
 * Tests exact 49 Hz (wait_ovf(24) = ~20.4 ms) continuous VBAT <-> NTC switching
 * with 1 dummy conversion (exact v7 adc_read8 sequence) under 3 live states:
 *   S0: PWM 50% (PB3=1, OCR0B=128)
 *   S1: Dynamic PWM ramp (PB3=1, OCR0B stepping every 20.4 ms tick, simulating 49 Hz thermal slew)
 *   S2: 12.25 Hz Strobe (OCR0B=255, PB3 toggled via PINB every 2 ticks immediately before sampling)
 *
 * Runs 16 consecutive 49 Hz ticks per window with ZERO UART output during sampling,
 * then captures settled 10-bit ground-truth (vref10, nref10) and prints one CSV line on PB0:
 *   S<0|1|2>:<v8_min>,<v8_max>,<v8_avg>,<v10_min>,<v10_max>,<v10_sum16>,<vref10>,<n10_min>,<n10_max>,<n10_sum16>,<nref10>
 *
 * Does NOT touch EEPROM. Exact 125 cycles/bit UART TX on PB0 (nominal 38400 @ 4.8 MHz; ~33200 bps on this MCU).
 */

#define F_CPU 4800000UL

#include <avr/io.h>
#include <avr/pgmspace.h>
#include <stdint.h>

#define TX_PIN          PB0
#define PWM_PIN         PB1
#define OPAMP_EN_PIN    PB3

#define MUX_VBAT        (_BV(REFS0) | _BV(ADLAR) | 1U) /* 1.1V ref, ADC1 (PB2) */
#define MUX_NTC         (_BV(ADLAR) | 2U)              /* VCC ref,  ADC2 (PB4) */
#define OVF_PER_TICK    24U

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

static __attribute__((noinline)) void uart_tx(uint8_t b) {
    uint8_t bits = 10U;
    uint8_t dly;
    __asm__ __volatile__(
        "clc\n\t"
        "0:\n\t"
        "brcs 1f\n\t"
        "nop\n\t"
        "cbi %[port], %[pin]\n\t"
        "rjmp 2f\n\t"
        "1:\n\t"
        "sbi %[port], %[pin]\n\t"
        "nop\n\t"
        "nop\n\t"
        "2:\n\t"
        "sec\n\t"
        "ror %[byte]\n\t"
        "ldi %[dly], 37\n\t"
        "3:\n\t"
        "dec %[dly]\n\t"
        "brne 3b\n\t"
        "rjmp 4f\n\t"
        "4:\n\t"
        "nop\n\t"
        "dec %[bits]\n\t"
        "brne 0b\n\t"
        : [byte] "+r" (b),
          [bits] "+r" (bits),
          [dly]  "=&d" (dly)
        : [port] "I" (_SFR_IO_ADDR(PORTB)),
          [pin]  "I" (TX_PIN)
    );
}

static const uint16_t p10[4] PROGMEM = { 10000U, 1000U, 100U, 10U };

static __attribute__((noinline)) void uart_tx_u16(uint16_t v) {
    uint8_t started = 0U;
    for (uint8_t i = 0U; i < 4U; i++) {
        uint16_t d = pgm_read_word(&p10[i]);
        uint8_t c = '0';
        while (v >= d) {
            v -= d;
            c++;
        }
        if (c != '0' || started) {
            uart_tx(c);
            started = 1U;
        }
    }
    uart_tx((uint8_t)('0' + (uint8_t)v));
}

static __attribute__((noinline)) void uart_tx_csv(uint16_t v) {
    uart_tx_u16(v);
    uart_tx(',');
}

static __attribute__((noinline)) void wait_ovf(uint8_t left) {
    do {
        while (!(TIFR0 & _BV(TOV0))) {
        }
        TIFR0 = _BV(TOV0);
    } while (--left);
}

static __attribute__((noinline)) uint16_t adc_conv10(void) {
    ADCSRA |= _BV(ADSC);
    while (ADCSRA & _BV(ADSC)) {
    }
    uint8_t lo = ADCL;
    uint8_t hi = ADCH;
    return (uint16_t)(((uint16_t)hi << 2) | (lo >> 6));
}

static __attribute__((noinline)) uint16_t adc_read_n(uint8_t mux, uint8_t n) {
    ADMUX = mux;
    uint16_t v = 0U;
    while (n--) {
        v = adc_conv10();
    }
    return v;
}

static __attribute__((noinline)) void run_49hz_window(uint8_t mode) {
    uint8_t v8_lo = 255U, v8_hi = 0U;
    uint16_t v8_sum = 0U;
    uint16_t v10_lo = 1023U, v10_hi = 0U, v10_sum = 0U;
    uint16_t n10_lo = 1023U, n10_hi = 0U, n10_sum = 0U;

    /* Start settled on NTC just like steady 49 Hz loop */
    adc_read_n(MUX_NTC, 4U);
    TIFR0 = _BV(TOV0);

    for (uint8_t t = 0U; t < 16U; t++) {
        wait_ovf(OVF_PER_TICK);

        if (mode == 2U && !(t & 1U)) {
            /* Exact v7 12.25 Hz Strobe toggle immediately before ADC sampling */
            PINB = _BV(OPAMP_EN_PIN);
        } else if (mode == 1U) {
            /* Dynamic PWM slew every 20.4 ms tick (255 down to 30) */
            OCR0B = (uint8_t)(255U - (uint8_t)(t * 15U));
        }

        /* Exact 49 Hz production sampling pair: VBAT (1 dummy) -> NTC (1 dummy) */
        uint16_t v10 = adc_read_n(MUX_VBAT, 2U);
        uint16_t n10 = adc_read_n(MUX_NTC, 2U);

        uint8_t v8 = (uint8_t)(v10 >> 2);
        if (v8 < v8_lo) v8_lo = v8;
        if (v8 > v8_hi) v8_hi = v8;
        v8_sum += v8;

        if (v10 < v10_lo) v10_lo = v10;
        if (v10 > v10_hi) v10_hi = v10;
        v10_sum += v10;

        if (n10 < n10_lo) n10_lo = n10;
        if (n10 > n10_hi) n10_hi = n10;
        n10_sum += n10;
    }

    /* Quiet settled ground-truth reference readings after the 16-tick window */
    PORTB = _BV(OPAMP_EN_PIN) | _BV(TX_PIN);
    if (mode == 1U) {
        OCR0B = 128U;
    }
    ADMUX = MUX_VBAT;
    wait_ovf(6U);
    adc_conv10();
    uint16_t vref10 = adc_conv10();

    ADMUX = MUX_NTC;
    wait_ovf(6U);
    adc_conv10();
    uint16_t nref10 = adc_conv10();

    uart_tx('S');
    uart_tx((uint8_t)('0' + mode));
    uart_tx(':');
    uart_tx_csv(v8_lo);
    uart_tx_csv(v8_hi);
    uart_tx_csv(v8_sum >> 4);
    uart_tx_csv(v10_lo);
    uart_tx_csv(v10_hi);
    uart_tx_csv(v10_sum);
    uart_tx_csv(vref10);
    uart_tx_csv(n10_lo);
    uart_tx_csv(n10_hi);
    uart_tx_csv(n10_sum);
    uart_tx_u16(nref10);
    uart_tx('\r');
    uart_tx('\n');
}

__attribute__((OS_main, externally_visible, used)) int main(void) {
    PORTB = _BV(TX_PIN);
    DDRB = _BV(OPAMP_EN_PIN) | _BV(PWM_PIN) | _BV(TX_PIN);
    TCCR0A = _BV(COM0B1) | _BV(WGM00);
    TCCR0B = _BV(CS01); /* /8 -> 1176.5 Hz nominal Phase-Correct PWM */

    DIDR0 = _BV(ADC1D) | _BV(ADC2D);
    ADCSRA = _BV(ADEN) | _BV(ADPS2) | _BV(ADPS0); /* /32 */

    wait_ovf(120U);
    adc_read_n(MUX_VBAT, 2U);

    for (;;) {
        for (uint8_t m = 0U; m < 3U; m++) {
            OCR0B = (m == 0U) ? 128U : 255U;
            PORTB = _BV(OPAMP_EN_PIN) | _BV(TX_PIN);
            wait_ovf(24U);
            run_49hz_window(m);
            run_49hz_window(m);
        }
    }
}
