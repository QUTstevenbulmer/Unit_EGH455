/*
 * commands.c - EGH455 display protocol v1 command handlers
 *
 * Every handler checks its payload length and ranges, then calls the HAL.
 * Protocol state (image streaming, slot upload, buttons, touch mode) lives
 * here so it is identical on the AVR and the PC simulator.
 */
#include "proto.h"
#include "hal.h"
#include "splash_logo.h"
#include <string.h>

#define NUM_BUTTONS      16
#define BUTTON_LABEL_MAX 15
#define NUM_FONTS        3

#define SLOT_COUNT       64
#define SLOT_SIZE        0x40000UL
#define SLOT_DATA_OFF    256UL
#define SLOT_DATA_MAX    (SLOT_SIZE - SLOT_DATA_OFF)
#define SLOT_HDR_LEN     32
static const uint8_t SLOT_MAGIC[4] = { 'E', 'G', 'H', 'S' };

/* ------------------------------------------------------------------ */
/* state                                                               */
/* ------------------------------------------------------------------ */
static struct {
    bool     active;
    uint32_t total, got;          /* bytes */
} blit;

static struct {
    bool     active;
    uint8_t  slot, format;
    uint16_t w, h;
    uint32_t length;
} upload;

static struct {
    bool     set;
    uint16_t bg, fg;
    uint8_t  font;
} info = { false, 0x0000, 0xFFFF, 1 };

typedef struct {
    bool     used;
    uint16_t x, y, w, h, fg, bg;
    uint8_t  font, flags, labelLen;
    uint8_t  label[BUTTON_LABEL_MAX];
} button_t;
static button_t buttons[NUM_BUTTONS];
static int8_t   pressedButton = -1;
static uint8_t  touchMode;
static bool     flashPresent;

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */
static bool on_screen(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    return w && h && (uint32_t)x + w <= hal_lcd_width() && (uint32_t)y + h <= hal_lcd_height();
}

/* Fill clipped to the screen; fully off-screen is a no-op */
static void fill_clip(uint16_t x, uint16_t y, uint32_t w, uint32_t h, uint16_t c)
{
    uint16_t W = hal_lcd_width(), H = hal_lcd_height();
    if (x >= W || y >= H || !w || !h) return;
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    hal_lcd_fill(x, y, (uint16_t)w, (uint16_t)h, c);
}

static void pixel(int32_t x, int32_t y, uint16_t c)
{
    if (x >= 0 && y >= 0) fill_clip((uint16_t)x, (uint16_t)y, 1, 1, c);
}

/* Replace each non-ASCII UTF-8 character with '?'. In place; returns length.
   keepCtl keeps \n and \f for the console. */
static uint16_t to_ascii(uint8_t *s, uint16_t n, bool keepCtl)
{
    uint16_t o = 0;
    for (uint16_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c >= 0x80 && c < 0xC0) continue;                 /* UTF-8 continuation byte */
        if (c >= 0xC0) c = '?';                              /* start of a multi-byte char */
        else if (c < 0x20 && !(keepCtl && (c == '\n' || c == '\f'))) c = '?';
        else if (c == 0x7F) c = '?';
        s[o++] = c;
    }
    return o;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *d, uint16_t n)
{
    while (n--) {
        crc ^= *d++;
        for (uint8_t b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320UL : crc >> 1;
    }
    return crc;
}

static void draw_text(uint16_t x, uint16_t y, uint8_t font, uint16_t fg, uint16_t bg,
                      bool transparent, const uint8_t *s, uint16_t n)
{
    if (n) hal_lcd_text(x, y, font, fg, bg, transparent, s, n);
}

/* ------------------------------------------------------------------ */
/* system                                                              */
/* ------------------------------------------------------------------ */
static uint8_t c_ping(const uint8_t *p, uint16_t n, reply_t *r)
{
    if (n > r->max) return ST_BAD_LEN;
    memcpy(r->data, p, n);
    r->len = n;
    return ST_OK;
}

static uint8_t c_get_info(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)p;
    if (n) return ST_BAD_LEN;
    uint8_t *d = r->data;
    uint32_t fid = hal_flash_id();
    d[0] = PROTO_VERSION;
    d[1] = FW_MAJOR; d[2] = FW_MINOR; d[3] = FW_PATCH;
    d[4] = HW_REV;
    wr16(&d[5], hal_lcd_width());
    wr16(&d[7], hal_lcd_height());
    wr16(&d[9], hal_features());
    wr16(&d[11], PROTO_MAX_PAYLOAD);
    d[13] = (uint8_t)(fid >> 16); d[14] = (uint8_t)(fid >> 8); d[15] = (uint8_t)fid;
    hal_uid(&d[16]);
    r->len = 32;
    return ST_OK;
}

