/*
 * proto.c - EGH455 display protocol v1: COBS framing, CRC16, dispatch
 */
#include "proto.h"
#include <string.h>

/* RX: encoded bytes collected until 0x00, then decoded in place */
static uint8_t  rxBuf[PROTO_MAX_ENCODED];
static uint16_t rxLen;
static bool     rxOverflow;

/* TX: one reply frame (decoded); COBS-encoded on the fly while sending */
static uint8_t  txBuf[PROTO_MAX_FRAME];
static uint8_t  evtSeq;

static uint32_t framesOk, framesBad;
static uint8_t  lastError;

/* ------------------------------------------------------------------ */
/* CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF), one byte per table lookup.
   The 512-byte table lives in program flash on the AVR. */
#ifdef __AVR__
#include <avr/pgmspace.h>
#define CRC_MEM PROGMEM
#define CRC_TAB(i) pgm_read_word(&CRC_TABLE[i])
#else
#define CRC_MEM
#define CRC_TAB(i) (CRC_TABLE[i])
#endif

static const uint16_t CRC_MEM CRC_TABLE[256] = {
    0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50A5, 0x60C6, 0x70E7,
    0x8108, 0x9129, 0xA14A, 0xB16B, 0xC18C, 0xD1AD, 0xE1CE, 0xF1EF,
    0x1231, 0x0210, 0x3273, 0x2252, 0x52B5, 0x4294, 0x72F7, 0x62D6,
    0x9339, 0x8318, 0xB37B, 0xA35A, 0xD3BD, 0xC39C, 0xF3FF, 0xE3DE,
    0x2462, 0x3443, 0x0420, 0x1401, 0x64E6, 0x74C7, 0x44A4, 0x5485,
    0xA56A, 0xB54B, 0x8528, 0x9509, 0xE5EE, 0xF5CF, 0xC5AC, 0xD58D,
    0x3653, 0x2672, 0x1611, 0x0630, 0x76D7, 0x66F6, 0x5695, 0x46B4,
    0xB75B, 0xA77A, 0x9719, 0x8738, 0xF7DF, 0xE7FE, 0xD79D, 0xC7BC,
    0x48C4, 0x58E5, 0x6886, 0x78A7, 0x0840, 0x1861, 0x2802, 0x3823,
    0xC9CC, 0xD9ED, 0xE98E, 0xF9AF, 0x8948, 0x9969, 0xA90A, 0xB92B,
    0x5AF5, 0x4AD4, 0x7AB7, 0x6A96, 0x1A71, 0x0A50, 0x3A33, 0x2A12,
    0xDBFD, 0xCBDC, 0xFBBF, 0xEB9E, 0x9B79, 0x8B58, 0xBB3B, 0xAB1A,
    0x6CA6, 0x7C87, 0x4CE4, 0x5CC5, 0x2C22, 0x3C03, 0x0C60, 0x1C41,
    0xEDAE, 0xFD8F, 0xCDEC, 0xDDCD, 0xAD2A, 0xBD0B, 0x8D68, 0x9D49,
    0x7E97, 0x6EB6, 0x5ED5, 0x4EF4, 0x3E13, 0x2E32, 0x1E51, 0x0E70,
    0xFF9F, 0xEFBE, 0xDFDD, 0xCFFC, 0xBF1B, 0xAF3A, 0x9F59, 0x8F78,
    0x9188, 0x81A9, 0xB1CA, 0xA1EB, 0xD10C, 0xC12D, 0xF14E, 0xE16F,
    0x1080, 0x00A1, 0x30C2, 0x20E3, 0x5004, 0x4025, 0x7046, 0x6067,
    0x83B9, 0x9398, 0xA3FB, 0xB3DA, 0xC33D, 0xD31C, 0xE37F, 0xF35E,
    0x02B1, 0x1290, 0x22F3, 0x32D2, 0x4235, 0x5214, 0x6277, 0x7256,
    0xB5EA, 0xA5CB, 0x95A8, 0x8589, 0xF56E, 0xE54F, 0xD52C, 0xC50D,
    0x34E2, 0x24C3, 0x14A0, 0x0481, 0x7466, 0x6447, 0x5424, 0x4405,
    0xA7DB, 0xB7FA, 0x8799, 0x97B8, 0xE75F, 0xF77E, 0xC71D, 0xD73C,
    0x26D3, 0x36F2, 0x0691, 0x16B0, 0x6657, 0x7676, 0x4615, 0x5634,
    0xD94C, 0xC96D, 0xF90E, 0xE92F, 0x99C8, 0x89E9, 0xB98A, 0xA9AB,
    0x5844, 0x4865, 0x7806, 0x6827, 0x18C0, 0x08E1, 0x3882, 0x28A3,
    0xCB7D, 0xDB5C, 0xEB3F, 0xFB1E, 0x8BF9, 0x9BD8, 0xABBB, 0xBB9A,
    0x4A75, 0x5A54, 0x6A37, 0x7A16, 0x0AF1, 0x1AD0, 0x2AB3, 0x3A92,
    0xFD2E, 0xED0F, 0xDD6C, 0xCD4D, 0xBDAA, 0xAD8B, 0x9DE8, 0x8DC9,
    0x7C26, 0x6C07, 0x5C64, 0x4C45, 0x3CA2, 0x2C83, 0x1CE0, 0x0CC1,
    0xEF1F, 0xFF3E, 0xCF5D, 0xDF7C, 0xAF9B, 0xBFBA, 0x8FD9, 0x9FF8,
    0x6E17, 0x7E36, 0x4E55, 0x5E74, 0x2E93, 0x3EB2, 0x0ED1, 0x1EF0
};

