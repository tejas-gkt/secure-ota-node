/* What the core needs to know about flash. Each port and the test simulator
 * provide one of these. */
#ifndef OTA_FLASH_H
#define OTA_FLASH_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool (*read)(void *ctx, uint32_t addr, void *dst, uint32_t n);
    /* addr and n are multiples of 4; the target area has been erased. */
    bool (*write)(void *ctx, uint32_t addr, const void *src, uint32_t n);
    bool (*erase)(void *ctx, uint32_t addr); /* the sector starting at addr */
    void (*kick)(void *ctx);                 /* feed the watchdog; may be NULL */
    void *ctx;

    uint32_t slot_a;      /* the running image                              */
    uint32_t slot_b;      /* downloads, and the fallback after a swap       */
    uint32_t slot_size;   /* a multiple of sector_size                      */
    uint32_t sector_size; /* erase unit inside the slots and scratch        */
    uint32_t scratch;     /* one sector                                     */
    uint32_t state[2];    /* two journal sectors                            */
    uint32_t state_size;
} flash_t;

#endif
