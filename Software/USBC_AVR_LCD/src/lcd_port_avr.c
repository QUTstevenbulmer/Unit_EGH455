/*
 * lcd_port_avr.c - LCD control pins on the AVR64DU32 board
 *   LCD_DC PD4, LCD_RST PD3, LCD_BL PF0 (plain on/off for now; TCA0 PWM later)
 */
#include <avr/io.h>
#include "mcc_generated_files/timer/delay.h"
#include "lcd_port.h"

void lcd_port_init(void)
{
    PORTD.OUTSET = PIN4_bm | PIN3_bm;     /* DC = data, RST released */
    PORTD.DIRSET = PIN4_bm | PIN3_bm;
    PORTF.OUTCLR = PIN0_bm;               /* backlight off until the panel is set up */
    PORTF.DIRSET = PIN0_bm;
}

void lcd_pin_dc(uint8_t data)   { if (data)  PORTD.OUTSET = PIN4_bm; else PORTD.OUTCLR = PIN4_bm; }
void lcd_pin_rst(uint8_t level) { if (level) PORTD.OUTSET = PIN3_bm; else PORTD.OUTCLR = PIN3_bm; }
void lcd_pin_bl(uint8_t on)     { if (on)    PORTF.OUTSET = PIN0_bm; else PORTF.OUTCLR = PIN0_bm; }

void lcd_delay_ms(uint16_t ms)  { while (ms--) DELAY_milliseconds(1); }
