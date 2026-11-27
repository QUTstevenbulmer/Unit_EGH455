/*
 * sim_device.c - runs the real firmware protocol core on Linux.
 *
 * Creates a pseudo-terminal and prints its path; point the Python library
 * at it (--port /dev/pts/N). Simulated hardware:
 *   - 240x280 RGB565 framebuffer (saved as PPM on exit or "save <file>")
 *   - W25Q128 flash: the real driver (w25q.c) talking to a strict chip model (spi_sim.c)
 *   - I2C: fake sensor at 0x48 with 256 registers (register pointer + data)
 *   - touch: lines on stdin "tap X Y", "down X Y", "up X Y", "gesture N"
 *
 * Build: gcc -O1 -Wall -I../firmware sim_device.c spi_sim.c ../firmware/w25q.c ../firmware/proto.c ../firmware/commands.c -o sim_device
 * Options: --no-touch  --no-flash  --no-i2c
 */
#define _XOPEN_SOURCE 600
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <poll.h>
#include <errno.h>
#include "proto.h"
#include "hal.h"
#include "spi.h"
#include "w25q.h"


static int      ptyFd = -1;
static bool     optTouch = true, optFlash = true, optI2c = true;
static uint16_t fb[280 * 280];
static uint16_t W = 240, H = 280;
static uint8_t  rot;
static uint8_t  sensor[256], sensorPtr;
static uint16_t winX, winY, winW, winH;
static uint32_t winPos;
static bool     resetPending;

/* ---------------- port ---------------- */
void port_write(const uint8_t *d, uint16_t n)
{
    while (n) {
        ssize_t k = write(ptyFd, d, n);
        if (k < 0) { if (errno == EAGAIN || errno == EINTR) continue; perror("write"); exit(1); }
        d += k; n -= (uint16_t)k;
    }
}

/* ---------------- board ---------------- */
uint16_t hal_features(void)
{
    return FEAT_DISPLAY | FEAT_BL_PWM | (optFlash ? FEAT_FLASH : 0) |
           (optTouch ? FEAT_TOUCH : 0) | (optI2c ? FEAT_I2C : 0);
}
void hal_uid(uint8_t uid[16]) { for (int i = 0; i < 16; i++) uid[i] = (uint8_t)(0xA0 + i); }
void hal_led(uint8_t led, uint8_t state) { fprintf(stderr, "[sim] LED%u -> %u\n", led, state); }
void hal_request_reset(void) { resetPending = true; }

/* ---------------- display ---------------- */
uint16_t hal_lcd_width(void)  { return W; }
uint16_t hal_lcd_height(void) { return H; }
void hal_lcd_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t c)
{
    if ((uint32_t)x + w > W || (uint32_t)y + h > H) { fprintf(stderr, "[sim] BUG fill off-screen %u,%u %ux%u\n", x, y, w, h); exit(2); }
    for (uint16_t j = 0; j < h; j++) for (uint16_t i = 0; i < w; i++) fb[(y + j) * W + x + i] = c;
}
void hal_lcd_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) { winX = x; winY = y; winW = w; winH = h; winPos = 0; }
void hal_lcd_stream(const uint8_t *px, uint16_t n)
{
    for (uint16_t i = 0; i + 1 < n; i += 2) {
        if (winPos >= (uint32_t)winW * winH) { fprintf(stderr, "[sim] BUG stream past window\n"); exit(2); }
        uint16_t x = (uint16_t)(winX + winPos % winW), y = (uint16_t)(winY + winPos / winW);
        fb[y * W + x] = (uint16_t)((px[i] << 8) | px[i + 1]);   /* big-endian pixels */
        winPos++;
    }
}
void hal_lcd_backlight(uint8_t p) { fprintf(stderr, "[sim] backlight %u%%\n", p); }
void hal_lcd_rotation(uint8_t r) { rot = r; if (r & 1) { W = 280; H = 240; } else { W = 240; H = 280; } }
void hal_lcd_sleep(bool on) { fprintf(stderr, "[sim] sleep %d\n", on); }

static const uint8_t FW[3] = { 6, 8, 16 }, FH[3] = { 8, 16, 32 };
uint8_t hal_font_w(uint8_t f) { return FW[f]; }
uint8_t hal_font_h(uint8_t f) { return FH[f]; }
/* Placeholder glyphs: a block per character so layout can be checked */
uint16_t hal_lcd_text(uint16_t x, uint16_t y, uint8_t f, uint16_t fg, uint16_t bg, bool tr,
                      const uint8_t *s, uint16_t n)
{
    uint16_t cx = x;
    for (uint16_t i = 0; i < n && cx + FW[f] <= W && y + FH[f] <= H; i++, cx += FW[f]) {
        if (!tr) hal_lcd_fill(cx, y, FW[f], FH[f], bg);
        if (s[i] != ' ') hal_lcd_fill((uint16_t)(cx + 1), (uint16_t)(y + 1), (uint16_t)(FW[f] - 2), (uint16_t)(FH[f] - 2), fg);
    }
    fprintf(stderr, "[sim] text @%u,%u f%u \"%.*s\"\n", x, y, f, n, s);
    return (uint16_t)(cx - x);
}
static uint16_t conX, conY;
void hal_console_reset(void) { conX = conY = 0; }
void hal_console_write(const uint8_t *s, uint16_t n)
{
    for (uint16_t i = 0; i < n; i++) {
        if (s[i] == '\f') { hal_lcd_fill(0, 0, W, H, 0); conX = conY = 0; continue; }
        if (s[i] == '\n' || conX + 6 > W) { conX = 0; conY = (uint16_t)(conY + 8); }
        if (conY + 8 > H) {                                         /* scroll */
            memmove(fb, fb + 8 * W, (size_t)(H - 8) * W * 2);
            hal_lcd_fill(0, (uint16_t)(H - 8), W, 8, 0);
            conY = (uint16_t)(H - 8);
        }
        if (s[i] == '\n') continue;
        hal_lcd_text(conX, conY, 0, 0x07E0, 0, false, &s[i], 1);
        conX = (uint16_t)(conX + 6);
    }
}

