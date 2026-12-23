/* NOR flash in RAM that behaves badly on purpose.
 *
 * Programming works on 32-bit words and only clears bits; programming a word
 * that is not erased is a test failure. Power can be cut at any chosen unit of
 * work: an interrupted word has only some of its bits programmed, and an
 * interrupted erase leaves a mix of old, erased and random bytes.          */
#ifndef SIM_FLASH_H
#define SIM_FLASH_H
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "flash.h"

enum { SEC = 1024, SLOT = 4 * SEC, ST = 256, FLASH_SIZE = 2 * ST + 2 * SLOT + SEC };
static uint8_t cells[FLASH_SIZE];
static long units, cut_at; /* cut_at < 0: power is stable */
static jmp_buf power_lost;
static uint32_t sim_rng = 1;
static uint32_t rnd(void) { sim_rng = sim_rng * 1664525u + 1013904223u; return sim_rng >> 8; }

static bool sim_read(void *c, uint32_t a, void *d, uint32_t n)
{
    (void)c;
    if (a > FLASH_SIZE || n > FLASH_SIZE - a) { CHECK(!"read out of range"); return false; }
    memcpy(d, cells + a, n);
    return true;
}
static bool sim_write(void *c, uint32_t a, const void *src, uint32_t n)
{
    (void)c;
    if (a % 4 || n % 4 || a > FLASH_SIZE || n > FLASH_SIZE - a) { CHECK(!"bad write"); return false; }
    for (uint32_t i = 0; i < n; i += 4) {
        uint32_t old, v;
        memcpy(&old, cells + a + i, 4);
        memcpy(&v, (const uint8_t *)src + i, 4);
        if (old != 0xFFFFFFFFu) CHECK(!"programmed a word that was not erased");
        if (cut_at >= 0 && units++ == cut_at) {
            v |= rnd() ^ (rnd() << 16); /* some bits did not make it */
            v &= old;
            memcpy(cells + a + i, &v, 4);
            longjmp(power_lost, 1);
        }
        v &= old;
        memcpy(cells + a + i, &v, 4);
    }
    return true;
}
static uint32_t sector_len(uint32_t a) { return a < 2 * ST ? ST : SEC; }
static bool sim_erase(void *c, uint32_t a)
{
    (void)c;
    const uint32_t n = sector_len(a);
    if (a >= FLASH_SIZE || (a < 2 * ST ? a % ST : (a - 2 * ST) % SEC)) { CHECK(!"bad erase"); return false; }
    for (int part = 0; part < 4; part++) /* four chances to be interrupted */
        if (cut_at >= 0 && units++ == cut_at) {
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t r = rnd() % 4;
                if ((int)r < part) cells[a + i] = 0xFF; else if (r == 3) cells[a + i] = (uint8_t)rnd();
            }
            longjmp(power_lost, 1);
        }
    memset(cells + a, 0xFF, n);
    return true;
}
static const flash_t SIM = {.read = sim_read, .write = sim_write, .erase = sim_erase,
    .state = {0, ST}, .state_size = ST, .slot_a = 2 * ST, .slot_b = 2 * ST + SLOT, .slot_size = SLOT,
    .scratch = 2 * ST + 2 * SLOT, .sector_size = SEC};
#endif
