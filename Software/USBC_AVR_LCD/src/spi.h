/*
 * spi.h - SPI0 bus shared by the W25Q128 flash and the ST7789 LCD.
 *
 * Pins: PA4 MOSI, PA5 MISO, PA6 SCK (SPI0 default mux). PA7 (SS) is not
 * connected, so SSD is set. Chip selects: MEM_CS PF4, LCD_CS PD5.
 *
 * AVR: spi_avr.c.  PC simulator: sim/spi_sim.c (models a W25Q128).
 */
#ifndef SPI_H
#define SPI_H

#include <stdint.h>

#define SPI_DEV_FLASH 0
#define SPI_DEV_LCD   1

void    spi_init(void);
void    spi_select(uint8_t dev);          /* CS low for one device (others high) */
void    spi_deselect(void);               /* all CS high */
uint8_t spi_xfer(uint8_t b);
void    spi_write(const uint8_t *d, uint16_t n);
void    spi_read(uint8_t *d, uint16_t n); /* clocks out 0xFF */
void    spi_fill16(uint16_t v, uint16_t count);  /* v sent big-endian count times */
void    spi_delay_us(uint16_t us);

#endif
