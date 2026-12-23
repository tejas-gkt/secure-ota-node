#include "receiver.h"

#include <string.h>

#define HEADERS ((uint32_t)sizeof(((receiver_t *)0)->hdr))
_Static_assert(sizeof(pkg_hdr_t) == 48, "package header layout");
_Static_assert(HEADERS == 48 + IMAGE_HDR_SIZE, "no padding between the headers");

static rx_status_t fail(receiver_t *r, rx_status_t s)
{
    r->open = false;
    r->status = s;
    return s;
}

static bool flush(receiver_t *r)
{
    if (r->page_n == 0u) return true;
    uint8_t *b = (uint8_t *)r->page;
    memset(b + r->page_n, 0xFF, sizeof r->page - r->page_n);
    const uint32_t at = r->f->slot_b + IMAGE_HDR_SIZE + r->written - r->page_n;
    const uint32_t n = (r->page_n + 3u) & ~3u;
    r->page_n = 0;
    return r->f->write(r->f->ctx, at, r->page, n);
}

static bool put(void *ctx, uint8_t b)
{
    receiver_t *r = ctx;
    if (r->written >= r->hdr.h.img.size) return false;
    ((uint8_t *)r->page)[r->page_n++] = b;
    r->written++;
    return r->page_n < sizeof r->page || flush(r);
}

static bool read_old(void *ctx, uint32_t off, void *dst, uint32_t n)
{
    const receiver_t *r = ctx;
    return r->f->read(r->f->ctx, r->f->slot_a + IMAGE_HDR_SIZE + off, dst, n);
}

/* Everything that can be refused is refused here, before slot B is erased. */
static rx_status_t check_headers(receiver_t *r)
{
    const pkg_hdr_t *p = &r->hdr.h.pkg;
    const image_hdr_t *h = &r->hdr.h.img;
    if (p->magic != PKG_MAGIC || p->type > PKG_DELTA || p->payload_size != r->total - HEADERS)
        return RX_FORMAT;
    const img_status_t s = image_check_header(h, r->t, r->f->slot_size);
    if (s != IMG_OK) return s == IMG_FORMAT ? RX_FORMAT : RX_UNTRUSTED;

    image_hdr_t cur;
    journal_t j;
    journal_load(&j, r->f);
    if (!r->f->read(r->f->ctx, r->f->slot_a, &cur, sizeof cur)) return RX_FLASH;
    if (h->version <= cur.version || h->security_version < j.s.security_floor) return RX_OLD;
    if (p->type == PKG_DELTA) {
        if (p->base_size != cur.size || memcmp(p->base_hash, cur.hash, sizeof p->base_hash) != 0)
            return RX_BASE;
        delta_init(&r->delta, cur.size, h->size, read_old, put, r);
    } else if (p->payload_size != h->size) {
        return RX_FORMAT;
    }
    for (uint32_t off = 0; off < r->f->slot_size; off += r->f->sector_size) {
        if (r->f->kick) r->f->kick(r->f->ctx);
        if (!r->f->erase(r->f->ctx, r->f->slot_b + off)) return RX_FLASH;
    }
    return RX_OK;
}

rx_status_t rx_begin(receiver_t *r, const flash_t *f, const trust_t *t, uint32_t total)
{
    memset(r, 0, sizeof *r);
    r->f = f;
    r->t = t;
    r->total = total;
    journal_t j;
    journal_load(&j, f);
    if (j.s.phase == PHASE_PENDING) {
        /* Slot B is about to change, so it must stop being a candidate first. */
        j.s.phase = PHASE_IDLE;
        if (!journal_save(&j)) return fail(r, RX_FLASH);
    }
    if (j.s.phase != PHASE_IDLE) return fail(r, RX_BUSY);
    if (total <= HEADERS || total > f->slot_size + HEADERS) return fail(r, RX_SIZE);
    r->open = true;
    return RX_OK;
}

rx_status_t rx_feed(receiver_t *r, const uint8_t *p, uint32_t n)
{
    if (!r->open) return r->status != RX_OK ? r->status : RX_STATE;
    if (n > r->total - r->got) return fail(r, RX_SIZE);
    if (r->got < HEADERS) {
        const uint32_t want = HEADERS - r->got, k = n < want ? n : want;
        memcpy(r->hdr.raw + r->got, p, k);
        r->got += k;
        p += k;
        n -= k;
        if (r->got == HEADERS) {
            const rx_status_t s = check_headers(r);
            if (s != RX_OK) return fail(r, s);
            r->headers_done = true;
        }
    }
    if (n == 0u) return RX_OK;
    r->got += n;
    if (r->hdr.h.pkg.type == PKG_DELTA)
        return delta_feed(&r->delta, p, n) ? RX_OK : fail(r, RX_PATCH);
    while (n--)
        if (!put(r, *p++)) return fail(r, RX_FLASH);
    return RX_OK;
}

rx_status_t rx_finish(receiver_t *r)
{
    if (r->installed) return RX_OK; /* asked twice because the reply was lost */
    if (!r->open) return r->status != RX_OK ? r->status : RX_STATE;
    if (r->got != r->total || !r->headers_done) return fail(r, RX_SIZE);
    if (r->hdr.h.pkg.type == PKG_DELTA && !delta_done(&r->delta)) return fail(r, RX_PATCH);
    if (r->written != r->hdr.h.img.size) return fail(r, RX_SIZE);
    if (!flush(r)) return fail(r, RX_FLASH);
    /* The header goes in last: until then slot B cannot pass as an image. */
    if (!r->f->write(r->f->ctx, r->f->slot_b, &r->hdr.h.img, IMAGE_HDR_SIZE)) return fail(r, RX_FLASH);

    image_hdr_t h;
    if (image_check_slot(r->f, r->f->slot_b, r->t, &h) != IMG_OK) return fail(r, RX_HASH);
    journal_t j;
    journal_load(&j, r->f);
    j.s.phase = PHASE_PENDING;
    j.s.last_version = h.version;
    if (!journal_save(&j)) return fail(r, RX_FLASH);
    r->open = false;
    r->installed = true;
    return RX_OK;
}
