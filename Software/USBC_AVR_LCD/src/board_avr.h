#ifndef BOARD_AVR_H
#define BOARD_AVR_H

#include <stdbool.h>

void board_init(void);
void board_poll(void);          /* call every main-loop pass */
bool board_usb_pump(void);      /* USBDevice_Handle + CDC handler; false on USB error */
void board_usb_started(void);   /* call right after USB_Start(): lets long flash waits service USB */

#endif
