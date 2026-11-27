/*
 * lcd_st7789.c - ST7789V2 driver for the Waveshare 1.69" 240x280 LCD.
 * Implements the display part of hal.h (replaces display_stub.c).
 *
 * The controller has 240x320 of memory; the visible 280 rows start 20 rows
 * in, so every window is shifted by 20 (in y for portrait, x for landscape).
 * Long fills call the idle hook every 2048 pixels so USB keeps running.
 */
#include <stddef.h>
#include "hal.h"
#include "spi.h"
#include "lcd_port.h"
#include "lcd_st7789.h"
#include "fonts.h"

#define OFFSET 20

static uint16_t W = 240, H = 280, xoff = 0, yoff = OFFSET;
static bool     freshWindow;
static void   (*idleFn)(void);

void lcd_set_idle(void (*fn)(void)) { idleFn = fn; }

/* ------------------------------------------------------------------ */
static void cmd(uint8_t c, const uint8_t *d, uint8_t n)
{
    spi_select(SPI_DEV_LCD);
    lcd_pin_dc(0);
    spi_xfer(c);
    lcd_pin_dc(1);
    if (n) spi_write(d, n);
    spi_deselect();
}

static void cmd1(uint8_t c, uint8_t d) { cmd(c, &d, 1); }

/* Waveshare 1.69" ST7789V2 power-up sequence */
static const uint8_t INIT_B2[] = { 0x0B, 0x0B, 0x00, 0x33, 0x35 };
static const uint8_t INIT_D0[] = { 0xA4, 0xA1 };
static const uint8_t INIT_E0[] = { 0xF0, 0x06, 0x0B, 0x0A, 0x09, 0x26, 0x29, 0x33, 0x41, 0x18, 0x16, 0x15, 0x29, 0x2D };
static const uint8_t INIT_E1[] = { 0xF0, 0x04, 0x08, 0x08, 0x07, 0x03, 0x28, 0x32, 0x40, 0x3B, 0x19, 0x18, 0x2A, 0x2E };
static const uint8_t INIT_E4[] = { 0x25, 0x00, 0x00 };

void lcd_init(void)
{
    lcd_port_init();
    lcd_pin_rst(1); lcd_delay_ms(5);
    lcd_pin_rst(0); lcd_delay_ms(10);
    lcd_pin_rst(1); lcd_delay_ms(120);

    cmd1(0x36, 0x00);                     /* MADCTL: portrait, RGB */
    cmd1(0x3A, 0x05);                     /* 16-bit RGB565 */
    cmd(0xB2, INIT_B2, sizeof INIT_B2);   /* porch */
    cmd1(0xB7, 0x11);                     /* gate control */
    cmd1(0xBB, 0x35);                     /* VCOM */
    cmd1(0xC0, 0x2C);
    cmd1(0xC2, 0x01);
    cmd1(0xC3, 0x0D);
    cmd1(0xC4, 0x20);
    cmd1(0xC6, 0x13);                     /* frame rate */
    cmd(0xD0, INIT_D0, sizeof INIT_D0);   /* power */
    cmd1(0xD6, 0xA1);
    cmd(0xE0, INIT_E0, sizeof INIT_E0);   /* gamma + */
    cmd(0xE1, INIT_E1, sizeof INIT_E1);   /* gamma - */
    cmd(0xE4, INIT_E4, sizeof INIT_E4);
    cmd(0x21, NULL, 0);                   /* inversion on (IPS panel) */
    cmd(0x11, NULL, 0);                   /* sleep out */
    lcd_delay_ms(120);
    hal_lcd_fill(0, 0, W, H, 0x0000);     /* clear before showing anything */
    cmd(0x29, NULL, 0);                   /* display on */
}

/* ------------------------------------------------------------------ */
uint16_t hal_lcd_width(void)  { return W; }
uint16_t hal_lcd_height(void) { return H; }

void hal_lcd_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    uint16_t x0 = (uint16_t)(x + xoff), x1 = (uint16_t)(x0 + w - 1);
    uint16_t y0 = (uint16_t)(y + yoff), y1 = (uint16_t)(y0 + h - 1);
    uint8_t ca[4] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    uint8_t ra[4] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    cmd(0x2A, ca, 4);
    cmd(0x2B, ra, 4);
    freshWindow = true;
}

/* Start (0x2C) or continue (0x3C) a memory write; leaves CS low, DC = data */
static void ram_begin(void)
{
    spi_select(SPI_DEV_LCD);
    lcd_pin_dc(0);
    spi_xfer(freshWindow ? 0x2C : 0x3C);
    lcd_pin_dc(1);
    freshWindow = false;
}

void hal_lcd_stream(const uint8_t *px, uint16_t n)
{
    ram_begin();
    spi_write(px, n);
    spi_deselect();
}

void hal_lcd_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t c)
{
    uint32_t n = (uint32_t)w * h;
    hal_lcd_window(x, y, w, h);
    while (n) {
        uint16_t k = n > 2048 ? 2048 : (uint16_t)n;
        ram_begin();
        spi_fill16(c, k);
        spi_deselect();
        n -= k;
        if (n && idleFn) idleFn();
    }
}

