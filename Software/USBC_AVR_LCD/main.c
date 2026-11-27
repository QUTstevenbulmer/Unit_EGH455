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
    uint8_t b;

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

        /* feed received bytes to the protocol (max 64 per pass so USB
           keeps getting serviced) */
        for (uint8_t n = 0; n < 64 && CDC_SUCCESS == USB_CDCRead(&b); n++)
        {
            proto_rx_byte(b);
        }

        board_poll();
    }
}