static uint8_t c_get_status(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)p;
    if (n) return ST_BAD_LEN;
    wr32(&r->data[0], proto_frames_ok());
    wr32(&r->data[4], proto_frames_bad());
    r->data[8] = proto_last_error();
    r->len = 9;
    return ST_OK;
}

static uint8_t c_set_led(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 2) return ST_BAD_LEN;
    if (p[0] > 1 || p[1] > 2) return ST_BAD_PARAM;
    hal_led(p[0], p[1]);
    return ST_OK;
}

static uint8_t c_reset(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)p; (void)r;
    if (n) return ST_BAD_LEN;
    hal_request_reset();
    return ST_OK;
}

static uint8_t c_bootloader(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)p; (void)n; (void)r;
    return ST_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------ */
/* display                                                             */
/* ------------------------------------------------------------------ */
static uint8_t c_clear(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 2) return ST_BAD_LEN;
    hal_console_reset();
    hal_lcd_fill(0, 0, hal_lcd_width(), hal_lcd_height(), rd16(p));
    return ST_OK;
}

static uint8_t c_fill_rect(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 10) return ST_BAD_LEN;
    fill_clip(rd16(p), rd16(p + 2), rd16(p + 4), rd16(p + 6), rd16(p + 8));
    return ST_OK;
}

static uint8_t c_pixels(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n == 0 || n % 6) return ST_BAD_LEN;
    for (uint16_t i = 0; i < n; i += 6) fill_clip(rd16(p + i), rd16(p + i + 2), 1, 1, rd16(p + i + 4));
    return ST_OK;
}

static void line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    if (y0 == y1) { if (x1 < x0) { int32_t t = x0; x0 = x1; x1 = t; } fill_clip((uint16_t)x0, (uint16_t)y0, (uint32_t)(x1 - x0 + 1), 1, c); return; }
    if (x0 == x1) { if (y1 < y0) { int32_t t = y0; y0 = y1; y1 = t; } fill_clip((uint16_t)x0, (uint16_t)y0, 1, (uint32_t)(y1 - y0 + 1), c); return; }
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int32_t dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy;
    for (;;) {
        pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static uint8_t c_line(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 10) return ST_BAD_LEN;
    line(rd16(p), rd16(p + 2), rd16(p + 4), rd16(p + 6), rd16(p + 8));
    return ST_OK;
}

static uint8_t c_rect(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 11) return ST_BAD_LEN;
    uint16_t x = rd16(p), y = rd16(p + 2), w = rd16(p + 4), h = rd16(p + 6), c = rd16(p + 8);
    uint8_t  t = p[10];
    if (!t || !w || !h) return ST_BAD_PARAM;
    if (2u * t >= w || 2u * t >= h) { fill_clip(x, y, w, h, c); return ST_OK; }
    fill_clip(x, y, w, t, c);                            /* top    */
    fill_clip(x, (uint16_t)(y + h - t), w, t, c);        /* bottom */
    fill_clip(x, (uint16_t)(y + t), t, (uint32_t)(h - 2 * t), c);              /* left  */
    fill_clip((uint16_t)(x + w - t), (uint16_t)(y + t), t, (uint32_t)(h - 2 * t), c); /* right */
    return ST_OK;
}

