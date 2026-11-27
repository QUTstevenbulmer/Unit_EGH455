#ifndef LCD_ST7789_H
#define LCD_ST7789_H

void lcd_init(void);                    /* reset + init sequence, screen cleared, backlight off */
void lcd_set_idle(void (*fn)(void));    /* called during long fills (USB service) */

#endif
