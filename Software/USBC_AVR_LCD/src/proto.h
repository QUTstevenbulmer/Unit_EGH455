/*
 * proto.h - EGH455 display protocol v1 (framing + dispatch)
 *
 * Frame (before COBS):  cmd:1 seq:1 flags:1 len:2 payload:len crc16:2
 * On the wire:          COBS(frame) 0x00
 *
 * Portable C99: no AVR headers here, so the same code builds for the
 * AVR64DU32 and for the PC simulator used to test it.
 */
#ifndef PROTO_H
#define PROTO_H

#include <stdint.h>
#include <stdbool.h>

#define PROTO_VERSION        1
#define PROTO_MAX_PAYLOAD    512
#define PROTO_HDR_LEN        5
#define PROTO_CRC_LEN        2
#define PROTO_MAX_FRAME      (PROTO_HDR_LEN + PROTO_MAX_PAYLOAD + PROTO_CRC_LEN)  /* 519 */
#define PROTO_MAX_ENCODED    (PROTO_MAX_FRAME + PROTO_MAX_FRAME / 254 + 2)        /* 523 */

/* flags */
#define FLAG_RESP            0x01
#define FLAG_EVENT           0x02
#define FLAG_NOREPLY         0x04

/* status codes */
enum {
    ST_OK = 0,
    ST_BAD_CRC,
    ST_UNKNOWN_CMD,
    ST_BAD_LEN,
    ST_BAD_PARAM,
    ST_BUSY,
    ST_I2C_NACK,
    ST_I2C_ERROR,
    ST_FLASH_ERROR,
    ST_NOT_SUPPORTED,
    ST_BAD_STATE,
    ST_FRAME_ERROR,
};

/* commands */
enum {
    /* system */
    CMD_PING            = 0x01,
    CMD_GET_INFO        = 0x02,
    CMD_GET_STATUS      = 0x03,
    CMD_SET_LED         = 0x04,
    CMD_RESET           = 0x05,
    CMD_BOOTLOADER      = 0x06,
    /* display */
    CMD_CLEAR           = 0x10,
    CMD_FILL_RECT       = 0x11,
    CMD_PIXELS          = 0x12,
    CMD_LINE            = 0x13,
    CMD_RECT            = 0x14,
    CMD_CIRCLE          = 0x15,
    CMD_BLIT_BEGIN      = 0x16,
    CMD_BLIT_DATA       = 0x17,
    CMD_BLIT_END        = 0x18,
    CMD_BACKLIGHT       = 0x19,
    CMD_ROTATION        = 0x1A,
    CMD_SLEEP           = 0x1B,
    /* text / info / console / buttons */
    CMD_TEXT            = 0x20,
    CMD_INFO_PAGE       = 0x21,
    CMD_INFO_LINE       = 0x22,
    CMD_CONSOLE_WRITE   = 0x23,
    CMD_BUTTON_DEFINE   = 0x24,
    CMD_BUTTON_CLEAR    = 0x25,
    CMD_TOUCH_CONFIG    = 0x26,
    /* flash slots */
    CMD_SLOT_INFO       = 0x30,
    CMD_SLOT_ERASE      = 0x31,
    CMD_SLOT_WRITE_BEGIN= 0x32,
    CMD_SLOT_WRITE_DATA = 0x33,
    CMD_SLOT_WRITE_END  = 0x34,
    CMD_SLOT_READ       = 0x35,
    CMD_SLOT_SHOW       = 0x36,
    /* I2C */
    CMD_I2C_SCAN        = 0x40,
    CMD_I2C_WRITE       = 0x41,
    CMD_I2C_READ        = 0x42,
    CMD_I2C_WRITE_READ  = 0x43,
    CMD_I2C_CONFIG      = 0x44,
    /* events (device -> host) */
    EVT_TOUCH           = 0x71,
    EVT_BUTTON          = 0x72,
    EVT_GESTURE         = 0x73,
    EVT_ERROR           = 0x7F,
};

/* Reply under construction: handlers append data after the status byte. */
typedef struct {
    uint8_t  *data;     /* where reply data goes (after status) */
    uint16_t  len;      /* bytes written so far */
    uint16_t  max;      /* PROTO_MAX_PAYLOAD - 1 */
} reply_t;

/* Command handler: p/n = request payload. Returns a status code. */
typedef uint8_t (*cmd_handler_t)(const uint8_t *p, uint16_t n, reply_t *r);

void     proto_init(void);
void     proto_rx_byte(uint8_t b);                  /* feed every received byte */
void     proto_rx_bytes(const uint8_t *d, uint16_t n); /* same, a block at a time (faster) */
void     proto_send_event(uint8_t cmd, const uint8_t *p, uint16_t n);

/* Counters for GET_STATUS */
uint32_t proto_frames_ok(void);
uint32_t proto_frames_bad(void);
uint8_t  proto_last_error(void);

/* Helpers shared with commands.c */
uint16_t proto_crc16(const uint8_t *d, uint16_t n);
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

/* Implemented in commands.c */
cmd_handler_t commands_lookup(uint8_t cmd);
void          commands_init(void);
void          commands_show_splash(void);           /* call once at boot */

/* Implemented by the platform (AVR: board_avr.c, PC: sim_device.c) */
void port_write(const uint8_t *d, uint16_t n);       /* blocking write to USB */

#endif
