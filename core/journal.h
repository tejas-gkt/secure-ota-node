/* Boot state that survives a power cut at any moment.
 *
 * Append-only 32-byte records in two sectors; the valid record with the highest
 * sequence number wins. A torn record fails its CRC, so the previous one counts.
 * A sector is erased only while the other one holds the newest record.      */
#ifndef OTA_JOURNAL_H
#define OTA_JOURNAL_H

#include "flash.h"

typedef enum {
    PHASE_IDLE = 0, /* slot A is confirmed                                  */
    PHASE_PENDING,  /* slot B holds a verified update                       */
    PHASE_SWAP,     /* exchanging the slots; step says how far              */
    PHASE_TESTING,  /* new image in A, not confirmed yet; old image in B    */
    PHASE_REVERT    /* exchanging back                                      */
} phase_t;

typedef enum { LAST_NONE = 0, LAST_CONFIRMED, LAST_REVERTED, LAST_REJECTED } last_t;

typedef struct {
    uint32_t magic, seq;
    uint8_t phase, attempts, last_result, zero;
    uint16_t step, zero2;
    uint32_t security_floor; /* images below this never run again */
    uint32_t last_version;   /* what last_result refers to        */
    uint32_t reserved;
    uint32_t crc;
} boot_state_t;

typedef struct {
    const flash_t *f;
    boot_state_t s;
    uint8_t sector;    /* index of the sector in use */
    uint32_t next;     /* offset of the next free record in it */
} journal_t;

bool journal_load(journal_t *j, const flash_t *f); /* false: no valid record, defaults used */
bool journal_save(journal_t *j);                   /* appends j->s, verified by reading back */

#endif
