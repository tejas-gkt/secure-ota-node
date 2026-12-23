#include "service.h"

#include <string.h>

_Static_assert(sizeof(device_info_t) == 56, "info layout");
#define GAP_MS 200u /* silence inside a frame longer than this restarts the parser */

uint16_t service_crc(const uint8_t *p, uint32_t n)
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x1021 : (c << 1));
    }
    return c;
}

void service_init(service_t *s, const flash_t *f, const trust_t *t,
                  void (*send)(void *, const uint8_t *, uint32_t), void *ctx)
{
    memset(s, 0, sizeof *s);
    s->f = f;
    s->t = t;
    s->send = send;
    s->ctx = ctx;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void reply(service_t *s, char type, const void *data, uint32_t n)
{
    uint8_t out[4 + sizeof(device_info_t) + 2];
    out[0] = SVC_SOF;
    out[1] = (uint8_t)type;
    out[2] = (uint8_t)n;
    out[3] = (uint8_t)(n >> 8);
    memcpy(out + 4, data, n);
    const uint16_t c = service_crc(out + 1, n + 3u);
    out[4 + n] = (uint8_t)c;
    out[5 + n] = (uint8_t)(c >> 8);
    s->send(s->ctx, out, n + 6u);
}

static void ack(service_t *s, rx_status_t r)
{
    const uint32_t g = s->rx.got;
    const uint8_t p[5] = {(uint8_t)r, (uint8_t)g, (uint8_t)(g >> 8), (uint8_t)(g >> 16), (uint8_t)(g >> 24)};
    reply(s, 'k', p, sizeof p);
}

static void info(service_t *s)
{
    device_info_t d;
    image_hdr_t h;
    journal_t j;
    memset(&d, 0, sizeof d);
    journal_load(&j, s->f);
    if (s->f->read(s->f->ctx, s->f->slot_a, &h, sizeof h) && h.magic == IMAGE_MAGIC) {
        d.version = h.version;
        d.security_version = h.security_version;
        d.image_size = h.size;
        memcpy(d.hash, h.hash, sizeof d.hash);
    }
    d.security_floor = j.s.security_floor;
    d.phase = j.s.phase;
    d.attempts = j.s.attempts;
    d.last_result = j.s.last_result;
    d.last_version = j.s.last_version;
    reply(s, 'i', &d, sizeof d);
}

static void handle(service_t *s, uint8_t type, const uint8_t *p, uint32_t n)
{
    if (type == 'I' && n == 0u) {
        info(s);
    } else if (type == 'B' && n == 4u) {
        ack(s, rx_begin(&s->rx, s->f, s->t, le32(p)));
    } else if (type == 'D' && n > 4u) {
        const uint32_t off = le32(p);
        /* A repeat of something already stored means our reply was lost: answer
         * again without storing it twice. Anything else out of place is told
         * where to continue. */
        if (off == s->rx.got) ack(s, rx_feed(&s->rx, p + 4, n - 4u));
        else ack(s, s->rx.status);
    } else if (type == 'E' && n == 0u) {
        ack(s, rx_finish(&s->rx));
    } else if (type == 'R' && n == 0u) {
        ack(s, RX_OK);
        s->reset_requested = true;
    }
}

void service_byte(service_t *s, uint8_t b, uint32_t now)
{
    if (s->n > 0u && now - s->last_ms > GAP_MS) s->n = 0;
    s->last_ms = now;
    if (s->n == 0u && b != SVC_SOF) return;
    s->buf[s->n++] = b;
    if (s->n < 4u) return;
    const uint32_t len = s->buf[2] | (uint32_t)s->buf[3] << 8;
    if (len > SVC_MAX_PAYLOAD) {
        s->n = 0;
        return;
    }
    if (s->n < len + 6u) return;
    s->n = 0;
    const uint16_t c = (uint16_t)(s->buf[4 + len] | s->buf[5 + len] << 8);
    if (c == service_crc(s->buf + 1, len + 3u)) handle(s, s->buf[1], s->buf + 4, len);
}
