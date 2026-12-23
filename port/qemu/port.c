/* QEMU "mps2-an385" (Cortex-M3). The machine has no flash, so 512 KB of its RAM
 * play that role, laid out like the STM32F411 and mirrored to the host file
 * flash.bin through semihosting. The file survives resets and restarts of QEMU.
 *
 * Power-cut test: if a file cut_after exists holding a 32-bit number N, the
 * emulator exits halfway through the bootloader's N-th flash operation. */
#include <string.h>

#include "port.h"

#define REG(a) (*(volatile uint32_t *)(a))
#define UART 0x40004000u
#define UART_DATA REG(UART + 0x00u)
#define UART_STATE REG(UART + 0x04u)
#define UART_CTRL REG(UART + 0x08u)
#define UART_BAUD REG(UART + 0x10u)
#define WDT 0x40008000u

#define FLASH_BASE 0x21000000u
#define FLASH_LEN 0x80000u

const uint32_t port_cpu_hz = 25000000u;
const uint32_t port_hw_id = 0x00000385u;

static int file;
static uint32_t cut_after; /* 0: never */

static int semihost(int op, const void *arg)
{
    register int r0 __asm("r0") = op;
    register const void *r1 __asm("r1") = arg;
    __asm volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
}
enum { SYS_OPEN = 1, SYS_CLOSE = 2, SYS_WRITE = 5, SYS_READ = 6, SYS_SEEK = 10, SYS_EXIT = 0x18 };

static bool mirror(uint32_t addr, uint32_t n)
{
    const bool cut = cut_after != 0u && --cut_after == 0u;
    if (cut) n /= 2u;
    const uint32_t seek[2] = {(uint32_t)file, addr - FLASH_BASE};
    const uint32_t wr[3] = {(uint32_t)file, addr, n};
    const bool ok = semihost(SYS_SEEK, seek) == 0 && semihost(SYS_WRITE, wr) == 0;
    if (cut) {
        const uint32_t fd = (uint32_t)file;
        semihost(SYS_CLOSE, &fd);
        semihost(SYS_EXIT, (const void *)0x20026);
    }
    return ok;
}

static bool in_flash(uint32_t a, uint32_t n)
{
    return a >= FLASH_BASE && n <= FLASH_LEN && a - FLASH_BASE <= FLASH_LEN - n;
}
static bool f_read(void *ctx, uint32_t a, void *dst, uint32_t n)
{
    (void)ctx;
    if (!in_flash(a, n)) return false;
    memcpy(dst, (const void *)a, n);
    return true;
}
static bool f_write(void *ctx, uint32_t a, const void *src, uint32_t n)
{
    (void)ctx;
    if (!in_flash(a, n) || (a | n) & 3u) return false;
    for (uint32_t i = 0; i < n; i += 4u) {
        uint32_t v;
        memcpy(&v, (const uint8_t *)src + i, 4);
        REG(a + i) &= v; /* like NOR flash: bits only go from 1 to 0 */
    }
    return mirror(a, n);
}
static uint32_t sector_size(uint32_t a)
{
    const uint32_t o = a - FLASH_BASE;
    return o < 0x10000u ? 0x4000u : o < 0x20000u ? 0x10000u : 0x20000u;
}
static bool f_erase(void *ctx, uint32_t a)
{
    (void)ctx;
    if (!in_flash(a, 4) || (a - FLASH_BASE) % sector_size(a)) return false;
    memset((void *)a, 0xFF, sector_size(a));
    return mirror(a, sector_size(a));
}
static void f_kick(void *ctx) { (void)ctx; port_wdt_kick(); }

const flash_t *port_flash(void)
{
    static const flash_t f = {.read = f_read, .write = f_write, .erase = f_erase, .kick = f_kick,
        .state = {FLASH_BASE + 0x8000u, FLASH_BASE + 0xC000u}, .state_size = 0x4000u,
        .slot_a = FLASH_BASE + 0x20000u, .slot_b = FLASH_BASE + 0x40000u, .slot_size = 0x20000u,
        .scratch = FLASH_BASE + 0x60000u, .sector_size = 0x20000u};
    return &f;
}

void port_init(void)
{
    UART_BAUD = 217; /* 115200 at 25 MHz */
    UART_CTRL = 3;
    static const char name[] = "flash.bin";
    const uint32_t open[3] = {(uint32_t)name, 3 /* r+b */, sizeof name - 1};
    file = semihost(SYS_OPEN, open);
    if (file < 0) {
        print("flash.bin not found in the working directory\r\n");
        semihost(SYS_EXIT, (const void *)0x20023);
        for (;;) {}
    }
}

/* Called by the bootloader only: loads the "flash" from the file. */
void port_load_flash(void);
void port_load_flash(void)
{
    const uint32_t rd[3] = {(uint32_t)file, FLASH_BASE, FLASH_LEN};
    semihost(SYS_READ, rd);
    static const char name[] = "cut_after";
    const uint32_t open[3] = {(uint32_t)name, 1 /* rb */, sizeof name - 1};
    const int f = semihost(SYS_OPEN, open);
    if (f < 0) return;
    const uint32_t rc[3] = {(uint32_t)f, (uint32_t)&cut_after, 4}, fd = (uint32_t)f;
    semihost(SYS_READ, rc);
    semihost(SYS_CLOSE, &fd);
}

void port_putc(uint8_t c)
{
    while (UART_STATE & 1u) {}
    UART_DATA = c;
}
int port_getc(void) { return (UART_STATE & 2u) ? (int)(UART_DATA & 0xFFu) : -1; }

/* First expiry raises NMI, the second resets: about 2 x 1.5 s in all. */
void port_wdt_start(void)
{
    REG(WDT + 0xC00u) = 0x1ACCE551u;
    REG(WDT + 0x00u) = port_cpu_hz + port_cpu_hz / 2u;
    REG(WDT + 0x08u) = 3;
}
void port_wdt_kick(void) { REG(WDT + 0x0Cu) = 1; }
void port_led(bool on) { REG(0x40028000u) = on; }
