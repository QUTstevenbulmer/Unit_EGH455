/*
 * main.c - EGH455 display board firmware (AVR64DU32)
 *
 * USB CDC in, protocol v1 frames decoded and dispatched by proto.c.
 *
 * DIAGNOSTIC BUILD - if USBDevice_Handle() returns an error:
 *   LED0 solid on, LED1 blinks the error code (count the blinks
 *   between the 1.5 s pauses), repeating forever.
 */
#include "mcc_generated_files/system/system.h"
#include "mcc_generated_files/timer/delay.h"
#include "usb_cdc.h"
#include "usb_cdc_virtual_serial_port.h"

#include "proto.h"
#include "hal.h"
#include "board_avr.h"

/* in the patched usb_cdc_virtual_serial_port.c (see mcc_patches/README.txt) */
uint16_t USB_CDCReadBlock(uint8_t *dst, uint16_t max);

static uint8_t rxBlock[256];

static void usb_fail(int code)
{
    if (code < 0) code = -code;
    hal_led(0, 1);                              /* LED0 solid = failed */
    hal_led(1, 0);
    while (1)
    {
        for (int i = 0; i < code; i++)          /* LED1 blinks 'code' times */
        {
            hal_led(1, 1);
            DELAY_milliseconds(250);
            hal_led(1, 0);
            DELAY_milliseconds(250);
        }
        DELAY_milliseconds(1500);               /* pause, then repeat */
    }
}

int main(void)
{
    SYSTEM_Initialize();
    board_init();
    proto_init();
    commands_show_splash();

    (void)USB_Start();                          /* loopback ignored this too */
    board_usb_started();                        /* flash waits may now service USB */

    while (1)
    {
        RETURN_CODE_t st = USBDevice_Handle();
        if (SUCCESS != st)
        {
            usb_fail((int)st);
        }
        USB_CDCVirtualSerialPortHandler();

        /* feed received bytes to the protocol in blocks (up to 1024 per pass,
           so the 1536-byte receive buffer frees room for the next transfer) */
        for (uint8_t k = 0; k < 4; k++)
        {
            uint16_t n = USB_CDCReadBlock(rxBlock, sizeof rxBlock);
            if (0u == n)
            {
                break;
            }
            proto_rx_bytes(rxBlock, n);
        }

        board_poll();
    }
}