static uint8_t c_circle(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 9) return ST_BAD_LEN;
    int32_t cx = rd16(p), cy = rd16(p + 2), rad = rd16(p + 4);
    uint16_t c = rd16(p + 6);
    bool filled = p[8] != 0;
    int32_t x = rad, y = 0, err = 1 - rad;
    while (x >= y) {
        if (filled) {
            int32_t l1 = cx - x < 0 ? 0 : cx - x, l2 = cx - y < 0 ? 0 : cx - y;
            if (cy + y >= 0) fill_clip((uint16_t)l1, (uint16_t)(cy + y), (uint32_t)(cx + x - l1 + 1), 1, c);
            if (cy - y >= 0) fill_clip((uint16_t)l1, (uint16_t)(cy - y), (uint32_t)(cx + x - l1 + 1), 1, c);
            if (cy + x >= 0) fill_clip((uint16_t)l2, (uint16_t)(cy + x), (uint32_t)(cx + y - l2 + 1), 1, c);
            if (cy - x >= 0) fill_clip((uint16_t)l2, (uint16_t)(cy - x), (uint32_t)(cx + y - l2 + 1), 1, c);
        } else {
            pixel(cx + x, cy + y, c); pixel(cx - x, cy + y, c);
            pixel(cx + x, cy - y, c); pixel(cx - x, cy - y, c);
            pixel(cx + y, cy + x, c); pixel(cx - y, cy + x, c);
            pixel(cx + y, cy - x, c); pixel(cx - y, cy - x, c);
        }
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x) + 1; }
    }
    return ST_OK;
}

static uint8_t c_blit_begin(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 8) return ST_BAD_LEN;
    uint16_t x = rd16(p), y = rd16(p + 2), w = rd16(p + 4), h = rd16(p + 6);
    if (!on_screen(x, y, w, h)) { blit.active = false; return ST_BAD_PARAM; }
    hal_lcd_window(x, y, w, h);
    blit.active = true;
    blit.total  = (uint32_t)w * h * 2;
    blit.got    = 0;
    return ST_OK;
}

static uint8_t c_blit_data(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!blit.active) return ST_BAD_STATE;
    if (n == 0 || (n & 1)) return ST_BAD_LEN;
    if (blit.got + n > blit.total) return ST_BAD_LEN;
    hal_lcd_stream(p, n);
    blit.got += n;
    return ST_OK;
}

static uint8_t c_blit_end(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)p;
    if (n) return ST_BAD_LEN;
    if (!blit.active) return ST_BAD_STATE;
    blit.active = false;
    if (blit.got != blit.total) return ST_BAD_LEN;
    wr32(r->data, blit.got / 2);
    r->len = 4;
    return ST_OK;
}

static uint8_t c_backlight(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 1) return ST_BAD_LEN;
    if (p[0] > 100) return ST_BAD_PARAM;
    hal_lcd_backlight(p[0]);
    return ST_OK;
}

static uint8_t c_rotation(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 1) return ST_BAD_LEN;
    if (p[0] > 3) return ST_BAD_PARAM;
    hal_lcd_rotation(p[0]);
    return ST_OK;
}

static uint8_t c_sleep(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 1) return ST_BAD_LEN;
    hal_lcd_sleep(p[0] != 0);
    return ST_OK;
}

/* ------------------------------------------------------------------ */
/* text, info page, console                                            */
/* ------------------------------------------------------------------ */
static uint8_t c_text(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n < 10) return ST_BAD_LEN;
    uint16_t x = rd16(p), y = rd16(p + 2), fg = rd16(p + 5), bg = rd16(p + 7);
    uint8_t  font = p[4], flags = p[9];
    if (font >= NUM_FONTS || ((flags >> 1) & 3) == 3) return ST_BAD_PARAM;
    uint8_t *s = (uint8_t *)p + 10;                      /* payload lives in the RX buffer */
    uint16_t len = to_ascii(s, (uint16_t)(n - 10), false);
    uint32_t width = (uint32_t)len * hal_font_w(font);
    uint8_t  align = (flags >> 1) & 3;
    if (align == 1) x = (uint16_t)(x >= width / 2 ? x - width / 2 : 0);
    if (align == 2) x = (uint16_t)(x >= width ? x - width : 0);
    if (x >= hal_lcd_width() || y >= hal_lcd_height()) return ST_OK;
    draw_text(x, y, font, fg, bg, flags & 1, s, len);
    return ST_OK;
}

static uint16_t info_bar_h(void) { return (uint16_t)(hal_font_h(info.font) + 8); }

