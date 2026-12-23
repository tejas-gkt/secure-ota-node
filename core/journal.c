#include "journal.h"

#include <string.h>

#define J_MAGIC 0x314A544Fu /* "OTJ1" */
#define REC ((uint32_t)sizeof(boot_state_t))
_Static_assert(sizeof(boot_state_t) == 32, "journal record layout");

static uint32_t crc32(const void *data, uint32_t n)
{
    const uint8_t *p = data;
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static bool valid(const boot_state_t *r)
{
    return r->magic == J_MAGIC && r->phase <= PHASE_REVERT && r->crc == crc32(r, REC - 4u);
}

static bool erased(const boot_state_t *r)
{
    const uint8_t *p = (const uint8_t *)r;
    for (uint32_t i = 0; i < REC; i++)
        if (p[i] != 0xFFu) return false;
    return true;
}

bool journal_load(journal_t *j, const flash_t *f)
{
    uint32_t end[2] = {0, 0}; /* first offset after the last used record */
    bool found = false;
    memset(j, 0, sizeof *j);
    j->f = f;
    for (uint8_t k = 0; k < 2; k++) {
        for (uint32_t off = 0; off + REC <= f->state_size; off += REC) {
            boot_state_t r;
            /* An unreadable record counts as used, so it is never written over. */
            const bool ok = f->read(f->ctx, f->state[k] + off, &r, REC);
            if (ok && erased(&r)) continue;
            end[k] = off + REC;
            /* Signed difference: the order survives a counter wrap. */
            if (ok && valid(&r) && (!found || (int32_t)(r.seq - j->s.seq) > 0)) {
                j->s = r;
                j->sector = k;
                found = true;
            }
        }
    }
    j->next = end[j->sector];
    return found;
}

static bool append(journal_t *j, uint8_t sector, uint32_t off)
{
    const flash_t *f = j->f;
    boot_state_t back;
    return f->write(f->ctx, f->state[sector] + off, &j->s, REC) &&
           f->read(f->ctx, f->state[sector] + off, &back, REC) && memcmp(&back, &j->s, REC) == 0;
}

bool journal_save(journal_t *j)
{
    const flash_t *f = j->f;
    j->s.magic = J_MAGIC;
    j->s.seq++;
    j->s.crc = crc32(&j->s, REC - 4u);

    while (j->next + REC <= f->state_size) {
        const uint32_t off = j->next;
        j->next += REC;
        if (append(j, j->sector, off)) return true; /* else a bad cell: next one */
    }
    const uint8_t other = j->sector ^ 1u;
    if (!f->erase(f->ctx, f->state[other]) || !append(j, other, 0)) return false;
    j->sector = other;
    j->next = REC;
    return true;
}
