/*
 * hal.h - hardware interface used by commands.c
 *
 * Implemented by board_avr.c (+ display_stub.c for now) on the AVR64DU32,
 * and by sim_device.c on the PC simulator.
 */
#ifndef HAL_H
#define HAL_H

#include <stdint.h>
#include <stdbool.h>

/* Feature bits reported by GET_INFO */
#define FEAT_DISPLAY     0x0001
#define FEAT_FLASH       0x0002
#define FEAT_TOUCH       0x0004
#define FEAT_I2C         0x0008
#define FEAT_BL_PWM      0x0010

#define FW_MAJOR 0
#define FW_MINOR 4
#define FW_PATCH 1
#define HW_REV   1

/* ---- board ---- */
uint16_t hal_features(void);
void     hal_uid(uint8_t uid[16]);
void     hal_led(uint8_t led, uint8_t state);     /* state: 0 off, 1 on, 2 toggle */
void     hal_request_reset(void);                 /* reset once the reply has gone */

/* ---- display primitives (all coordinates already range-checked) ---- */
uint16_t hal_lcd_width(void);                     /* after rotation */
uint16_t hal_lcd_height(void);
void     hal_lcd_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void     hal_lcd_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
void     hal_lcd_stream(const uint8_t *px, uint16_t nbytes);  /* big-endian RGB565 into window */
void     hal_lcd_backlight(uint8_t percent);
void     hal_lcd_rotation(uint8_t rot);
void     hal_lcd_sleep(bool on);
/* text: draws ASCII at x,y; returns width drawn in pixels */
uint16_t hal_lcd_text(uint16_t x, uint16_t y, uint8_t font, uint16_t fg, uint16_t bg,
                      bool transparent, const uint8_t *s, uint16_t n);
uint8_t  hal_font_w(uint8_t font);
uint8_t  hal_font_h(uint8_t font);
void     hal_console_write(const uint8_t *s, uint16_t n);
void     hal_console_reset(void);

/* ---- external flash (W25Q128) ---- */
uint32_t hal_flash_id(void);                      /* JEDEC ID as read (0 / FFFFFF = absent) */
uint8_t  hal_flash_erase64k(uint32_t addr);       /* ST_OK or ST_FLASH_ERROR */
uint8_t  hal_flash_program(uint32_t addr, const uint8_t *d, uint16_t n);  /* any alignment */
uint8_t  hal_flash_read(uint32_t addr, uint8_t *d, uint16_t n);

/* ---- I2C (7-bit addresses) ---- */
/* write wn bytes, then (if rn) repeated start and read rn bytes. Returns ST_* */
uint8_t  hal_i2c_xfer(uint8_t addr, const uint8_t *w, uint16_t wn, uint8_t *r, uint16_t rn);
uint8_t  hal_i2c_probe(uint8_t addr);             /* ST_OK if acked */
uint8_t  hal_i2c_speed(uint16_t khz);

/* ---- touch ---- */
bool     hal_touch_present(void);
void     hal_touch_mode(uint8_t mode, uint8_t move_ms);

/* Touch driver calls this (commands.c) with raw touches; type 0 down, 1 move, 2 up */
void     touch_report(uint8_t type, uint16_t x, uint16_t y);
void     touch_gesture(uint8_t code);

#endif