static uint8_t c_info_page(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n < 5) return ST_BAD_LEN;
    if (p[4] >= NUM_FONTS) return ST_BAD_PARAM;
    info.set = true;
    info.bg = rd16(p); info.fg = rd16(p + 2); info.font = p[4];
    hal_console_reset();
    uint16_t W = hal_lcd_width();
    hal_lcd_fill(0, 0, W, hal_lcd_height(), info.bg);
    hal_lcd_fill(0, 0, W, info_bar_h(), info.fg);                /* title bar: inverted */
    uint8_t *s = (uint8_t *)p + 5;
    uint16_t len = to_ascii(s, (uint16_t)(n - 5), false);
    uint32_t width = (uint32_t)len * hal_font_w(info.font);
    uint16_t x = width < W ? (uint16_t)((W - width) / 2) : 0;
    draw_text(x, 4, info.font, info.bg, info.fg, false, s, len);
    return ST_OK;
}

static uint8_t c_info_line(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n < 3) return ST_BAD_LEN;
    uint16_t fh = hal_font_h(info.font);
    uint32_t y = info_bar_h() + 4 + (uint32_t)p[0] * (fh + 4);
    if (y + fh > hal_lcd_height()) return ST_BAD_PARAM;
    hal_lcd_fill(0, (uint16_t)y, hal_lcd_width(), fh, info.bg);
    uint8_t *s = (uint8_t *)p + 3;
    uint16_t len = to_ascii(s, (uint16_t)(n - 3), false);
    draw_text(4, (uint16_t)y, info.font, rd16(p + 1), info.bg, false, s, len);
    return ST_OK;
}

static uint8_t c_console_write(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    uint8_t *s = (uint8_t *)p;
    uint16_t len = to_ascii(s, n, true);
    hal_console_write(s, len);
    return ST_OK;
}

/* ------------------------------------------------------------------ */
/* buttons and touch                                                   */
/* ------------------------------------------------------------------ */
static void button_draw(const button_t *b, bool pressed)
{
    uint16_t fg = pressed ? b->bg : b->fg, bg = pressed ? b->fg : b->bg;
    hal_lcd_fill(b->x, b->y, b->w, b->h, bg);
    /* 1-px outline */
    hal_lcd_fill(b->x, b->y, b->w, 1, fg);
    hal_lcd_fill(b->x, (uint16_t)(b->y + b->h - 1), b->w, 1, fg);
    hal_lcd_fill(b->x, b->y, 1, b->h, fg);
    hal_lcd_fill((uint16_t)(b->x + b->w - 1), b->y, 1, b->h, fg);
    uint16_t tw = (uint16_t)(b->labelLen * hal_font_w(b->font)), th = hal_font_h(b->font);
    uint16_t tx = tw < b->w ? (uint16_t)(b->x + (b->w - tw) / 2) : (uint16_t)(b->x + 1);
    uint16_t ty = th < b->h ? (uint16_t)(b->y + (b->h - th) / 2) : (uint16_t)(b->y + 1);
    draw_text(tx, ty, b->font, fg, bg, false, b->label, b->labelLen);
}

static uint8_t c_button_define(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n < 15) return ST_BAD_LEN;
    uint8_t id = p[0];
    if (id >= NUM_BUTTONS || p[13] >= NUM_FONTS) return ST_BAD_PARAM;
    uint16_t x = rd16(p + 1), y = rd16(p + 3), w = rd16(p + 5), h = rd16(p + 7);
    if (!on_screen(x, y, w, h)) return ST_BAD_PARAM;
    button_t *b = &buttons[id];
    b->used = true;
    b->x = x; b->y = y; b->w = w; b->h = h;
    b->fg = rd16(p + 9); b->bg = rd16(p + 11);
    b->font = p[13]; b->flags = p[14];
    uint16_t len = to_ascii((uint8_t *)p + 15, (uint16_t)(n - 15), false);
    if (len > BUTTON_LABEL_MAX) len = BUTTON_LABEL_MAX;
    memcpy(b->label, p + 15, len);
    b->labelLen = (uint8_t)len;
    if (pressedButton == (int8_t)id) pressedButton = -1;
    if (b->flags & 1) button_draw(b, false);
    return ST_OK;
}

static uint8_t c_button_clear(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 1) return ST_BAD_LEN;
    if (p[0] == 0xFF) { for (uint8_t i = 0; i < NUM_BUTTONS; i++) buttons[i].used = false; pressedButton = -1; }
    else if (p[0] < NUM_BUTTONS) { buttons[p[0]].used = false; if (pressedButton == (int8_t)p[0]) pressedButton = -1; }
    else return ST_BAD_PARAM;
    return ST_OK;
}

