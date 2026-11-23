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
uint16_t proto_crc16(const uint8_t *d, uint16_t n)
{
    /* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF */
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc ^= (uint16_t)(*d++) << 8;
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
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

void proto_rx_byte(uint8_t b)
{
    if (b == 0) {
        if (rxOverflow) send_error(ST_FRAME_ERROR, 0, 0);
        else if (rxLen) {
            int16_t n = cobs_decode(rxBuf, rxLen);
            if (n < 0) send_error(ST_FRAME_ERROR, 0, 0);
            else handle_frame(rxBuf, (uint16_t)n);
        }
        rxLen = 0;
        rxOverflow = false;
        return;
    }
    if (rxLen < sizeof rxBuf) rxBuf[rxLen++] = b;
    else rxOverflow = true;                     /* discard until next 0x00 */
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
