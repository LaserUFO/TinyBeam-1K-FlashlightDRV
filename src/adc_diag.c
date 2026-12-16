/*
 * ATtiny13A ADC Sampling & Dual-Reference Switching Diagnostic Firmware
 *
 * Purpose:
 *   Characterize ADC sampling noise, dual-reference switching settling
 *   (VCC <-> 1.1V bandgap), channel crosstalk, ADC clock prescaler (/32 vs /64),
 *   and PB1 PWM / PB3 Op-Amp coupling on the actual flashlight driver PCB
 *   (intended for no-LED-load bench testing).
 *
 *   Does NOT touch EEPROM at all. Keeps exact v7 ADMUX (ADLAR=1), DIDR0,
 *   and Timer0 (1176.5 Hz Phase-Correct PWM) hardware configuration while
 *   reconstructing full 10-bit ADC codes (0..1023; code >> 2 == v7 ADCH).
 *
 * Wiring:
 *   Pin 5 (PB0 / MOSI) -> USB-TTL RX  (38400 bps, 8N1, exact 125 cycles/bit @ 4.8 MHz)
 *   Pin 4 (GND)        -> USB-TTL GND
 *   (Do NOT connect USB-TTL VCC or TX; power driver normally at battery pads.)
 *
 * Output per block (sweeps K=32/64 prescaler x M=0/1/2 drive mode):
 *   ===K<32|64>,M<0|1|2>===   (M0=OFF, M1=PB3 ON + 50% PWM, M2=PB3 ON + 100% PWM)
 *   VS0:c1,c2,c3,c4,c5,c6,ref   NTC(VCC)->VBAT(1.1V) 0ms gap, 6 consecutive convs + 5ms ref
 *   VS20:c1,c2,c3,c4,c5,c6,ref  NTC(VCC)->wait 20.4ms->VBAT(1.1V) (matches v7 tick gap)
 *   NS0:c1,c2,c3,c4,c5,c6,ref   VBAT(1.1V, 20.4ms)->NTC(VCC) 0ms gap (matches v7 switch)
 *   VST:min,max,sum64           64 steady VBAT samples (phase-precessing across PWM)
 *   NST:min,max,sum64           64 steady NTC samples (phase-precessing across PWM)
 *   A1:vmin,vmax,vsum16,nmin,nmax,nsum16   16x alternating VBAT<->NTC, n=1 (0 dummy)
 *   A2:vmin,vmax,vsum16,nmin,nmax,nsum16   16x alternating VBAT<->NTC, n=2 (v7: 1 dummy)
 *   A5:vmin,vmax,vsum16,nmin,nmax,nsum16   16x alternating VBAT<->NTC, n=5 (4 dummies)
 */

#define F_CPU 4800000UL

#include <avr/io.h>
#include <avr/pgmspace.h>
#include <util/delay_basic.h>
#include <stdint.h>

#define TX_PIN          PB0
#define PWM_PIN         PB1
#define OPAMP_EN_PIN    PB3

/* Exact same ADMUX values as production v7 (ADLAR=1) */
#define MUX_VBAT        (_BV(REFS0) | _BV(ADLAR) | 1U) /* 1.1V internal ref, ADC1 (PB2) */
#define MUX_NTC         (_BV(ADLAR) | 2U)              /* VCC ratiometric ref, ADC2 (PB4) */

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
 * Exact cycle-counted 38400 bps 8N1 software UART TX on PB0 @ 4.8 MHz:
 *   4,800,000 / 38,400 = 125.000 cycles/bit exact.
 *   Both 0-bit and 1-bit edges occur at cycle 4; loop period is exactly 125 cycles.
 */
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

