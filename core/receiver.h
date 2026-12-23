/* Installs an update package into slot B while the application keeps running.
 *
 * Package: pkg_hdr_t, then the signed image header, then the program itself
 * (full) or a delta patch against the program in slot A.                     */
#ifndef OTA_RECEIVER_H
#define OTA_RECEIVER_H

#include "delta.h"
#include "image.h"
#include "journal.h"

#define PKG_MAGIC 0x5041544Fu /* "OTAP" */
enum { PKG_FULL = 0, PKG_DELTA = 1 };

typedef struct {
    uint32_t magic;
    uint32_t type;
    uint32_t payload_size;
    uint32_t base_size;    /* delta: size of the program it applies to */
    uint8_t base_hash[32]; /* delta: first half of that program's SHA-512 */
} pkg_hdr_t;

typedef enum {
    RX_OK = 0,
    RX_BUSY,       /* running image not confirmed: slot B is the only way back */
    RX_SIZE,
    RX_FORMAT,
    RX_UNTRUSTED,  /* signature, key or hardware check failed */
    RX_OLD,        /* not newer than the running image, or below the floor */
    RX_BASE,       /* delta made for a different image */
    RX_PATCH,      /* malformed patch */
    RX_FLASH,
    RX_HASH,       /* result does not match the signed hash */
    RX_STATE       /* called in the wrong order, or after an error */
} rx_status_t;

typedef struct {
    const flash_t *f;
    const trust_t *t;
    uint32_t total, got;
    union {
        struct { pkg_hdr_t pkg; image_hdr_t img; } h;
        uint8_t raw[sizeof(pkg_hdr_t) + sizeof(image_hdr_t)];
    } hdr;
    uint32_t written;    /* program bytes put into slot B */
    uint32_t page[64];
    uint32_t page_n;
    delta_t delta;
    rx_status_t status;
    bool open, headers_done, installed;
} receiver_t;

rx_status_t rx_begin(receiver_t *r, const flash_t *f, const trust_t *t, uint32_t total);
rx_status_t rx_feed(receiver_t *r, const uint8_t *p, uint32_t n);
/* Verifies slot B and marks it for installation at the next reset. */
rx_status_t rx_finish(receiver_t *r);

#endif
