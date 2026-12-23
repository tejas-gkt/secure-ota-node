/* STM32F411CE "Black Pill". Runs from the 16 MHz internal oscillator, so no
 * clock set-up is needed. Register addresses: ST RM0383.
 *
 * Flash: 0x08000000 32K bootloader (sectors 0-1)
 *        0x08008000 16K + 16K journal (sectors 2, 3)
 *        0x08010000 64K free for application data (sector 4)
 *        0x08020000 128K slot A (5), 0x08040000 slot B (6), 0x08060000 scratch (7) */
#include <string.h>

#include "port.h"

#define REG(a) (*(volatile uint32_t *)(a))
#define RCC_AHB1ENR REG(0x40023830u)
#define RCC_APB2ENR REG(0x40023844u)
#define GPIOA 0x40020000u
#define GPIOC 0x40020800u
#define USART1_SR REG(0x40011000u)
#define USART1_DR REG(0x40011004u)
#define USART1_BRR REG(0x40011008u)
#define USART1_CR1 REG(0x4001100Cu)
#define FLASH_KEYR REG(0x40023C04u)
#define FLASH_SR REG(0x40023C0Cu)
#define FLASH_CR REG(0x40023C10u)
#define IWDG_KR REG(0x40003000u)
#define IWDG_PR REG(0x40003004u)
#define IWDG_RLR REG(0x40003008u)

const uint32_t port_cpu_hz = 16000000u;
const uint32_t port_hw_id = 0x00000411u;

#define SR_BUSY (1u << 16)
#define SR_ERRORS 0xF2u /* PGSERR PGPERR PGAERR WRPERR OPERR */
#define CR_PG 1u
#define CR_SER 2u
#define CR_X32 (2u << 8) /* needs a supply of 2.7 V or more */
#define CR_STRT (1u << 16)
#define CR_LOCK (1u << 31)

static void unlock(void)
{
    if (FLASH_CR & CR_LOCK) {
        FLASH_KEYR = 0x45670123u;
        FLASH_KEYR = 0xCDEF89ABu;
    }
    while (FLASH_SR & SR_BUSY) {}
    FLASH_SR = SR_ERRORS | 1u; /* write 1 to clear */
}
static bool finish(void)
{
    __asm volatile("dsb");
    while (FLASH_SR & SR_BUSY) {}
    const bool ok = (FLASH_SR & SR_ERRORS) == 0u;
    FLASH_CR = CR_LOCK;
    return ok;
}

/* Only the areas this project owns: a bug cannot erase the bootloader. */
static bool writable(uint32_t a, uint32_t n)
{
    const uint32_t end = 0x08080000u;
    if (a >= 0x08008000u && a < 0x08010000u) return n <= 0x08010000u - a;
    return a >= 0x08020000u && a < end && n <= end - a;
}
static bool f_read(void *ctx, uint32_t a, void *dst, uint32_t n)
{
    (void)ctx;
    if (a < 0x08000000u || a > 0x08080000u || n > 0x08080000u - a) return false;
    memcpy(dst, (const void *)a, n);
    return true;
}
static bool f_write(void *ctx, uint32_t a, const void *src, uint32_t n)
{
    (void)ctx;
    if (!writable(a, n) || (a | n) & 3u) return false;
    unlock();
    FLASH_CR = CR_X32 | CR_PG;
    for (uint32_t i = 0; i < n; i += 4u) {
        uint32_t v;
        memcpy(&v, (const uint8_t *)src + i, 4);
        REG(a + i) = v;
        __asm volatile("dsb");
        while (FLASH_SR & SR_BUSY) {}
    }
    return finish() && memcmp((const void *)a, src, n) == 0;
}
static bool f_erase(void *ctx, uint32_t a)
{
    (void)ctx;
    uint32_t sector;
    switch (a) {
    case 0x08008000u: sector = 2; break;
    case 0x0800C000u: sector = 3; break;
    case 0x08020000u: sector = 5; break;
    case 0x08040000u: sector = 6; break;
    case 0x08060000u: sector = 7; break;
    default: return false;
    }
    unlock();
    FLASH_CR = CR_X32 | CR_SER | sector << 3;
    FLASH_CR |= CR_STRT; /* the CPU stalls here: it runs from the same bank */
    return finish();
}
static void f_kick(void *ctx) { (void)ctx; port_wdt_kick(); }

const flash_t *port_flash(void)
{
    static const flash_t f = {.read = f_read, .write = f_write, .erase = f_erase, .kick = f_kick,
        .state = {0x08008000u, 0x0800C000u}, .state_size = 0x4000u, .slot_a = 0x08020000u,
        .slot_b = 0x08040000u, .slot_size = 0x20000u, .scratch = 0x08060000u, .sector_size = 0x20000u};
    return &f;
}

void port_init(void)
{
    RCC_AHB1ENR |= 1u | 1u << 2;  /* GPIOA, GPIOC */
    RCC_APB2ENR |= 1u << 4;       /* USART1 */
    (void)RCC_APB2ENR;
    /* PA9 TX, PA10 RX: alternate function 7; pull-up on RX */
    REG(GPIOA + 0x24u) = (REG(GPIOA + 0x24u) & ~0xFF0u) | 0x770u;
    REG(GPIOA + 0x0Cu) = (REG(GPIOA + 0x0Cu) & ~(3u << 20)) | 1u << 20;
    REG(GPIOA + 0x00u) = (REG(GPIOA + 0x00u) & ~(0xFu << 18)) | 0xAu << 18;
    /* PC13 LED, active low */
    REG(GPIOC + 0x18u) = 1u << 13;
    REG(GPIOC + 0x00u) = (REG(GPIOC + 0x00u) & ~(3u << 26)) | 1u << 26;
    USART1_BRR = (port_cpu_hz + 57600u) / 115200u;
    USART1_CR1 = 1u << 13 | 1u << 3 | 1u << 2;
}

void port_putc(uint8_t c)
{
    while (!(USART1_SR & 1u << 7)) {}
    USART1_DR = c;
}
int port_getc(void)
{
    const uint32_t sr = USART1_SR;
    if (sr & 1u << 5) return (int)(USART1_DR & 0xFFu);
    if (sr & 1u << 3) (void)USART1_DR; /* clear an overrun, or reception stops */
    return -1;
}

/* About 16 s nominal, 11 s if the LSI oscillator runs at its fast limit. The
 * longest gap between kicks is erasing and copying one 128 KB sector, which the
 * datasheet times put at a few seconds. */
void port_wdt_start(void)
{
    IWDG_KR = 0xCCCCu;
    IWDG_KR = 0x5555u;
    IWDG_PR = 6;       /* LSI / 256 = 125 Hz */
    IWDG_RLR = 2000;
    IWDG_KR = 0xAAAAu;
}
void port_wdt_kick(void) { IWDG_KR = 0xAAAAu; }
void port_led(bool on) { REG(GPIOC + 0x18u) = on ? 1u << 29 : 1u << 13; }
