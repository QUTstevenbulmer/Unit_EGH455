/**
 * USBCDCVIRTUALSERIALPORT CDC Virtual Serial Port Source File
 * @file usb_cdc_virtual_serial_port.c
 * @ingroup usb_cdc
 * @brief This file contains implementation for a CDC application
 * @version USB Device Stack Driver Version 1.0.0
 */

/*
    (c) 2021 Microchip Technology Inc. and its subsidiaries.

    Subject to your compliance with these terms, you may use Microchip software and any
    derivatives exclusively with Microchip products. It is your responsibility to comply with third party
    license terms applicable to your use of third party software (including open source software) that
    may accompany Microchip software.

    THIS SOFTWARE IS SUPPLIED BY MICROCHIP "AS IS". NO WARRANTIES, WHETHER
    EXPRESS, IMPLIED OR STATUTORY, APPLY TO THIS SOFTWARE, INCLUDING ANY
    IMPLIED WARRANTIES OF NON-INFRINGEMENT, MERCHANTABILITY, AND FITNESS
    FOR A PARTICULAR PURPOSE.

    IN NO EVENT WILL MICROCHIP BE LIABLE FOR ANY INDIRECT, SPECIAL, PUNITIVE,
    INCIDENTAL OR CONSEQUENTIAL LOSS, DAMAGE, COST OR EXPENSE OF ANY KIND
    WHATSOEVER RELATED TO THE SOFTWARE, HOWEVER CAUSED, EVEN IF MICROCHIP
    HAS BEEN ADVISED OF THE POSSIBILITY OR THE DAMAGES ARE FORESEEABLE. TO
    THE FULLEST EXTENT ALLOWED BY LAW, MICROCHIP'S TOTAL LIABILITY ON ALL
    CLAIMS IN ANY WAY RELATED TO THIS SOFTWARE WILL NOT EXCEED THE AMOUNT
    OF FEES, IF ANY, THAT YOU HAVE PAID DIRECTLY TO MICROCHIP FOR THIS
    SOFTWARE.
 */

#include <usb_cdc_virtual_serial_port.h>
#include <usb_cdc.h>
#include <stddef.h>
#include <string.h>
#include <stdbool.h>
#include <usb_config.h>
#include <circular_buffer.h>

// ZLP state
static bool zlpStateTX = true;

// USB Pipes
STATIC USB_PIPE_t CDCTxPipe = {
    .address = USB_CDC_BULK_EP_IN,
    .direction = USB_EP_DIR_IN,
};

STATIC USB_PIPE_t CDCRxPipe = {
    .address = USB_CDC_BULK_EP_OUT,
    .direction = USB_EP_DIR_OUT,
};

// RX Buffer
// SPEED FIX: receive up to CDC_RX_XFER_SIZE bytes per transfer instead of one
// 64-byte packet. The USB hardware then accepts several packets back to back
// within one 1 ms frame (multipacket), instead of NAKing until the next frame.
// A transfer ends on a short packet or when full, so the host must never end a
// write on an exact multiple of 64 bytes (egh455_display.py pads with 0x00).
// Set CDC_RX_XFER_SIZE to 64 to get the original one-packet behaviour back.
#define CDC_RX_XFER_SIZE 1024U  // multiple of 64; > one 525-byte protocol frame
#define CDC_RX_RING_SIZE 1536U  // >= CDC_RX_XFER_SIZE (+ slack)
STATIC uint8_t usbCDCReceiveTempBuffer[CDC_RX_XFER_SIZE] __attribute__((aligned(2)));
STATIC uint8_t usbCDCReceiveArray[CDC_RX_RING_SIZE];
STATIC CIRCULAR_BUFFER_t usbCDCReceiveBuffer = {
    .content = usbCDCReceiveArray,
    .head = 0,
    .tail = 0,
    .maxLength = CDC_RX_RING_SIZE,
};
// TX Buffer
#ifndef USB_CDC_TX_PACKET_SIZE
#define USB_CDC_TX_PACKET_SIZE USB_CDC_RX_PACKET_SIZE // 64 for full-speed bulk
#endif
// FIX: packets are copied out of the circular buffer into this staging
// buffer before sending, so the application can keep calling USB_CDCWrite()
// while an IN transfer is in progress without its data being lost.
STATIC uint8_t usbCDCTransmitTempBuffer[USB_CDC_TX_PACKET_SIZE] __attribute__((aligned(2)));
STATIC uint8_t usbCDCTransmitArray[USB_CDC_TX_BUFFER_SIZE];
STATIC CIRCULAR_BUFFER_t usbCDCTransmitBuffer = {
    .content = usbCDCTransmitArray,
    .head = 0,
    .tail = 0,
    .maxLength = USB_CDC_TX_BUFFER_SIZE,
};

void USB_CDCVirtualSerialPortInitialize(void)
{
    USB_CDCInitialize();
}

