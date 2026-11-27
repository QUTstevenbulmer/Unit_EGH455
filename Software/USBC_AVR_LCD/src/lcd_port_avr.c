/*
 * lcd_port_avr.c - LCD control pins on the AVR64DU32 board
 *   LCD_DC PD4, LCD_RST PD3
 *   LCD_BL PF0 = TCA0 WO0, ~20 kHz PWM (TCA0 is owned by this file:
 *   do not also add TCA0 in MCC)
 */
#include <avr/io.h>
#include "mcc_generated_files/system/system.h"
#include "mcc_generated_files/timer/delay.h"
#include "lcd_port.h"

#ifndef F_CPU
#define F_CPU 24000000UL
#endif
#define BL_PWM_HZ  20000UL
#define BL_TOP     ((uint16_t)(F_CPU / BL_PWM_HZ - 1))     /* 1199 at 24 MHz */

void lcd_port_init(void)
{
    PORTD.OUTSET = PIN4_bm | PIN3_bm;     /* DC = data, RST released */
    PORTD.DIRSET = PIN4_bm | PIN3_bm;
    PORTF.OUTCLR = PIN0_bm;
    PORTF.DIRSET = PIN0_bm;

    /* TCA0 single-slope PWM, WO0 routed to PF0 */
    TCA0.SINGLE.CTRLA = 0;
    PORTMUX.TCAROUTEA = (uint8_t)((PORTMUX.TCAROUTEA & ~PORTMUX_TCA0_gm) | PORTMUX_TCA0_PORTF_gc);
    TCA0.SINGLE.CTRLD = 0;                                  /* normal (not split) mode */
    TCA0.SINGLE.CTRLB = TCA_SINGLE_WGMODE_SINGLESLOPE_gc | TCA_SINGLE_CMP0EN_bm;
    TCA0.SINGLE.PER   = BL_TOP;
    TCA0.SINGLE.CMP0  = 0;                                  /* off until the panel is drawn */
    TCA0.SINGLE.CNT   = 0;
    TCA0.SINGLE.CTRLA = TCA_SINGLE_CLKSEL_DIV1_gc | TCA_SINGLE_ENABLE_bm;
}

void lcd_pin_dc(uint8_t data)   { if (data)  PORTD.OUTSET = PIN4_bm; else PORTD.OUTCLR = PIN4_bm; }
void lcd_pin_rst(uint8_t level) { if (level) PORTD.OUTSET = PIN3_bm; else PORTD.OUTCLR = PIN3_bm; }

/* Brightness looks linear to the eye: duty = (percent / 100)^2 */
void lcd_backlight(uint8_t percent)
{
    if (percent > 100) percent = 100;
    uint32_t top = (uint32_t)BL_TOP + 1;
    uint16_t cmp = (uint16_t)(top * percent * percent / 10000UL);   /* 100 % -> TOP+1 = always on */
    TCA0.SINGLE.CMP0BUF = cmp;                              /* applied at the next period: no glitch */
}

void lcd_delay_ms(uint16_t ms)  { while (ms--) DELAY_milliseconds(1); }
