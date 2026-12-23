/* Streaming decoder for delta patches. Uses about 100 bytes of RAM and treats
 * its input as hostile: every offset and length is checked before use.
 *
 * Stream: operations until END. Integers are LEB128.
 *   1 COPY   zigzag(seek) length, then until `length` bytes are produced:
 *            zeros literals <literals bytes>
 *            zeros: bytes taken from the old image unchanged
 *            literals: old byte + patch byte (mod 256)
 *   2 INSERT length <bytes>
 *   0 END                                                                    */
#ifndef OTA_DELTA_H
#define OTA_DELTA_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool (*read_old)(void *ctx, uint32_t off, void *dst, uint32_t n);
    bool (*put)(void *ctx, uint8_t byte);
    void *ctx;
    uint32_t old_size, new_size;

    uint32_t old_pos, produced, left, run, value;
    uint8_t shift, state;
    uint8_t cache[32];
    uint32_t cache_at, cache_n;
} delta_t;

void delta_init(delta_t *d, uint32_t old_size, uint32_t new_size,
                bool (*read_old)(void *, uint32_t, void *, uint32_t),
                bool (*put)(void *, uint8_t), void *ctx);
bool delta_feed(delta_t *d, const uint8_t *p, uint32_t n); /* false: reject the patch */
bool delta_done(const delta_t *d); /* END seen and exactly new_size bytes produced */

#endif
