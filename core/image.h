/* Signed firmware image: a 512-byte header followed by the program.
 *
 * The signature covers the header. The header holds the SHA-512 of the program,
 * so checking both proves the whole image.                                  */
#ifndef OTA_IMAGE_H
#define OTA_IMAGE_H

#include "flash.h"

#define IMAGE_MAGIC 0x4D49544Fu /* "OTIM" */
#define IMAGE_HDR_SIZE 512u     /* keeps the vector table aligned */
#define IMAGE_SIG_OFFSET 448u

typedef struct {
    uint32_t magic;
    uint16_t format;           /* 1 */
    uint16_t header_size;      /* IMAGE_HDR_SIZE */
    uint32_t hw_id;            /* wrong-board protection */
    uint32_t version;          /* major << 24 | minor << 16 | patch */
    uint32_t security_version; /* raised when an old release must never run again */
    uint32_t size;             /* program bytes after the header */
    uint32_t key_id;
    uint32_t flags;            /* 0 */
    uint8_t hash[64];          /* SHA-512 of the program */
    uint8_t reserved[352];     /* signed as well */
    uint8_t signature[64];     /* Ed25519 over the first IMAGE_SIG_OFFSET bytes */
} image_hdr_t;

typedef struct {
    uint32_t id;
    uint8_t key[32];
} public_key_t;

typedef struct {
    const public_key_t *keys;
    uint32_t n_keys;
    uint32_t hw_id;
} trust_t;

typedef enum {
    IMG_OK = 0,
    IMG_IO,
    IMG_FORMAT,    /* not an image, or a size that cannot fit */
    IMG_HARDWARE,  /* for another board */
    IMG_KEY,       /* unknown key */
    IMG_SIGNATURE, /* not signed by us, or altered */
    IMG_HASH       /* program does not match its header */
} img_status_t;

img_status_t image_check_header(const image_hdr_t *h, const trust_t *t, uint32_t slot_size);
/* Header and program. On success *h holds the header. */
img_status_t image_check_slot(const flash_t *f, uint32_t slot, const trust_t *t, image_hdr_t *h);

#endif
