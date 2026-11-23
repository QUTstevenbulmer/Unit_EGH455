/*
 * display_stub.c - placeholder display HAL until the ST7789 driver exists.
 *
 * Accepts every drawing call and draws nothing, so the whole protocol can
 * be tested over USB now. GET_INFO does not report FEAT_DISPLAY while this
 * file is in use. Replace with lcd_st7789.c when the screen connector arrives.
 */
#include "hal.h"

static uint16_t W = 240, H = 280;
static const uint8_t FW[3] = { 6, 8, 16 }, FH[3] = { 8, 16, 32 };

uint16_t hal_lcd_width(void)  { return W; }
uint16_t hal_lcd_height(void) { return H; }
void hal_lcd_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
void hal_lcd_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) { (void)x; (void)y; (void)w; (void)h; }
void hal_lcd_stream(const uint8_t *px, uint16_t n) { (void)px; (void)n; }
void hal_lcd_backlight(uint8_t p) { (void)p; }
void hal_lcd_rotation(uint8_t r) { if (r & 1) { W = 280; H = 240; } else { W = 240; H = 280; } }
void hal_lcd_sleep(bool on) { (void)on; }
uint8_t hal_font_w(uint8_t f) { return FW[f]; }
uint8_t hal_font_h(uint8_t f) { return FH[f]; }
uint16_t hal_lcd_text(uint16_t x, uint16_t y, uint8_t f, uint16_t fg, uint16_t bg, bool tr,
                      const uint8_t *s, uint16_t n)
{ (void)x; (void)y; (void)fg; (void)bg; (void)tr; (void)s; return (uint16_t)(n * FW[f]); }
void hal_console_write(const uint8_t *s, uint16_t n) { (void)s; (void)n; }
void hal_console_reset(void) { }