/* ---------------- flash: real W25Q driver over the modelled SPI bus ---------------- */
static uint8_t map_w25q(uint8_t st) { return st == W25Q_OK ? ST_OK : ST_FLASH_ERROR; }
uint32_t hal_flash_id(void) { return optFlash ? w25q_id() : 0; }
uint8_t hal_flash_erase64k(uint32_t a) { return map_w25q(w25q_erase(a, W25Q_ERASE_64K)); }
uint8_t hal_flash_program(uint32_t a, const uint8_t *d, uint16_t n) { return map_w25q(w25q_program(a, d, n)); }
uint8_t hal_flash_read(uint32_t a, uint8_t *d, uint16_t n) { return map_w25q(w25q_read(a, d, n)); }

/* ---------------- I2C ---------------- */
uint8_t hal_i2c_probe(uint8_t a) { return a == 0x48 ? ST_OK : ST_I2C_NACK; }
uint8_t hal_i2c_xfer(uint8_t a, const uint8_t *w, uint16_t wn, uint8_t *r, uint16_t rn)
{
    if (a != 0x48) return ST_I2C_NACK;
    if (wn) { sensorPtr = w[0]; for (uint16_t i = 1; i < wn; i++) sensor[sensorPtr++] = w[i]; }
    for (uint16_t i = 0; i < rn; i++) r[i] = sensor[sensorPtr++];
    return ST_OK;
}
uint8_t hal_i2c_speed(uint16_t khz) { fprintf(stderr, "[sim] i2c %u kHz\n", khz); return ST_OK; }

/* ---------------- touch ---------------- */
bool hal_touch_present(void) { return optTouch; }
void hal_touch_mode(uint8_t m, uint8_t ms) { fprintf(stderr, "[sim] touch mode %u move %u ms\n", m, ms); }

/* ---------------- main ---------------- */
static void save_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6\n%u %u\n255\n", W, H);
    for (uint32_t i = 0; i < (uint32_t)W * H; i++) {
        uint16_t c = fb[i];
        uint8_t rgb[3] = { (uint8_t)((c >> 8) & 0xF8), (uint8_t)((c >> 3) & 0xFC), (uint8_t)(c << 3) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    fprintf(stderr, "[sim] saved %s\n", path);
}

static void stdin_line(char *s)
{
    unsigned x, y, g; char path[200];
    if (sscanf(s, "tap %u %u", &x, &y) == 2) { touch_report(0, (uint16_t)x, (uint16_t)y); touch_report(2, (uint16_t)x, (uint16_t)y); }
    else if (sscanf(s, "down %u %u", &x, &y) == 2) touch_report(0, (uint16_t)x, (uint16_t)y);
    else if (sscanf(s, "up %u %u", &x, &y) == 2) touch_report(2, (uint16_t)x, (uint16_t)y);
    else if (sscanf(s, "gesture %u", &g) == 1) touch_gesture((uint8_t)g);
    else if (sscanf(s, "save %199s", path) == 1) save_ppm(path);
    else if (!strncmp(s, "quit", 4)) exit(0);
    else fprintf(stderr, "[sim] ? %s", s);
    fputs("ok\n", stdout); fflush(stdout);               /* lets the test sync */
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-touch")) optTouch = false;
        else if (!strcmp(argv[i], "--no-flash")) optFlash = false;
        else if (!strcmp(argv[i], "--no-i2c")) optI2c = false;
    }
    spi_init();
    if (optFlash) w25q_init();

    ptyFd = posix_openpt(O_RDWR | O_NOCTTY);
    if (ptyFd < 0 || grantpt(ptyFd) || unlockpt(ptyFd)) { perror("pty"); return 1; }
    const char *slave = ptsname(ptyFd);
    int sfd = open(slave, O_RDWR | O_NOCTTY);            /* keep open: raw mode, no EIO */
    struct termios t; tcgetattr(sfd, &t); cfmakeraw(&t); tcsetattr(sfd, TCSANOW, &t);
    tcgetattr(ptyFd, &t); cfmakeraw(&t); tcsetattr(ptyFd, TCSANOW, &t);

    proto_init();
    commands_show_splash();
    printf("%s\n", slave); fflush(stdout);

    char line[256]; size_t ll = 0;
    for (;;) {
        struct pollfd pf[2] = { { ptyFd, POLLIN, 0 }, { 0, POLLIN, 0 } };
        if (poll(pf, 2, -1) < 0) { if (errno == EINTR) continue; break; }
        if (pf[0].revents & POLLIN) {
            uint8_t buf[1024];
            ssize_t k = read(ptyFd, buf, sizeof buf);
            for (ssize_t i = 0; i < k; i++) proto_rx_byte(buf[i]);
            if (resetPending) { fprintf(stderr, "[sim] RESET\n"); resetPending = false; proto_init(); commands_show_splash(); }
        }
        if (pf[1].revents & (POLLIN | POLLHUP)) {
            char c;
            if (read(0, &c, 1) <= 0) break;
            if (ll < sizeof line - 1) line[ll++] = c;
            if (c == '\n') { line[ll] = 0; stdin_line(line); ll = 0; }
        }
    }
    save_ppm("sim_screen.ppm");
    return 0;
}
