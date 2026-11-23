 /*
 * MAIN Generated Driver File
 * 
 * @file main.c
 * 
 * @defgroup main MAIN
 * 
 * @brief This is the generated driver implementation file for the MAIN driver.
 *
 * @version MAIN Driver Version 1.0.2
 *
 * @version Package Version: 3.1.2
*/

/*
© [2026] Microchip Technology Inc. and its subsidiaries.

    Subject to your compliance with these terms, you may use Microchip 
    software and any derivatives exclusively with Microchip products. 
    You are responsible for complying with 3rd party license terms  
    applicable to your use of 3rd party software (including open source  
    software) that may accompany Microchip software. SOFTWARE IS ?AS IS.? 
    NO WARRANTIES, WHETHER EXPRESS, IMPLIED OR STATUTORY, APPLY TO THIS 
    SOFTWARE, INCLUDING ANY IMPLIED WARRANTIES OF NON-INFRINGEMENT,  
    MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE. IN NO EVENT 
    WILL MICROCHIP BE LIABLE FOR ANY INDIRECT, SPECIAL, PUNITIVE, 
    INCIDENTAL OR CONSEQUENTIAL LOSS, DAMAGE, COST OR EXPENSE OF ANY 
    KIND WHATSOEVER RELATED TO THE SOFTWARE, HOWEVER CAUSED, EVEN IF 
    MICROCHIP HAS BEEN ADVISED OF THE POSSIBILITY OR THE DAMAGES ARE 
    FORESEEABLE. TO THE FULLEST EXTENT ALLOWED BY LAW, MICROCHIP?S 
    TOTAL LIABILITY ON ALL CLAIMS RELATED TO THE SOFTWARE WILL NOT 
    EXCEED AMOUNT OF FEES, IF ANY, YOU PAID DIRECTLY TO MICROCHIP FOR 
    THIS SOFTWARE.
*/
#include "mcc_generated_files/system/system.h"

#include "usb_cdc.h"
#include "usb_cdc_virtual_serial_port.h"

#include "../timer/delay.h"



// USB status variables
    volatile RETURN_CODE_t      usbStatus   = SUCCESS;
    volatile CDC_RETURN_CODE_t  cdcStatus   = CDC_SUCCESS;
    
/*
    Main application
*/
int main(void)
{
    // Data variables
        uint8_t cdcData;  
        uint8_t usartData;
        bool    pending = false;    // byte read but not yet sent back
        
    SYSTEM_Initialize();
        
    // Start USB operations
        usbStatus = USB_Start();   
        
        
    while(1)
    {        
        // Handle USB Transfers
            usbStatus = USBDevice_Handle();
        
        // If USB error detected
        if (SUCCESS != usbStatus)
        {
            while (1)
            {
                LED_Toggle();
                DELAY_milliseconds(100);
            }
        }
        else                      
        {

            // Running CDC Virtual Serial Port handler
                usbStatus = USB_CDCVirtualSerialPortHandler();

            // Loopback: read a byte, write it back.
            // If TX is full, hold the byte and retry next pass (no drops).
                while (1)
                {
                    if (!pending)
                    {
                        if (CDC_SUCCESS != USB_CDCRead(&cdcData))
                        {
                            break;              // nothing received
                        }
                        pending = true;
                    }

                    if (CDC_SUCCESS != USB_CDCWrite(cdcData))
                    {
                        break;                  // TX full, retry next pass
                    }
                    
                    pending = false;
                }            
            
        }        
        
        //LED_Toggle();
        //DELAY_milliseconds(2000);
    }    
}























