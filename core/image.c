#include "image.h"

#include "monocypher-ed25519.h"
#include "monocypher.h"

_Static_assert(sizeof(image_hdr_t) == IMAGE_HDR_SIZE, "image header layout");
_Static_assert(__builtin_offsetof(image_hdr_t, signature) == IMAGE_SIG_OFFSET, "signature offset");

img_status_t image_check_header(const image_hdr_t *h, const trust_t *t, uint32_t slot_size)
{
    if (h->magic != IMAGE_MAGIC || h->format != 1u || h->header_size != IMAGE_HDR_SIZE ||
        h->flags != 0u || h->size == 0u || h->size > slot_size - IMAGE_HDR_SIZE)
        return IMG_FORMAT;
    if (h->hw_id != t->hw_id) return IMG_HARDWARE;
    for (uint32_t i = 0; i < t->n_keys; i++) {
        if (t->keys[i].id != h->key_id) continue;
        return crypto_ed25519_check(h->signature, t->keys[i].key, (const uint8_t *)h,
                                    IMAGE_SIG_OFFSET) == 0 ? IMG_OK : IMG_SIGNATURE;
    }
    return IMG_KEY;
}

img_status_t image_check_slot(const flash_t *f, uint32_t slot, const trust_t *t, image_hdr_t *h)
{
    if (!f->read(f->ctx, slot, h, sizeof *h)) return IMG_IO;
    const img_status_t s = image_check_header(h, t, f->slot_size);
    if (s != IMG_OK) return s;

    crypto_sha512_ctx ctx;
    uint8_t buf[256], digest[64];
    crypto_sha512_init(&ctx);
    for (uint32_t off = 0; off < h->size;) {
        const uint32_t left = h->size - off, n = left < sizeof buf ? left : (uint32_t)sizeof buf;
        if (!f->read(f->ctx, slot + IMAGE_HDR_SIZE + off, buf, n)) return IMG_IO;
        crypto_sha512_update(&ctx, buf, n);
        off += n;
    }
    crypto_sha512_final(&ctx, digest);
    return crypto_verify64(digest, h->hash) == 0 ? IMG_OK : IMG_HASH;
}