static uint8_t c_touch_config(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (n != 2) return ST_BAD_LEN;
    if (p[0] > 2) return ST_BAD_PARAM;
    if (!hal_touch_present()) return ST_NOT_SUPPORTED;
    touchMode = p[0];
    hal_touch_mode(p[0], p[1]);
    return ST_OK;
}

void touch_report(uint8_t type, uint16_t x, uint16_t y)
{
    if (touchMode == 0) return;
    if (touchMode == 2) {
        uint8_t e[5] = { type, (uint8_t)x, (uint8_t)(x >> 8), (uint8_t)y, (uint8_t)(y >> 8) };
        proto_send_event(EVT_TOUCH, e, 5);
    }
    if (type == 0) {                                      /* down: hit test */
        for (int8_t i = NUM_BUTTONS - 1; i >= 0; i--) {   /* last defined on top */
            button_t *b = &buttons[i];
            if (b->used && x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) {
                pressedButton = i;
                uint8_t e[2] = { (uint8_t)i, 0 };
                proto_send_event(EVT_BUTTON, e, 2);
                if (b->flags & 2) button_draw(b, true);
                break;
            }
        }
    } else if (type == 2 && pressedButton >= 0) {         /* up: release */
        button_t *b = &buttons[pressedButton];
        uint8_t e[2] = { (uint8_t)pressedButton, 1 };
        proto_send_event(EVT_BUTTON, e, 2);
        if (b->used && (b->flags & 2)) button_draw(b, false);
        pressedButton = -1;
    }
}

void touch_gesture(uint8_t code)
{
    if (touchMode == 2) proto_send_event(EVT_GESTURE, &code, 1);
}

/* ------------------------------------------------------------------ */
/* flash slots                                                         */
/* ------------------------------------------------------------------ */
static uint32_t slot_base(uint8_t s) { return (uint32_t)s * SLOT_SIZE; }

/* Reads a slot header; returns true if valid and fills fields */
static bool slot_header(uint8_t s, uint8_t *fmt, uint16_t *w, uint16_t *h, uint32_t *len, uint32_t *crc)
{
    uint8_t hd[SLOT_HDR_LEN];
    if (hal_flash_read(slot_base(s), hd, SLOT_HDR_LEN) != ST_OK) return false;
    if (memcmp(hd, SLOT_MAGIC, 4) || hd[4] != 1) return false;
    *fmt = hd[5]; *w = rd16(&hd[6]); *h = rd16(&hd[8]);
    *len = rd32(&hd[12]); *crc = rd32(&hd[16]);
    return *len <= SLOT_DATA_MAX;
}

static uint8_t slot_erase(uint8_t s)
{
    for (uint32_t a = 0; a < SLOT_SIZE; a += 0x10000UL) {
        uint8_t st = hal_flash_erase64k(slot_base(s) + a);
        if (st != ST_OK) return st;
    }
    return ST_OK;
}

static uint8_t c_slot_info(const uint8_t *p, uint16_t n, reply_t *r)
{
    if (!flashPresent) return ST_NOT_SUPPORTED;
    if (n != 1) return ST_BAD_LEN;
    if (p[0] >= SLOT_COUNT) return ST_BAD_PARAM;
    uint8_t fmt = 0; uint16_t w = 0, h = 0; uint32_t len = 0, crc = 0;
    bool ok = slot_header(p[0], &fmt, &w, &h, &len, &crc);
    uint8_t *d = r->data;
    memset(d, 0, 14);
    if (ok) { d[0] = 1; d[1] = fmt; wr16(&d[2], w); wr16(&d[4], h); wr32(&d[6], len); wr32(&d[10], crc); }
    r->len = 14;
    return ST_OK;
}

static uint8_t c_slot_erase(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!flashPresent) return ST_NOT_SUPPORTED;
    if (n != 1) return ST_BAD_LEN;
    if (p[0] >= SLOT_COUNT) return ST_BAD_PARAM;
    if (upload.active && upload.slot == p[0]) upload.active = false;
    return slot_erase(p[0]);
}