uint16_t proto_crc16(const uint8_t *d, uint16_t n)
{
    uint16_t crc = 0xFFFF;
    while (n--) crc = (uint16_t)((crc << 8) ^ CRC_TAB((uint8_t)((crc >> 8) ^ *d++)));
    return crc;
}

/* Decode COBS in place. Returns decoded length, or -1 if malformed. */
static int16_t cobs_decode(uint8_t *buf, uint16_t n)
{
    uint16_t in = 0, out = 0;
    while (in < n) {
        uint8_t code = buf[in++];
        if (code == 0) return -1;
        uint8_t run = (uint8_t)(code - 1);
        if ((uint16_t)(in + run) > n) return -1;
        while (run--) buf[out++] = buf[in++];
        if (code != 0xFF && in < n) buf[out++] = 0;
    }
    return (int16_t)out;
}

/* COBS-encode d[0..n) straight to the port, then the 0x00 delimiter. */
static void cobs_send(const uint8_t *d, uint16_t n)
{
    uint16_t i = 0;
    for (;;) {
        uint16_t start = i;
        uint8_t  code  = 1;
        while (i < n && d[i] != 0 && code < 0xFF) { i++; code++; }
        port_write(&code, 1);
        if (code > 1) port_write(&d[start], (uint16_t)(code - 1));
        if (i >= n) break;
        if (code != 0xFF) i++;          /* skip the zero this block replaced */
    }
    static const uint8_t delim = 0;
    port_write(&delim, 1);
}

static void send_frame(uint8_t *f, uint8_t cmd, uint8_t seq, uint8_t flags, uint16_t len)
{
    f[0] = cmd; f[1] = seq; f[2] = flags;
    wr16(&f[3], len);
    wr16(&f[PROTO_HDR_LEN + len], proto_crc16(f, (uint16_t)(PROTO_HDR_LEN + len)));
    cobs_send(f, (uint16_t)(PROTO_HDR_LEN + len + PROTO_CRC_LEN));
}

void proto_send_event(uint8_t cmd, const uint8_t *p, uint16_t n)
{
    uint8_t f[PROTO_HDR_LEN + 16 + PROTO_CRC_LEN];
    if (n > 16) n = 16;
    memcpy(&f[PROTO_HDR_LEN], p, n);
    send_frame(f, cmd, ++evtSeq, FLAG_EVENT, n);
}

