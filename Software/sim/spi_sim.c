/*
 * spi_sim.c - SPI bus for the PC simulator with a behavioural W25Q128 model.
 *
 * The model is strict, so driver bugs show up as wrong data:
 *   - commands other than READ STATUS are ignored while BUSY
 *   - program/erase are ignored unless WRITE ENABLE latched first
 *   - page program wraps at the 256-byte page boundary (like the real chip)
 *   - programming can only clear bits (NOR), erase sets 0xFF
 *   - BUSY stays set for a few status reads after program/erase
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "spi.h"

#define SIZE (16UL * 1024 * 1024)

uint8_t       *simFlash;
unsigned long  simFlashPrograms, simFlashErases, simFlashIgnored;

static int      sel = -1;          /* selected device */
static uint8_t  cmd;
static uint32_t nbytes, addr;
static bool     wel;
static int      busy;              /* status reads left before ready */
static uint8_t  page[256];
static bool     pageTouched[256];

void spi_init(void)
{
    if (!simFlash) { simFlash = malloc(SIZE); memset(simFlash, 0xFF, SIZE); }
}

static void finish(void)           /* CS rising edge: commit program/erase */
{
    if (sel != 0) return;
    if (cmd == 0x02 && nbytes > 4 && wel) {
        uint32_t base = addr & ~0xFFUL;
        for (int i = 0; i < 256; i++) if (pageTouched[i]) simFlash[base + i] &= page[i];
        wel = false; busy = 3; simFlashPrograms++;
    } else if ((cmd == 0x20 || cmd == 0xD8) && nbytes == 4 && wel) {
        uint32_t size = cmd == 0x20 ? 4096 : 65536;
        memset(simFlash + (addr & ~(size - 1)), 0xFF, size);
        wel = false; busy = 20; simFlashErases++;
    } else if (cmd == 0x06 && nbytes == 1) {
        wel = true;
    }
}

void spi_select(uint8_t dev)
{
    if (sel >= 0) finish();
    sel = dev; nbytes = 0; cmd = 0;
}

void spi_deselect(void)
{
    if (sel >= 0) finish();
    sel = -1;
}

uint8_t spi_xfer(uint8_t b)
{
    if (sel != 0) return 0xFF;                       /* LCD: write only */
    uint32_t i = nbytes++;
    if (i == 0) {
        cmd = b;
        if (busy && cmd != 0x05) { simFlashIgnored++; cmd = 0xEE; }   /* ignored while busy */
        if (cmd == 0x02) memset(pageTouched, 0, sizeof pageTouched);
        return 0xFF;
    }
    switch (cmd) {
    case 0x9F: { static const uint8_t id[3] = { 0xEF, 0x40, 0x18 }; return i <= 3 ? id[i - 1] : 0xFF; }
    case 0x05: { uint8_t s = (uint8_t)((busy ? 1 : 0) | (wel ? 2 : 0)); if (busy) busy--; return s; }
    case 0x03:
    case 0x02:
    case 0x20:
    case 0xD8:
        if (i <= 3) { addr = (addr << 8) | b; if (i == 3) addr &= 0xFFFFFF; return 0xFF; }
        if (cmd == 0x03) return simFlash[(addr + (i - 4)) % SIZE];
        if (cmd == 0x02) {                           /* wraps inside the page */
            uint8_t off = (uint8_t)((addr + (i - 4)) & 0xFF);
            if (!pageTouched[off]) { page[off] = 0xFF; pageTouched[off] = true; }
            page[off] &= b;
        }
        return 0xFF;
    default:
        return 0xFF;
    }
}

void spi_write(const uint8_t *d, uint16_t n) { while (n--) spi_xfer(*d++); }
void spi_read(uint8_t *d, uint16_t n) { while (n--) *d++ = spi_xfer(0xFF); }
void spi_delay_us(uint16_t us) { (void)us; }
