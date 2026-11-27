/*
 * w25q.h - Winbond W25Q128JV (16 MB SPI NOR flash) driver
 */
#ifndef W25Q_H
#define W25Q_H

#include <stdint.h>
#include <stdbool.h>

#define W25Q_SIZE        (16UL * 1024 * 1024)
#define W25Q_PAGE        256U
#define W25Q_SECTOR      4096UL
#define W25Q_BLOCK       65536UL

/* return codes */
#define W25Q_OK          0
#define W25Q_ERR_TIMEOUT 1      /* busy longer than the datasheet maximum */
#define W25Q_ERR_WEL     2      /* write-enable did not latch (protected or absent) */
#define W25Q_ERR_RANGE   3      /* address past the end, or misaligned erase */
#define W25Q_ERR_ABSENT  4      /* no flash found at init */

#define W25Q_ERASE_4K    0
#define W25Q_ERASE_64K   1

/* Probe the chip. Returns the JEDEC ID (0xEF4018 for the W25Q128JV), or 0. */
uint32_t w25q_init(void);
uint32_t w25q_id(void);         /* valid ID, or 0 if no chip answered */
uint32_t w25q_raw_id(void);     /* exactly what was read (000000 = MISO low, FFFFFF = no answer) */

/* Called repeatedly while waiting for a program or erase to finish.
   The board passes its USB service routine so the host is never starved. */
void     w25q_set_idle(void (*fn)(void));

uint8_t  w25q_read(uint32_t addr, uint8_t *d, uint16_t n);
uint8_t  w25q_program(uint32_t addr, const uint8_t *d, uint16_t n);  /* any alignment; splits at pages */
uint8_t  w25q_erase(uint32_t addr, uint8_t kind);                    /* waits until done */

/* Non-blocking erase for background pre-erase: start it, then poll. */
uint8_t  w25q_erase_start(uint32_t addr, uint8_t kind);
bool     w25q_busy(void);

#endif