void hal_lcd_backlight(uint8_t percent) { lcd_pin_bl(percent > 0); }

void hal_lcd_rotation(uint8_t rot)
{
    static const uint8_t MADCTL[4] = { 0x00, 0x60, 0xC0, 0xA0 };
    rot &= 3;
    cmd1(0x36, MADCTL[rot]);
    if (rot & 1) { W = 280; H = 240; xoff = OFFSET; yoff = 0; }
    else         { W = 240; H = 280; xoff = 0; yoff = OFFSET; }
}

void hal_lcd_sleep(bool on)
{
    if (on) { cmd(0x28, NULL, 0); cmd(0x10, NULL, 0); }
    else    { cmd(0x11, NULL, 0); lcd_delay_ms(120); cmd(0x29, NULL, 0); }
}

/* ------------------------------------------------------------------ */
/* text                                                                */
/* ------------------------------------------------------------------ */
static const uint8_t FW_[3] = { 6, 8, 16 }, FH_[3] = { 8, 16, 32 };
uint8_t hal_font_w(uint8_t f) { return FW_[f]; }
uint8_t hal_font_h(uint8_t f) { return FH_[f]; }

/* row r (0..cell height-1) of glyph c as an 8-bit mask, MSB = left */
static uint8_t glyph_row(uint8_t font, uint8_t c, uint8_t r)
{
    if (c < 0x20 || c > 0x7E) c = '?';
    uint16_t g = (uint16_t)(c - 0x20);
    if (font == 0) return FONT_BYTE(font_6x8, g * 8 + r);
    if (font == 1) return FONT_BYTE(font_8x16, g * 16 + r);
    return FONT_BYTE(font_8x16, g * 16 + r / 2);          /* font 2: doubled */
}

static uint8_t glyph_on(uint8_t font, uint8_t bits, uint8_t col)
{
    return font == 2 ? (bits & (0x80 >> (col / 2))) : (bits & (0x80 >> col));
}

uint16_t hal_lcd_text(uint16_t x, uint16_t y, uint8_t font, uint16_t fg, uint16_t bg,
                      bool transparent, const uint8_t *s, uint16_t n)
{
    uint8_t cw = FW_[font], ch = FH_[font];
    uint16_t cx = x;
    uint8_t row[32];
    for (uint16_t i = 0; i < n && cx + cw <= W && y + ch <= H; i++, cx = (uint16_t)(cx + cw)) {
        if (!transparent) {                               /* whole cell in one window */
            hal_lcd_window(cx, y, cw, ch);
            ram_begin();
            for (uint8_t r = 0; r < ch; r++) {
                uint8_t bits = glyph_row(font, s[i], r);
                for (uint8_t c = 0; c < cw; c++) {
                    uint16_t col = glyph_on(font, bits, c) ? fg : bg;
                    row[2 * c] = (uint8_t)(col >> 8);
                    row[2 * c + 1] = (uint8_t)col;
                }
                spi_write(row, (uint16_t)(cw * 2));
            }
            spi_deselect();
        } else {                                          /* only set pixels, as runs */
            for (uint8_t r = 0; r < ch; r++) {
                uint8_t bits = glyph_row(font, s[i], r);
                for (uint8_t c = 0; c < cw; ) {
                    if (!glyph_on(font, bits, c)) { c++; continue; }
                    uint8_t c0 = c;
                    while (c < cw && glyph_on(font, bits, c)) c++;
                    hal_lcd_fill((uint16_t)(cx + c0), (uint16_t)(y + r), (uint16_t)(c - c0), 1, fg);
                }
            }
        }
    }
    return (uint16_t)(cx - x);
}

/* ------------------------------------------------------------------ */
/* console: font 0, green on black. At the bottom it wraps to the top  */
/* and clears the line ahead (no hardware scroll yet).                 */
/* ------------------------------------------------------------------ */
#define CON_FG 0x07E0
#define CON_BG 0x0000
static uint16_t conX, conY;
static bool     conActive;

void hal_console_reset(void) { conX = conY = 0; conActive = false; }

static void con_newline(void)
{
    conX = 0;
    conY = (uint16_t)(conY + 8);
    if (conY + 8 > H) conY = 0;
    hal_lcd_fill(0, conY, W, 8, CON_BG);                  /* clear the new line */
}

void hal_console_write(const uint8_t *s, uint16_t n)
{
    if (!conActive) { hal_lcd_fill(0, 0, W, H, CON_BG); conX = conY = 0; conActive = true; }
    for (uint16_t i = 0; i < n; i++) {
        if (s[i] == '\f') { hal_lcd_fill(0, 0, W, H, CON_BG); conX = conY = 0; continue; }
        if (s[i] == '\n') { con_newline(); continue; }
        if (conX + 6 > W) con_newline();
        hal_lcd_text(conX, conY, 0, CON_FG, CON_BG, false, &s[i], 1);
        conX = (uint16_t)(conX + 6);
    }
}