static uint8_t c_slot_write_begin(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!flashPresent) return ST_NOT_SUPPORTED;
    if (n != 10) return ST_BAD_LEN;
    uint8_t  slot = p[0], fmt = p[1];
    uint16_t w = rd16(p + 2), h = rd16(p + 4);
    uint32_t len = rd32(p + 6);
    upload.active = false;
    if (slot >= SLOT_COUNT || fmt != 0 || !w || !h) return ST_BAD_PARAM;
    if (len != (uint32_t)w * h * 2 || len > SLOT_DATA_MAX) return ST_BAD_PARAM;
    uint8_t st = slot_erase(slot);
    if (st != ST_OK) return st;
    upload.active = true;
    upload.slot = slot; upload.format = fmt; upload.w = w; upload.h = h; upload.length = len;
    return ST_OK;
}

static uint8_t c_slot_write_data(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!flashPresent) return ST_NOT_SUPPORTED;
    if (!upload.active) return ST_BAD_STATE;
    if (n < 5) return ST_BAD_LEN;
    uint32_t off = rd32(p);
    uint16_t cnt = (uint16_t)(n - 4);
    if (off + cnt > upload.length) return ST_BAD_PARAM;
    return hal_flash_program(slot_base(upload.slot) + SLOT_DATA_OFF + off, p + 4, cnt);
}

static uint8_t c_slot_write_end(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!flashPresent) return ST_NOT_SUPPORTED;
    if (!upload.active) return ST_BAD_STATE;
    if (n != 4) return ST_BAD_LEN;
    upload.active = false;

    uint8_t  buf[64];
    uint32_t base = slot_base(upload.slot) + SLOT_DATA_OFF, crc = 0xFFFFFFFFUL;
    for (uint32_t a = 0; a < upload.length; a += sizeof buf) {
        uint16_t k = (uint16_t)((upload.length - a) < sizeof buf ? (upload.length - a) : sizeof buf);
        if (hal_flash_read(base + a, buf, k) != ST_OK) return ST_FLASH_ERROR;
        crc = crc32_update(crc, buf, k);
    }
    crc ^= 0xFFFFFFFFUL;
    if (crc != rd32(p)) return ST_FLASH_ERROR;

    uint8_t hd[SLOT_HDR_LEN];
    memset(hd, 0xFF, sizeof hd);
    memcpy(hd, SLOT_MAGIC, 4);
    hd[4] = 1; hd[5] = upload.format;
    wr16(&hd[6], upload.w); wr16(&hd[8], upload.h);
    hd[10] = hd[11] = 0;
    wr32(&hd[12], upload.length); wr32(&hd[16], crc);
    return hal_flash_program(slot_base(upload.slot), hd, SLOT_HDR_LEN);
}

static uint8_t c_slot_read(const uint8_t *p, uint16_t n, reply_t *r)
{
    if (!flashPresent) return ST_NOT_SUPPORTED;
    if (n != 7) return ST_BAD_LEN;
    uint32_t off = rd32(p + 1);
    uint16_t cnt = rd16(p + 5);
    if (p[0] >= SLOT_COUNT || cnt == 0 || cnt > r->max || off + cnt > SLOT_DATA_MAX) return ST_BAD_PARAM;
    uint8_t st = hal_flash_read(slot_base(p[0]) + SLOT_DATA_OFF + off, r->data, cnt);
    if (st == ST_OK) r->len = cnt;
    return st;
}

static uint8_t slot_show(uint8_t s, uint16_t x, uint16_t y)
{
    uint8_t fmt; uint16_t w, h; uint32_t len, crc;
    if (!slot_header(s, &fmt, &w, &h, &len, &crc) || fmt != 0) return ST_BAD_PARAM;
    if (!on_screen(x, y, w, h)) return ST_BAD_PARAM;
    hal_lcd_window(x, y, w, h);
    uint8_t  buf[64];
    uint32_t base = slot_base(s) + SLOT_DATA_OFF;
    for (uint32_t a = 0; a < len; a += sizeof buf) {
        uint16_t k = (uint16_t)((len - a) < sizeof buf ? (len - a) : sizeof buf);
        if (hal_flash_read(base + a, buf, k) != ST_OK) return ST_FLASH_ERROR;
        hal_lcd_stream(buf, k);
    }
    return ST_OK;
}

static uint8_t c_slot_show(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!flashPresent) return ST_NOT_SUPPORTED;
    if (n != 5) return ST_BAD_LEN;
    if (p[0] >= SLOT_COUNT) return ST_BAD_PARAM;
    return slot_show(p[0], rd16(p + 1), rd16(p + 3));
}

