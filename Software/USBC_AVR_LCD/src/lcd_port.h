/*
 * lcd_port.h - LCD control pins and delays used by lcd_st7789.c
 *
 * AVR: lcd_port_avr.c (DC PD4, RST PD3, BL PF0 = TCA0 WO0 PWM).  Simulator: sim/spi_sim.c.
 */
#ifndef LCD_PORT_H
#define LCD_PORT_H

#include <stdint.h>

void lcd_port_init(void);          /* DC, RST, BL as outputs */
void lcd_pin_dc(uint8_t data);     /* 0 = command, 1 = data */
void lcd_pin_rst(uint8_t level);
void lcd_backlight(uint8_t percent);   /* 0..100, PWM */
void lcd_delay_ms(uint16_t ms);

#endif
