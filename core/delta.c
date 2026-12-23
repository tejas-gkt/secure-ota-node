#include "delta.h"

#include <string.h>

enum { S_OP, S_SEEK, S_LEN, S_ZEROS, S_LITS, S_LIT_DATA, S_INS_LEN, S_INS_DATA, S_END, S_BAD };

void delta_init(delta_t *d, uint32_t old_size, uint32_t new_size,
                bool (*read_old)(void *, uint32_t, void *, uint32_t),
                bool (*put)(void *, uint8_t), void *ctx)
{
    memset(d, 0, sizeof *d);
    d->old_size = old_size;
    d->new_size = new_size;
    d->read_old = read_old;
    d->put = put;
    d->ctx = ctx;
}

static bool emit(delta_t *d, uint8_t b)
{
    if (d->produced >= d->new_size) return false;
    d->produced++;
    return d->put(d->ctx, b);
}

static bool emit_old(delta_t *d, uint8_t add)
{
    if (d->old_pos >= d->old_size) return false;
    if (d->old_pos - d->cache_at >= d->cache_n) { /* also true below cache_at: it wraps */
        const uint32_t left = d->old_size - d->old_pos;
        d->cache_at = d->old_pos;
        d->cache_n = left < sizeof d->cache ? left : (uint32_t)sizeof d->cache;
        if (!d->read_old(d->ctx, d->cache_at, d->cache, d->cache_n)) return false;
    }
    const uint8_t b = d->cache[d->old_pos - d->cache_at];
    d->old_pos++;
    return emit(d, (uint8_t)(b + add));
}

/* 1 = number complete, 0 = more bytes needed, -1 = does not fit in 32 bits. */
static int varint(delta_t *d, uint8_t b)
{
    if (d->shift == 0u) d->value = 0;
    if (d->shift > 28u || (d->shift == 28u && (b & 0x7Fu) > 0x0Fu)) return -1;
    d->value |= (uint32_t)(b & 0x7Fu) << d->shift;
    d->shift = (uint8_t)(d->shift + 7u);
    if (b & 0x80u) return 0;
    d->shift = 0;
    return 1;
}

static bool number(delta_t *d)
{
    const uint32_t v = d->value;
    switch (d->state) {
    case S_SEEK: {
        /* zigzag; modular arithmetic, then a range check */
        const uint32_t pos = d->old_pos + ((v >> 1) ^ (0u - (v & 1u)));
        if (pos > d->old_size) return false;
        d->old_pos = pos;
        d->state = S_LEN;
        return true;
    }
    case S_LEN:
        if (v == 0u || v > d->old_size - d->old_pos || v > d->new_size - d->produced) return false;
        d->left = v;
        d->state = S_ZEROS;
        return true;
    case S_ZEROS:
        if (v > d->left) return false;
        d->left -= v;
        d->run = v; /* remembered to refuse an empty pair */
        for (uint32_t i = 0; i < v; i++)
            if (!emit_old(d, 0)) return false;
        d->state = S_LITS;
        return true;
    case S_LITS:
        if (v > d->left || (v == 0u && d->run == 0u)) return false;
        d->left -= v;
        d->run = v;
        d->state = v ? S_LIT_DATA : d->left ? S_ZEROS : S_OP;
        return true;
    case S_INS_LEN:
        if (v == 0u || v > d->new_size - d->produced) return false;
        d->run = v;
        d->state = S_INS_DATA;
        return true;
    default: return false;
    }
}

static bool step(delta_t *d, uint8_t b)
{
    switch (d->state) {
    case S_OP:
        if (b > 2u) return false;
        d->state = b == 1u ? S_SEEK : b == 2u ? S_INS_LEN : S_END;
        return true;
    case S_LIT_DATA:
        if (!emit_old(d, b)) return false;
        if (--d->run == 0u) d->state = d->left ? S_ZEROS : S_OP;
        return true;
    case S_INS_DATA:
        if (!emit(d, b)) return false;
        if (--d->run == 0u) d->state = S_OP;
        return true;
    case S_END:
    case S_BAD: return false;
    default: {
        const int r = varint(d, b);
        return r == 0 || (r > 0 && number(d));
    }
    }
}

bool delta_feed(delta_t *d, const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (!step(d, p[i])) {
            d->state = S_BAD;
            return false;
        }
    }
    return true;
}

bool delta_done(const delta_t *d) { return d->state == S_END && d->produced == d->new_size; }