/* ------------------------------------------------------------------ */
/* I2C                                                                 */
/* ------------------------------------------------------------------ */
static bool i2c_ok(void) { return (hal_features() & FEAT_I2C) != 0; }

static uint8_t c_i2c_scan(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)p;
    if (!i2c_ok()) return ST_NOT_SUPPORTED;
    if (n) return ST_BAD_LEN;
    uint8_t count = 0;
    for (uint8_t a = 0x08; a <= 0x77; a++)
        if (hal_i2c_probe(a) == ST_OK) r->data[1 + count++] = a;
    r->data[0] = count;
    r->len = (uint16_t)(1 + count);
    return ST_OK;
}

static uint8_t c_i2c_write(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!i2c_ok()) return ST_NOT_SUPPORTED;
    if (n < 1) return ST_BAD_LEN;
    if (p[0] > 0x7F) return ST_BAD_PARAM;
    return hal_i2c_xfer(p[0], p + 1, (uint16_t)(n - 1), 0, 0);
}

static uint8_t c_i2c_read(const uint8_t *p, uint16_t n, reply_t *r)
{
    if (!i2c_ok()) return ST_NOT_SUPPORTED;
    if (n != 3) return ST_BAD_LEN;
    uint16_t cnt = rd16(p + 1);
    if (p[0] > 0x7F || cnt == 0 || cnt > r->max) return ST_BAD_PARAM;
    uint8_t st = hal_i2c_xfer(p[0], 0, 0, r->data, cnt);
    if (st == ST_OK) r->len = cnt;
    return st;
}

static uint8_t c_i2c_write_read(const uint8_t *p, uint16_t n, reply_t *r)
{
    if (!i2c_ok()) return ST_NOT_SUPPORTED;
    if (n < 4) return ST_BAD_LEN;
    uint16_t cnt = rd16(p + 1);
    if (p[0] > 0x7F || cnt == 0 || cnt > r->max) return ST_BAD_PARAM;
    uint8_t st = hal_i2c_xfer(p[0], p + 3, (uint16_t)(n - 3), r->data, cnt);
    if (st == ST_OK) r->len = cnt;
    return st;
}

static uint8_t c_i2c_config(const uint8_t *p, uint16_t n, reply_t *r)
{
    (void)r;
    if (!i2c_ok()) return ST_NOT_SUPPORTED;
    if (n != 2) return ST_BAD_LEN;
    uint16_t khz = rd16(p);
    if (khz != 100 && khz != 400) return ST_BAD_PARAM;
    return hal_i2c_speed(khz);
}

/* ------------------------------------------------------------------ */
/* table                                                               */
/* ------------------------------------------------------------------ */
cmd_handler_t commands_lookup(uint8_t cmd)
{
    switch (cmd) {
    case CMD_PING:             return c_ping;
    case CMD_GET_INFO:         return c_get_info;
    case CMD_GET_STATUS:       return c_get_status;
    case CMD_SET_LED:          return c_set_led;
    case CMD_RESET:            return c_reset;
    case CMD_BOOTLOADER:       return c_bootloader;
    case CMD_CLEAR:            return c_clear;
    case CMD_FILL_RECT:        return c_fill_rect;
    case CMD_PIXELS:           return c_pixels;
    case CMD_LINE:             return c_line;
    case CMD_RECT:             return c_rect;
    case CMD_CIRCLE:           return c_circle;
    case CMD_BLIT_BEGIN:       return c_blit_begin;
    case CMD_BLIT_DATA:        return c_blit_data;
    case CMD_BLIT_END:         return c_blit_end;
    case CMD_BACKLIGHT:        return c_backlight;
    case CMD_ROTATION:         return c_rotation;
    case CMD_SLEEP:            return c_sleep;
    case CMD_TEXT:             return c_text;
    case CMD_INFO_PAGE:        return c_info_page;
    case CMD_INFO_LINE:        return c_info_line;
    case CMD_CONSOLE_WRITE:    return c_console_write;
    case CMD_BUTTON_DEFINE:    return c_button_define;
    case CMD_BUTTON_CLEAR:     return c_button_clear;
    case CMD_TOUCH_CONFIG:     return c_touch_config;
    case CMD_SLOT_INFO:        return c_slot_info;
    case CMD_SLOT_ERASE:       return c_slot_erase;
    case CMD_SLOT_WRITE_BEGIN: return c_slot_write_begin;
    case CMD_SLOT_WRITE_DATA:  return c_slot_write_data;
    case CMD_SLOT_WRITE_END:   return c_slot_write_end;
    case CMD_SLOT_READ:        return c_slot_read;
    case CMD_SLOT_SHOW:        return c_slot_show;
    case CMD_I2C_SCAN:         return c_i2c_scan;
    case CMD_I2C_WRITE:        return c_i2c_write;
    case CMD_I2C_READ:         return c_i2c_read;
    case CMD_I2C_WRITE_READ:   return c_i2c_write_read;
    case CMD_I2C_CONFIG:       return c_i2c_config;
    default:                   return 0;
    }
}

