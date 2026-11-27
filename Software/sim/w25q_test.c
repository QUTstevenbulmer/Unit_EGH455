/*
 * w25q_test.c - unit test of the W25Q128 driver against the strict model.
 * gcc -I../firmware w25q_test.c spi_sim.c ../firmware/w25q.c -o w25q_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "w25q.h"
#include "spi.h"

extern uint8_t *simFlash;
extern unsigned long simFlashPrograms, simFlashErases, simFlashIgnored;
static int fails, idleCalls;
static void idle(void) { idleCalls++; }

#define CHECK(name, cond) do { int ok_ = (cond); printf("  %s %s\n", ok_ ? "OK  " : "FAIL", name); if (!ok_) fails++; } while (0)

int main(void)
{
    static uint8_t buf[70000], rd[70000];
    srand(7);
    spi_init();
    w25q_set_idle(idle);

    CHECK("init returns EF4018", w25q_init() == 0xEF4018);

    /* unaligned write crossing several pages */
    for (int i = 0; i < 1000; i++) buf[i] = (uint8_t)rand();
    CHECK("program 1000 B at 0x1F3 (crosses 5 pages)", w25q_program(0x1F3, buf, 1000) == W25Q_OK);
    CHECK("read back matches", w25q_read(0x1F3, rd, 1000) == W25Q_OK && !memcmp(buf, rd, 1000));
    CHECK("bytes around it untouched", simFlash[0x1F2] == 0xFF && simFlash[0x1F3 + 1000] == 0xFF);
    CHECK("5 page programs used", simFlashPrograms == 5);
    CHECK("idle hook called while busy", idleCalls > 0);

    /* erase 4K then 64K */
    w25q_program(0x1000, (const uint8_t *)"sector-one-data!", 16);
    CHECK("erase 4K sector 0", w25q_erase(0, W25Q_ERASE_4K) == W25Q_OK);
    CHECK("sector 0 erased, sector 1 intact", simFlash[0x1F3] == 0xFF && simFlash[0xFFF] == 0xFF &&
          !memcmp(simFlash + 0x1000, "sector-one-data!", 16));
    CHECK("misaligned erase rejected", w25q_erase(0x1000 + 8, W25Q_ERASE_4K) == W25Q_ERR_RANGE);
    CHECK("erase 64K block 0", w25q_erase(0, W25Q_ERASE_64K) == W25Q_OK);
    int clean = 1; for (long i = 0; i < 65536; i++) if (simFlash[i] != 0xFF) clean = 0;
    CHECK("block all 0xFF", clean);

    /* full 64K random write in odd chunk sizes, then verify */
    for (long i = 0; i < 65536; i++) buf[i] = (uint8_t)rand();
    int ok = 1;
    for (uint32_t a = 0; a < 65536 && ok; ) {
        uint16_t k = (uint16_t)(1 + rand() % 508);
        if (a + k > 65536) k = (uint16_t)(65536 - a);
        ok = w25q_program(0x20000 + a, buf + a, k) == W25Q_OK;
        a += k;
    }
    CHECK("64 KB in random chunks programmed", ok);
    CHECK("64 KB verified", w25q_read(0x20000, rd, 65535) == W25Q_OK && !memcmp(buf, rd, 65535));

    /* background erase then immediate read must wait */
    w25q_erase_start(0x20000, W25Q_ERASE_64K);
    CHECK("busy after erase_start", w25q_busy());
    CHECK("read waits for erase, returns 0xFF", w25q_read(0x20000, rd, 16) == W25Q_OK && rd[0] == 0xFF && rd[15] == 0xFF);

    CHECK("range check at end of chip", w25q_read(W25Q_SIZE - 4, rd, 8) == W25Q_ERR_RANGE);
    CHECK("last 4 bytes programmable", w25q_program(W25Q_SIZE - 4, (const uint8_t *)"\x01\x02\x03\x04", 4) == W25Q_OK &&
          w25q_read(W25Q_SIZE - 4, rd, 4) == W25Q_OK && !memcmp(rd, "\x01\x02\x03\x04", 4));
    CHECK("no command ever sent while busy", simFlashIgnored == 0);

    printf("\n  %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