static __attribute__((noinline)) void uart_puts_P(const char *s) {
    uint8_t c;
    while ((c = pgm_read_byte(s++)) != 0U) {
        uart_tx(c);
    }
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

static __attribute__((noinline)) void uart_crlf(void) {
    uart_tx('\r');
    uart_tx('\n');
}

static __attribute__((noinline)) void wait_ovf(uint8_t left) {
    do {
        while (!(TIFR0 & _BV(TOV0))) {
        }
        TIFR0 = _BV(TOV0);
    } while (--left);
}

/* Single ADC conversion returning full 10-bit code (0..1023) with ADLAR=1 */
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

static __attribute__((noinline)) void test_switch(const char *tag_p, uint8_t pre_mux, uint8_t dst_mux, uint8_t gap_ovf) {
    uint16_t buf[6];
    adc_read_n(pre_mux, 8U);
    if (gap_ovf) {
        wait_ovf(gap_ovf);
    }
    ADMUX = dst_mux;
    for (uint8_t i = 0U; i < 6U; i++) {
        buf[i] = adc_conv10();
    }
    wait_ovf(6U); /* ~5.1 ms full settle on dst_mux */
    adc_conv10();
    uint16_t ref = adc_conv10();

    uart_puts_P(tag_p);
    for (uint8_t i = 0U; i < 6U; i++) {
        uart_tx_csv(buf[i]);
    }
    uart_tx_u16(ref);
    uart_crlf();
}

static __attribute__((noinline)) void test_steady(const char *tag_p, uint8_t mux) {
    adc_read_n(mux, 4U);
    wait_ovf(6U);
    uint16_t lo = 1023U;
    uint16_t hi = 0U;
    uint16_t sum = 0U;
    for (uint8_t i = 0U; i < 64U; i++) {
        _delay_loop_1(160U); /* ~100 us: precesses across all 850 us PWM phases */
        uint16_t v = adc_conv10();
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        sum += v;
    }
    uart_puts_P(tag_p);
    uart_tx_csv(lo);
    uart_tx_csv(hi);
    uart_tx_u16(sum);
    uart_crlf();
}

static __attribute__((noinline)) void test_alt(uint8_t n_conv) {
    uint16_t vlo = 1023U, vhi = 0U, vsum = 0U;
    uint16_t nlo = 1023U, nhi = 0U, nsum = 0U;
    /* Pre-condition on NTC so even pair 0 sees a real NTC->VBAT switch */
    adc_read_n(MUX_NTC, 4U);
    for (uint8_t i = 0U; i < 16U; i++) {
        uint16_t v = adc_read_n(MUX_VBAT, n_conv);
        if (v < vlo) vlo = v;
        if (v > vhi) vhi = v;
        vsum += v;
        uint16_t n = adc_read_n(MUX_NTC, n_conv);
        if (n < nlo) nlo = n;
        if (n > nhi) nhi = n;
        nsum += n;
    }
    uart_tx('A');
    uart_tx((uint8_t)('0' + n_conv));
    uart_tx(':');
    uart_tx_csv(vlo);
    uart_tx_csv(vhi);
    uart_tx_csv(vsum);
    uart_tx_csv(nlo);
    uart_tx_csv(nhi);
    uart_tx_u16(nsum);
    uart_crlf();
}

static const char s_hdr[]  PROGMEM = "===K";
static const char s_mid[]  PROGMEM = ",M";
static const char s_end[]  PROGMEM = "===\r\n";
static const char s_vs0[]  PROGMEM = "VS0:";
static const char s_vs20[] PROGMEM = "VS20:";
static const char s_ns0[]  PROGMEM = "NS0:";
static const char s_vst[]  PROGMEM = "VST:";
static const char s_nst[]  PROGMEM = "NST:";

__attribute__((OS_main, externally_visible, used)) int main(void) {
    /* Idle TX HIGH first before enabling output to avoid spurious start bit */
    PORTB = _BV(TX_PIN);
    DDRB = _BV(OPAMP_EN_PIN) | _BV(PWM_PIN) | _BV(TX_PIN);
    TCCR0A = _BV(WGM00);
    TCCR0B = _BV(CS01); /* /8 -> 1176.5 Hz Phase-Correct PWM */

    DIDR0 = _BV(ADC1D) | _BV(ADC2D);
    ADCSRA = _BV(ADEN) | _BV(ADPS2) | _BV(ADPS0); /* /32 = 150 kHz */

    wait_ovf(120U); /* ~102 ms power & UART idle settle */
    adc_read_n(MUX_VBAT, 2U); /* Discard initial 25-cycle ADC cold-start conversion */

    for (;;) {
        for (uint8_t k = 0U; k < 2U; k++) {
            ADCSRA = k ? (_BV(ADEN) | _BV(ADPS2) | _BV(ADPS1))   /* /64 = 75 kHz */
                       : (_BV(ADEN) | _BV(ADPS2) | _BV(ADPS0));  /* /32 = 150 kHz */

            for (uint8_t m = 0U; m < 3U; m++) {
                if (m == 0U) {
                    /* M0: Quiet baseline (Op-Amp OFF, PWM OFF) */
                    TCCR0A = _BV(WGM00);
                    PORTB = _BV(TX_PIN);
                } else {
                    /* M1: 50% PWM @ 1176.5 Hz + Op-Amp ON; M2: 100% PWM + Op-Amp ON */
                    OCR0B = (m == 1U) ? 128U : 255U;
                    TCCR0A = _BV(COM0B1) | _BV(WGM00);
                    PORTB = _BV(OPAMP_EN_PIN) | _BV(TX_PIN);
                }
                wait_ovf(40U); /* ~34 ms settle after mode/prescaler change */

                uart_puts_P(s_hdr);
                uart_tx_u16(k ? 64U : 32U);
                uart_puts_P(s_mid);
                uart_tx((uint8_t)('0' + m));
                uart_puts_P(s_end);

                test_switch(s_vs0,  MUX_NTC,  MUX_VBAT, 0U);
                test_switch(s_vs20, MUX_NTC,  MUX_VBAT, 24U);
                test_switch(s_ns0,  MUX_VBAT, MUX_NTC,  0U);
                test_steady(s_vst,  MUX_VBAT);
                test_steady(s_nst,  MUX_NTC);
                test_alt(1U);
                test_alt(2U);
                test_alt(5U);

                wait_ovf(200U); /* ~170 ms breathing gap between blocks */
            }
        }
    }
}