void commands_init(void)
{
    memset(&blit, 0, sizeof blit);
    memset(&upload, 0, sizeof upload);
    memset(buttons, 0, sizeof buttons);
    pressedButton = -1;
    touchMode = 0;
    uint32_t fid = hal_flash_id();
    flashPresent = fid != 0 && fid != 0xFFFFFFUL;
}

/* ------------------------------------------------------------------ */
/* boot splash                                                         */
/* ------------------------------------------------------------------ */
#define SPLASH_NAVY  0x01EE                 /* QUT navy #003C71 in RGB565 */
#define SPLASH_PALE  0xE77E                 /* #E5ECF3 */
/* logo levels 0..3: white, two anti-alias blends, navy */
static const uint16_t LOGO_PAL[4] = { 0xFFFF, 0xADFA, 0x53F4, SPLASH_NAVY };

static uint8_t put_uint(uint8_t *s, uint8_t v)
{
    uint8_t n = 0;
    if (v >= 100) s[n++] = (uint8_t)('0' + v / 100);
    if (v >= 10)  s[n++] = (uint8_t)('0' + (v / 10) % 10);
    s[n++] = (uint8_t)('0' + v % 10);
    return n;
}

/* Built-in splash: navy screen, QUT logo tile, firmware version */
static void splash_builtin(void)
{
    uint16_t W = hal_lcd_width(), H = hal_lcd_height();
    hal_lcd_fill(0, 0, W, H, SPLASH_NAVY);

    uint16_t x0 = (uint16_t)((W - SPLASH_LOGO_W) / 2);
    uint16_t y0 = (uint16_t)((H - SPLASH_LOGO_H) / 2 - 12);
    hal_lcd_window(x0, y0, SPLASH_LOGO_W, SPLASH_LOGO_H);
    uint8_t buf[64], k = 0;
    for (uint16_t i = 0; i < sizeof splash_logo; i++) {
        uint8_t b = SPLASH_LOGO_BYTE(i);
        for (int8_t sh = 6; sh >= 0; sh -= 2) {
            uint16_t c = LOGO_PAL[(b >> sh) & 3];
            buf[k++] = (uint8_t)(c >> 8);            /* big-endian pixels */
            buf[k++] = (uint8_t)c;
            if (k == sizeof buf) { hal_lcd_stream(buf, k); k = 0; }
        }
    }
    if (k) hal_lcd_stream(buf, k);

    uint8_t ver[16], n = 0;
    ver[n++] = 'f'; ver[n++] = 'w'; ver[n++] = ' ';
    n = (uint8_t)(n + put_uint(&ver[n], FW_MAJOR)); ver[n++] = '.';
    n = (uint8_t)(n + put_uint(&ver[n], FW_MINOR)); ver[n++] = '.';
    n = (uint8_t)(n + put_uint(&ver[n], FW_PATCH));
    uint16_t tw = (uint16_t)(n * hal_font_w(1));
    draw_text((uint16_t)((W - tw) / 2), (uint16_t)(H - 44), 1, SPLASH_PALE, SPLASH_NAVY, false, ver, n);
}

/* Boot screen: flash slot 0 if it holds a valid image (a custom splash),
   otherwise the built-in one. */
void commands_show_splash(void)
{
    if (!(flashPresent && slot_show(0, 0, 0) == ST_OK)) splash_builtin();
    hal_lcd_backlight(100);               /* light up only once it is drawn */
}