static void send_error(uint8_t status, uint8_t cmd, uint8_t seq)
{
    uint8_t p[3] = { status, cmd, seq };
    lastError = status;
    framesBad++;
    proto_send_event(EVT_ERROR, p, 3);
}

/* ------------------------------------------------------------------ */
static void handle_frame(uint8_t *f, uint16_t n)
{
    uint8_t cmd = n > 0 ? f[0] : 0;
    uint8_t seq = n > 1 ? f[1] : 0;

    if (n < PROTO_HDR_LEN + PROTO_CRC_LEN) { send_error(ST_FRAME_ERROR, cmd, seq); return; }

    uint8_t  flags = f[2];
    uint16_t len   = rd16(&f[3]);
    if (len > PROTO_MAX_PAYLOAD || n != PROTO_HDR_LEN + len + PROTO_CRC_LEN) {
        send_error(ST_FRAME_ERROR, cmd, seq);
        return;
    }
    if (proto_crc16(f, (uint16_t)(PROTO_HDR_LEN + len)) != rd16(&f[PROTO_HDR_LEN + len])) {
        send_error(ST_BAD_CRC, cmd, seq);
        return;
    }
    if (flags & (FLAG_RESP | FLAG_EVENT)) {     /* host must not send these */
        send_error(ST_FRAME_ERROR, cmd, seq);
        return;
    }

    reply_t r = { &txBuf[PROTO_HDR_LEN + 1], 0, PROTO_MAX_PAYLOAD - 1 };
    cmd_handler_t h = commands_lookup(cmd);
    uint8_t st = h ? h(&f[PROTO_HDR_LEN], len, &r) : ST_UNKNOWN_CMD;

    if (st == ST_OK) framesOk++;
    else { framesBad++; lastError = st; }

    if (flags & FLAG_NOREPLY) {
        if (st != ST_OK) {                      /* silent command failed: say so */
            uint8_t p[3] = { st, cmd, seq };
            proto_send_event(EVT_ERROR, p, 3);
        }
        return;
    }
    txBuf[PROTO_HDR_LEN] = st;
    send_frame(txBuf, cmd, seq, FLAG_RESP, (uint16_t)(1 + (st == ST_OK ? r.len : 0)));
}

static void rx_delimiter(void)
{
    if (rxOverflow) send_error(ST_FRAME_ERROR, 0, 0);
    else if (rxLen) {
        int16_t n = cobs_decode(rxBuf, rxLen);
        if (n < 0) send_error(ST_FRAME_ERROR, 0, 0);
        else handle_frame(rxBuf, (uint16_t)n);
    }
    rxLen = 0;
    rxOverflow = false;
}

void proto_rx_byte(uint8_t b)
{
    if (b == 0) { rx_delimiter(); return; }
    if (rxLen < sizeof rxBuf) rxBuf[rxLen++] = b;
    else rxOverflow = true;                     /* discard until next 0x00 */
}

/* Block version: copies runs between 0x00 delimiters with memcpy. */
void proto_rx_bytes(const uint8_t *d, uint16_t n)
{
    while (n) {
        const uint8_t *z = memchr(d, 0, n);
        uint16_t run = z ? (uint16_t)(z - d) : n;
        if (run) {
            uint16_t room = (uint16_t)(sizeof rxBuf - rxLen);
            if (run > room) { rxOverflow = true; if (room) memcpy(&rxBuf[rxLen], d, room); rxLen = sizeof rxBuf; }
            else { memcpy(&rxBuf[rxLen], d, run); rxLen = (uint16_t)(rxLen + run); }
        }
        if (!z) return;
        rx_delimiter();
        run++;                                  /* skip the 0x00 */
        d += run; n = (uint16_t)(n - run);
    }
}

void proto_init(void)
{
    rxLen = 0; rxOverflow = false;
    framesOk = framesBad = 0; lastError = ST_OK; evtSeq = 0;
    commands_init();
}

uint32_t proto_frames_ok(void)  { return framesOk; }
uint32_t proto_frames_bad(void) { return framesBad; }
uint8_t  proto_last_error(void) { return lastError; }
