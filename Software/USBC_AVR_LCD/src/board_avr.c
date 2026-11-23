/*
 * board_avr.c - AVR64DU32 implementation of the HAL (board, USB port,
 * and stubs for flash / I2C / touch until those drivers are written).
 *
 * Pins: LED0 PC3, LED1 PD0.
 */
#include <avr/io.h>
#include <stdbool.h>
#include "mcc_generated_files/system/system.h"
#include "usb_cdc.h"
#include "usb_cdc_virtual_serial_port.h"
#include "../timer/delay.h"

#include "proto.h"
#include "hal.h"
#include "board_avr.h"

/* Set to 0 if an LED lights when its pin is LOW */
#define LED_ACTIVE_HIGH 1

static volatile bool resetRequested;

/* ------------------------------------------------------------------ */
/* USB                                                                 */
/* ------------------------------------------------------------------ */
bool board_usb_pump(void)
{
    if (SUCCESS != USBDevice_Handle()) return false;
    USB_CDCVirtualSerialPortHandler();
    return true;
}

/* Blocking write used by proto.c. If the host stops reading (port closed,
   cable pulled) the rest of the frame is dropped instead of hanging. */
void port_write(const uint8_t *d, uint16_t n)
{
    uint32_t stall = 0;
    while (n) {
        if (!USB_CDCDataTerminalReady()) return;           /* nobody listening */
        if (CDC_SUCCESS == USB_CDCWrite(*d)) { d++; n--; stall = 0; continue; }
        board_usb_pump();
        if (++stall > 200000UL) return;                     /* host gone: give up */
    }
}

/* ------------------------------------------------------------------ */
/* board                                                               */
/* ------------------------------------------------------------------ */
void board_init(void)
{
    PORTC.DIRSET = PIN3_bm;
    PORTD.DIRSET = PIN0_bm;
    hal_led(0, 0);
    hal_led(1, 0);
}

void board_poll(void)
{
    if (resetRequested) {
        /* let the reply drain, then software reset (USB re-enumerates) */
        for (uint8_t i = 0; i < 50; i++) { board_usb_pump(); DELAY_milliseconds(1); }
        _PROTECTED_WRITE(RSTCTRL.SWRR, RSTCTRL_SWRST_bm);
    }
}

uint16_t hal_features(void)
{
    uint16_t f = 0;
    /* set FEAT_DISPLAY / FEAT_BL_PWM / FEAT_FLASH / FEAT_I2C / FEAT_TOUCH
       here as each driver is added */
    return f;
}

void hal_uid(uint8_t uid[16])
{
    /* 16-byte factory serial number from the signature row */
    const volatile uint8_t *sn = &SIGROW.SERNUM0;
    for (uint8_t i = 0; i < 16; i++) uid[i] = sn[i];
}

void hal_led(uint8_t led, uint8_t state)
{
    PORT_t *port = led ? &PORTD : &PORTC;
    uint8_t bm   = led ? PIN0_bm : PIN3_bm;
    if (state == 2) { port->OUTTGL = bm; return; }
    if ((state != 0) == (LED_ACTIVE_HIGH != 0)) port->OUTSET = bm;
    else port->OUTCLR = bm;
}

void hal_request_reset(void) { resetRequested = true; }

/* ------------------------------------------------------------------ */
/* external flash: stub until the W25Q128 driver is added              */
/* ------------------------------------------------------------------ */
uint32_t hal_flash_id(void) { return 0; }                   /* 0 = absent */
uint8_t  hal_flash_erase64k(uint32_t a) { (void)a; return ST_NOT_SUPPORTED; }
uint8_t  hal_flash_program(uint32_t a, const uint8_t *d, uint16_t n) { (void)a; (void)d; (void)n; return ST_NOT_SUPPORTED; }
uint8_t  hal_flash_read(uint32_t a, uint8_t *d, uint16_t n) { (void)a; (void)d; (void)n; return ST_NOT_SUPPORTED; }

/* ------------------------------------------------------------------ */
/* I2C: stub until the TWI driver is added                             */
/* ------------------------------------------------------------------ */
uint8_t hal_i2c_xfer(uint8_t a, const uint8_t *w, uint16_t wn, uint8_t *r, uint16_t rn)
{ (void)a; (void)w; (void)wn; (void)r; (void)rn; return ST_NOT_SUPPORTED; }
uint8_t hal_i2c_probe(uint8_t a) { (void)a; return ST_NOT_SUPPORTED; }
uint8_t hal_i2c_speed(uint16_t khz) { (void)khz; return ST_NOT_SUPPORTED; }

/* ------------------------------------------------------------------ */
/* touch: absent on the 8-pin LCD board                                */
/* ------------------------------------------------------------------ */
bool hal_touch_present(void) { return false; }
void hal_touch_mode(uint8_t m, uint8_t ms) { (void)m; (void)ms; }
