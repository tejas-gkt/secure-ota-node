/* Serial update protocol: small frames, each confirmed before the next.
 *
 *   A5 | type | length (2, LE) | payload | CRC-16/CCITT-FALSE (2, LE)
 *
 *   Request                         Reply
 *   'I'                             'i' status_t
 *   'B' total(4)                    'k' result(1) next_offset(4)
 *   'D' offset(4) data(1..256)      'k' result(1) next_offset(4)
 *   'E'                             'k' result(1) next_offset(4)
 *   'R'                             'k', then the device resets
 *
 * The CRC only catches line noise. Security comes from the image signature.  */
#ifndef OTA_SERVICE_H
#define OTA_SERVICE_H

#include "receiver.h"

#define SVC_SOF 0xA5u
#define SVC_MAX_PAYLOAD 260u

typedef struct {
    uint32_t version, security_version, security_floor, image_size;
    uint8_t phase, attempts, last_result, zero;
    uint32_t last_version;
    uint8_t hash[32];
} device_info_t;

typedef struct {
    const flash_t *f;
    const trust_t *t;
    void (*send)(void *ctx, const uint8_t *p, uint32_t n);
    void *ctx;
    receiver_t rx;
    uint8_t buf[4 + SVC_MAX_PAYLOAD + 2];
    uint32_t n;
    uint32_t last_ms;
    bool reset_requested;
} service_t;

void service_init(service_t *s, const flash_t *f, const trust_t *t,
                  void (*send)(void *, const uint8_t *, uint32_t), void *ctx);
void service_byte(service_t *s, uint8_t b, uint32_t now_ms);
uint16_t service_crc(const uint8_t *p, uint32_t n);

#endif
