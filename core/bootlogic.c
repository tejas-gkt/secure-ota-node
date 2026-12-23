#include "bootlogic.h"

static bool copy_sector(const flash_t *f, uint32_t dst, uint32_t src)
{
    uint32_t buf[64], back[64];
    if (f->kick) f->kick(f->ctx);
    if (!f->erase(f->ctx, dst)) return false;
    for (uint32_t off = 0; off < f->sector_size; off += sizeof buf) {
        if (!f->read(f->ctx, src + off, buf, sizeof buf)) return false;
        bool blank = true;
        for (uint32_t i = 0; i < 64u; i++) blank = blank && buf[i] == 0xFFFFFFFFu;
        if (!blank && !f->write(f->ctx, dst + off, buf, sizeof buf)) return false;
        if (!f->read(f->ctx, dst + off, back, sizeof back)) return false;
        for (uint32_t i = 0; i < 64u; i++)
            if (back[i] != buf[i]) return false;
    }
    return true;
}

/* Exchange the slots through the scratch sector, three copies per sector. Each
 * copy leaves its source intact and is recorded when complete, so after a power
 * cut the interrupted copy is simply repeated. */
static bool swap_slots(journal_t *j)
{
    const flash_t *f = j->f;
    const uint32_t steps = 3u * (f->slot_size / f->sector_size);
    while (j->s.step < steps) {
        const uint32_t off = (j->s.step / 3u) * f->sector_size;
        const uint32_t a = f->slot_a + off, b = f->slot_b + off;
        bool ok;
        switch (j->s.step % 3u) {
        case 0: ok = copy_sector(f, f->scratch, b); break;
        case 1: ok = copy_sector(f, b, a); break;
        default: ok = copy_sector(f, a, f->scratch); break;
        }
        if (!ok) return false;
        j->s.step++;
        if (!journal_save(j)) return false;
    }
    return true;
}

static bool enter(journal_t *j, phase_t p)
{
    j->s.phase = (uint8_t)p;
    j->s.step = 0;
    j->s.attempts = 0;
    return journal_save(j);
}

static bool finish_revert(journal_t *j)
{
    return swap_slots(j) && enter(j, PHASE_IDLE);
}

static bool acceptable(const flash_t *f, uint32_t slot, const trust_t *t, uint32_t floor,
                       image_hdr_t *h)
{
    return image_check_slot(f, slot, t, h) == IMG_OK && h->security_version >= floor;
}

boot_decision_t boot_decide(const flash_t *f, const trust_t *t, image_hdr_t *h)
{
    journal_t j;
    journal_load(&j, f);

    if (j.s.phase == PHASE_PENDING) {
        /* The application checked this image, but the bootloader trusts only
         * itself: check again before giving up the running one. */
        if (acceptable(f, f->slot_b, t, j.s.security_floor, h)) {
            j.s.last_version = h->version;
            if (!enter(&j, PHASE_SWAP)) return BOOT_RECOVERY;
        } else {
            j.s.last_result = LAST_REJECTED;
            if (!enter(&j, PHASE_IDLE)) return BOOT_RECOVERY;
        }
    }
    if (j.s.phase == PHASE_SWAP) {
        if (!swap_slots(&j) || !enter(&j, PHASE_TESTING)) return BOOT_RECOVERY;
    }
    if (j.s.phase == PHASE_REVERT) {
        if (!finish_revert(&j)) return BOOT_RECOVERY;
    }

    const bool a_ok = acceptable(f, f->slot_a, t, j.s.security_floor, h);

    if (j.s.phase == PHASE_TESTING) {
        if (a_ok && j.s.attempts < BOOT_MAX_ATTEMPTS) {
            j.s.attempts++; /* recorded before the jump, so a hang counts */
            return journal_save(&j) ? BOOT_RUN_A : BOOT_RECOVERY;
        }
        j.s.last_result = LAST_REVERTED;
        if (!enter(&j, PHASE_REVERT) || !finish_revert(&j)) return BOOT_RECOVERY;
        return acceptable(f, f->slot_a, t, j.s.security_floor, h) ? BOOT_RUN_A : BOOT_RECOVERY;
    }
    if (a_ok) return BOOT_RUN_A;

    /* The confirmed image is damaged. The previous one may still be in B. */
    if (acceptable(f, f->slot_b, t, j.s.security_floor, h)) {
        if (enter(&j, PHASE_REVERT) && finish_revert(&j) &&
            acceptable(f, f->slot_a, t, j.s.security_floor, h))
            return BOOT_RUN_A;
    }
    return BOOT_RECOVERY;
}

bool boot_confirm(const flash_t *f)
{
    journal_t j;
    journal_load(&j, f);
    if (j.s.phase != PHASE_TESTING) return true; /* nothing to confirm */

    image_hdr_t h; /* verified by the bootloader moments ago */
    if (!f->read(f->ctx, f->slot_a, &h, sizeof h) || h.magic != IMAGE_MAGIC) return false;
    if (h.security_version > j.s.security_floor) j.s.security_floor = h.security_version;
    j.s.last_result = LAST_CONFIRMED;
    j.s.last_version = h.version;
    return enter(&j, PHASE_IDLE);
}