RETURN_CODE_t USB_CDCVirtualSerialPortHandler(void)
{
    RETURN_CODE_t status = SUCCESS;

    // Checks if data have been added to transmit buffer
    if (false == CIRCBUF_Empty(&usbCDCTransmitBuffer))
    {
        // Transmits data to host if pipe not busy
        if (false == USB_PipeStatusIsBusy(CDCTxPipe))
        {
            // FIX: move up to one packet out of the circular buffer into the
            // staging buffer. Bytes are removed from the circular buffer here,
            // so anything written while this packet is on the wire stays queued.
            uint16_t length = 0;
            while ((length < USB_CDC_TX_PACKET_SIZE) && (false == CIRCBUF_Empty(&usbCDCTransmitBuffer)))
            {
                (void)CIRCBUF_Dequeue(&usbCDCTransmitBuffer, &usbCDCTransmitTempBuffer[length]);
                length++;
            }

            // Send a ZLP only if this packet is exactly full and nothing
            // follows it, so the host knows the transfer has ended. When more
            // data is queued, the next packet ends the transfer instead.
            zlpStateTX = (USB_CDC_TX_PACKET_SIZE == length) && CIRCBUF_Empty(&usbCDCTransmitBuffer);

            status = USB_TransferWriteStart(CDCTxPipe, usbCDCTransmitTempBuffer, length, zlpStateTX, USB_CDCDataTransmitted);
        }
        else
        {
            // Pipe is busy, retry on next iteration
        }
    }
    else
    {
        // No data to transmit
    }

    // Checks if outgoing data transmitted or not available
    if (SUCCESS == status)
    {
        // Checks if room exist for a whole transfer in the receive buffer
        if (CDC_RX_XFER_SIZE <= CIRCBUF_FreeSpace(&usbCDCReceiveBuffer))
        {
            // Receives data from host if pipe not busy
            if (false == USB_PipeStatusIsBusy(CDCRxPipe))
            {
                status = USB_TransferReadStart(CDCRxPipe, usbCDCReceiveTempBuffer, CDC_RX_XFER_SIZE, false, USB_CDCDataReceived);
            }
            else
            {
                // Pipe is busy, retry on next iteration
            }
        }
        else
        {
            // RX buffer is full, retry on next iteration
        }
    }
    else
    {
        ; // Skips read if write failed
    }

    return status;
}

CDC_RETURN_CODE_t USB_CDCRead(uint8_t *data)
{
    return CIRCBUF_Dequeue(&usbCDCReceiveBuffer, data);
}

// SPEED FIX: copy up to max received bytes into dst in one go (at most two
// memcpy calls). Returns the number of bytes copied, 0 if nothing waiting.
uint16_t USB_CDCReadBlock(uint8_t *dst, uint16_t max)
{
    uint16_t head = usbCDCReceiveBuffer.head;
    uint16_t tail = usbCDCReceiveBuffer.tail;
    uint16_t avail = (head >= tail) ? (uint16_t)(head - tail) : (uint16_t)(CDC_RX_RING_SIZE - tail + head);
    uint16_t n = (avail < max) ? avail : max;
    uint16_t first = (uint16_t)(CDC_RX_RING_SIZE - tail);
    if (first > n)
    {
        first = n;
    }
    memcpy(dst, &usbCDCReceiveArray[tail], first);
    memcpy(&dst[first], usbCDCReceiveArray, (size_t)(n - first));
    tail = (uint16_t)(tail + n);
    if (tail >= CDC_RX_RING_SIZE)
    {
        tail = (uint16_t)(tail - CDC_RX_RING_SIZE);
    }
    usbCDCReceiveBuffer.tail = tail;
    return n;
}

CDC_RETURN_CODE_t USB_CDCWrite(uint8_t data)
{
    return CIRCBUF_Enqueue(&usbCDCTransmitBuffer, data);
}

bool USB_CDCTxBusy(void)
{
    return CIRCBUF_Full(&usbCDCTransmitBuffer) || USB_PipeStatusIsBusy(CDCTxPipe);
}

void USB_CDCDataReceived(USB_PIPE_t pipe, USB_TRANSFER_STATUS_t status, uint16_t bytesTransferred)
{
    (void)(pipe);

    if (USB_PIPE_TRANSFER_OK == status)
    {
        // Echo data back
        //USB_TransferWriteStart(CDCTxPipe, usbCDCReceiveTempBuffer, bytesTransferred, zlpStateTX, NULL);
        // SPEED FIX: copy the whole transfer into the ring with memcpy (at most
        // two pieces) instead of one function call per byte. Room is guaranteed:
        // a read is only started when CDC_RX_XFER_SIZE bytes are free.
        uint16_t head  = usbCDCReceiveBuffer.head;
        uint16_t first = (uint16_t)(CDC_RX_RING_SIZE - head);
        if (first > bytesTransferred)
        {
            first = bytesTransferred;
        }
        memcpy(&usbCDCReceiveArray[head], usbCDCReceiveTempBuffer, first);
        memcpy(usbCDCReceiveArray, &usbCDCReceiveTempBuffer[first], (size_t)(bytesTransferred - first));
        head = (uint16_t)(head + bytesTransferred);
        if (head >= CDC_RX_RING_SIZE)
        {
            head = (uint16_t)(head - CDC_RX_RING_SIZE);
        }
        usbCDCReceiveBuffer.head = head;
    }
    else
    {
        ; // Transfer error, do nothing in callback
    }
}

void USB_CDCDataTransmitted(USB_PIPE_t pipe, USB_TRANSFER_STATUS_t status, uint16_t bytesTransferred)
{
    (void)(pipe);
    (void)(bytesTransferred);

    if (USB_PIPE_TRANSFER_OK == status)
    {
        // FIX: do NOT reset the transmit buffer here. The bytes sent were
        // already dequeued into the staging buffer; anything still in the
        // circular buffer was written during this transfer and goes next.
    }
    else
    {
        ; // Transfer error, do nothing in callback
    }
}