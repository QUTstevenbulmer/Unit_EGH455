/*
 * w25q.c - Winbond W25Q128JV driver (portable: uses only spi.h)
 *
 * Timeouts are the datasheet maximums: page program 3 ms, 4 KB sector
 * erase 400 ms, 64 KB block erase 2000 ms. Every operation first waits for
 * any earlier operation (e.g. a background erase) to finish.
 */
#include "w25q.h"
#include "spi.h"

#define CMD_WRITE_ENABLE   0x06
#define CMD_READ_STATUS1   0x05
#define CMD_READ_DATA      0x03
#define CMD_PAGE_PROGRAM   0x02
#define CMD_SECTOR_ERASE   0x20
#define CMD_BLOCK_ERASE    0xD8
#define CMD_JEDEC_ID       0x9F
#define CMD_RELEASE_PD     0xAB
#define CMD_ENABLE_RESET   0x66
#define CMD_RESET          0x99

#define SR1_BUSY           0x01
#define SR1_WEL            0x02

#define POLL_US            20
#define TIMEOUT_PROGRAM_US 3000UL
#define TIMEOUT_4K_US      400000UL
#define TIMEOUT_64K_US     2000000UL

static uint32_t jedecId, rawId;
static void   (*idleFn)(void);

void w25q_set_idle(void (*fn)(void)) { idleFn = fn; }
uint32_t w25q_id(void) { return jedecId; }
uint32_t w25q_raw_id(void) { return rawId; }

static void cmd_only(uint8_t c)
{
    spi_select(SPI_DEV_FLASH);
    spi_xfer(c);
    spi_deselect();
}

static void cmd_addr(uint8_t c, uint32_t a)
{
    spi_xfer(c);
    spi_xfer((uint8_t)(a >> 16));
    spi_xfer((uint8_t)(a >> 8));
    spi_xfer((uint8_t)a);
}

static uint8_t status1(void)
{
    spi_select(SPI_DEV_FLASH);
    spi_xfer(CMD_READ_STATUS1);
    uint8_t s = spi_xfer(0xFF);
    spi_deselect();
    return s;
}

bool w25q_busy(void) { return (status1() & SR1_BUSY) != 0; }

/* Wait for BUSY to clear. The time counted excludes idleFn, so the real
   limit is a little longer than max_us, never shorter. */
static uint8_t wait_ready(uint32_t max_us)
{
    uint32_t waited = 0;
    while (status1() & SR1_BUSY) {
        if (waited >= max_us) return W25Q_ERR_TIMEOUT;
        if (idleFn) idleFn();
        spi_delay_us(POLL_US);
        waited += POLL_US;
    }
    return W25Q_OK;
}

static uint8_t write_enable(void)
{
    cmd_only(CMD_WRITE_ENABLE);
    return (status1() & SR1_WEL) ? W25Q_OK : W25Q_ERR_WEL;
}

uint32_t w25q_init(void)
{
    spi_deselect();
    spi_delay_us(10);
    cmd_only(CMD_RELEASE_PD);              /* in case it was left powered down */
    spi_delay_us(30);
    cmd_only(CMD_ENABLE_RESET);            /* software reset: known state */
    cmd_only(CMD_RESET);
    spi_delay_us(50);

    spi_select(SPI_DEV_FLASH);
    spi_xfer(CMD_JEDEC_ID);
    uint32_t id = (uint32_t)spi_xfer(0xFF) << 16;
    id |= (uint32_t)spi_xfer(0xFF) << 8;
    id |= spi_xfer(0xFF);
    spi_deselect();

    rawId = id;
    jedecId = (id == 0 || id == 0xFFFFFFUL) ? 0 : id;   /* bus floating high or shorted low */
    return jedecId;
}

uint8_t w25q_read(uint32_t addr, uint8_t *d, uint16_t n)
{
    if (!jedecId) return W25Q_ERR_ABSENT;
    if (addr + n > W25Q_SIZE) return W25Q_ERR_RANGE;
    uint8_t st = wait_ready(TIMEOUT_64K_US);
    if (st) return st;
    spi_select(SPI_DEV_FLASH);
    cmd_addr(CMD_READ_DATA, addr);
    spi_read(d, n);
    spi_deselect();
    return W25Q_OK;
}

uint8_t w25q_program(uint32_t addr, const uint8_t *d, uint16_t n)
{
    if (!jedecId) return W25Q_ERR_ABSENT;
    if (addr + n > W25Q_SIZE) return W25Q_ERR_RANGE;
    uint8_t st = wait_ready(TIMEOUT_64K_US);
    while (n && !st) {
        /* never cross a 256-byte page: the chip would wrap to the page start */
        uint16_t room = (uint16_t)(W25Q_PAGE - (addr & (W25Q_PAGE - 1)));
        uint16_t k = n < room ? n : room;
        st = write_enable();
        if (st) break;
        spi_select(SPI_DEV_FLASH);
        cmd_addr(CMD_PAGE_PROGRAM, addr);
        spi_write(d, k);
        spi_deselect();                    /* programming starts on CS high */
        st = wait_ready(TIMEOUT_PROGRAM_US);
        addr += k; d += k; n = (uint16_t)(n - k);
    }
    return st;
}

uint8_t w25q_erase_start(uint32_t addr, uint8_t kind)
{
    if (!jedecId) return W25Q_ERR_ABSENT;
    uint32_t size = kind == W25Q_ERASE_64K ? W25Q_BLOCK : W25Q_SECTOR;
    if (addr % size || addr >= W25Q_SIZE) return W25Q_ERR_RANGE;
    uint8_t st = wait_ready(TIMEOUT_64K_US);
    if (st) return st;
    st = write_enable();
    if (st) return st;
    spi_select(SPI_DEV_FLASH);
    cmd_addr(kind == W25Q_ERASE_64K ? CMD_BLOCK_ERASE : CMD_SECTOR_ERASE, addr);
    spi_deselect();
    return W25Q_OK;
}

uint8_t w25q_erase(uint32_t addr, uint8_t kind)
{
    uint8_t st = w25q_erase_start(addr, kind);
    if (st) return st;
    return wait_ready(kind == W25Q_ERASE_64K ? TIMEOUT_64K_US : TIMEOUT_4K_US);
}
