/*
 * spi_avr.c - SPI0 host on the AVR64DU32, register level.
 *
 * Speed: CLK_PER/2 (12 MHz at 24 MHz). The W25Q128 reads with command 0x03
 * up to 50 MHz and the ST7789 takes writes to about 60 MHz, so both are fine.
 */
#include <avr/io.h>
#include "mcc_generated_files/timer/delay.h"
#include "spi.h"

#define MEM_CS_PORT  PORTF
#define MEM_CS_bm    PIN4_bm
#define LCD_CS_PORT  PORTD
#define LCD_CS_bm    PIN5_bm

void spi_init(void)
{
    /* chip selects high (deselected) before they become outputs */
    MEM_CS_PORT.OUTSET = MEM_CS_bm;
    MEM_CS_PORT.DIRSET = MEM_CS_bm;
    LCD_CS_PORT.OUTSET = LCD_CS_bm;
    LCD_CS_PORT.DIRSET = LCD_CS_bm;

    /* SPI0 on its default pins PA4..PA7, whatever MCC or a donor project set */
    PORTMUX.SPIROUTEA = (uint8_t)((PORTMUX.SPIROUTEA & ~PORTMUX_SPI0_gm) | PORTMUX_SPI0_DEFAULT_gc);

    PORTA.DIRSET = PIN4_bm | PIN6_bm;     /* MOSI, SCK out */
    PORTA.DIRCLR = PIN5_bm;               /* MISO in       */
    /* MISO: input buffer ON (MCC may disable unused inputs) + pull-up, so a
       silent chip reads 0xFF rather than 0x00 */
    PORTA.PIN5CTRL = PORT_PULLUPEN_bm | PORT_ISC_INTDISABLE_gc;

    SPI0.CTRLB = SPI_SSD_bm | SPI_MODE_0_gc;                       /* PA7 not used as SS */
    SPI0.CTRLA = SPI_MASTER_bm | SPI_CLK2X_bm | SPI_PRESC_DIV4_gc | SPI_ENABLE_bm;  /* /2 */
}

void spi_select(uint8_t dev)
{
    if (dev == SPI_DEV_FLASH) { LCD_CS_PORT.OUTSET = LCD_CS_bm; MEM_CS_PORT.OUTCLR = MEM_CS_bm; }
    else                      { MEM_CS_PORT.OUTSET = MEM_CS_bm; LCD_CS_PORT.OUTCLR = LCD_CS_bm; }
}

void spi_deselect(void)
{
    MEM_CS_PORT.OUTSET = MEM_CS_bm;
    LCD_CS_PORT.OUTSET = LCD_CS_bm;
}

uint8_t spi_xfer(uint8_t b)
{
    SPI0.DATA = b;
    while (!(SPI0.INTFLAGS & SPI_IF_bm)) { }
    return SPI0.DATA;                     /* reading DATA also clears IF */
}

void spi_write(const uint8_t *d, uint16_t n)
{
    while (n--) {
        SPI0.DATA = *d++;
        while (!(SPI0.INTFLAGS & SPI_IF_bm)) { }
        (void)SPI0.DATA;
    }
}

void spi_fill16(uint16_t v, uint16_t count)
{
    uint8_t hi = (uint8_t)(v >> 8), lo = (uint8_t)v;
    while (count--) {
        SPI0.DATA = hi;
        while (!(SPI0.INTFLAGS & SPI_IF_bm)) { }
        (void)SPI0.DATA;
        SPI0.DATA = lo;
        while (!(SPI0.INTFLAGS & SPI_IF_bm)) { }
        (void)SPI0.DATA;
    }
}

void spi_read(uint8_t *d, uint16_t n)
{
    while (n--) *d++ = spi_xfer(0xFF);
}

void spi_delay_us(uint16_t us)
{
    DELAY_microseconds(us);
}
