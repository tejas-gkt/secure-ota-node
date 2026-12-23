/* What the bootloader does at every reset, and what the application may ask. */
#ifndef OTA_BOOTLOGIC_H
#define OTA_BOOTLOGIC_H

#include "image.h"
#include "journal.h"

#define BOOT_MAX_ATTEMPTS 3u /* starts an unconfirmed image gets */

typedef enum {
    BOOT_RUN_A = 0, /* slot A is verified: jump to it */
    BOOT_RECOVERY   /* no trustworthy image: do not run anything */
} boot_decision_t;

/* Finishes or starts a swap, counts attempts, reverts, verifies. *h is the
 * header of the image to run. */
boot_decision_t boot_decide(const flash_t *f, const trust_t *t, image_hdr_t *h);

/* Application side. Confirming makes the running image permanent and raises the
 * security floor. Call it only after a self-test passed. */
bool boot_confirm(const flash_t *f);

#endif
