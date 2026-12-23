#include "bootlogic.h"
#include "monocypher-ed25519.h"
#include "service.h"
#include "sim_flash.h"

/* ---- building signed images and packages ---- */
enum { HW = 0x411, PROG = 3 * SEC + 200 };
static uint8_t secret[64], other_secret[64];
static public_key_t keys[1];
static trust_t trust = {keys, 1, HW};
typedef struct { image_hdr_t h; uint8_t prog[SLOT - IMAGE_HDR_SIZE]; } image_t;

static void make_keys(void)
{
    uint8_t seed[32], pub[32];
    memset(seed, 7, 32); keys[0].id = 1; crypto_ed25519_key_pair(secret, keys[0].key, seed);
    memset(seed, 9, 32); crypto_ed25519_key_pair(other_secret, pub, seed);
}
static void sign(image_t *im, const uint8_t *sk) { crypto_ed25519_sign(im->h.signature, sk, (uint8_t *)&im->h, IMAGE_SIG_OFFSET); }
static image_t *make_image(uint32_t version, uint32_t sec, uint32_t size)
{
    static image_t pool[8]; static int next; image_t *im = &pool[next++ % 8];
    memset(im, 0, sizeof *im);
    for (uint32_t i = 0; i < size; i++) im->prog[i] = (uint8_t)((i * 31 + (i >> 5) * version) ^ (i % 97 == 0 ? version : 0));
    im->h = (image_hdr_t){.magic = IMAGE_MAGIC, .format = 1, .header_size = IMAGE_HDR_SIZE, .hw_id = HW,
                          .version = version, .security_version = sec, .size = size, .key_id = 1};
    crypto_sha512(im->h.hash, im->prog, size);
    sign(im, secret);
    return im;
}
static uint8_t pkg[sizeof(pkg_hdr_t) + SLOT + 64];
static uint32_t make_full(const image_t *im)
{
    const pkg_hdr_t p = {.magic = PKG_MAGIC, .type = PKG_FULL, .payload_size = im->h.size};
    memcpy(pkg, &p, sizeof p); memcpy(pkg + 48, &im->h, 512); memcpy(pkg + 560, im->prog, im->h.size);
    return 560 + im->h.size;
}
static uint32_t varint_put(uint8_t *p, uint32_t v) { uint32_t n = 0; while (v > 127) { p[n++] = (uint8_t)(v | 128); v >>= 7; } p[n++] = (uint8_t)v; return n; }
/* Smallest useful patch: one COPY over the common length with byte differences. */
static uint32_t make_delta(const image_t *old, const image_t *im)
{
    static uint8_t tmp[3 * SLOT]; uint8_t *q = tmp; const uint32_t n = im->h.size;
    *q++ = 1; *q++ = 0; q += varint_put(q, n);
    for (uint32_t i = 0; i < n;) {
        uint32_t z = i; while (z < n && old->prog[z] == im->prog[z]) z++;
        uint32_t l = z; while (l < n && old->prog[l] != im->prog[l]) l++;
        q += varint_put(q, z - i); q += varint_put(q, l - z);
        for (uint32_t k = z; k < l; k++) *q++ = (uint8_t)(im->prog[k] - old->prog[k]);
        i = l;
    }
    *q++ = 0;
    pkg_hdr_t p = {.magic = PKG_MAGIC, .type = PKG_DELTA, .payload_size = (uint32_t)(q - tmp), .base_size = old->h.size};
    memcpy(p.base_hash, old->h.hash, 32); CHECK(p.payload_size + 560 <= sizeof pkg);
    memcpy(pkg, &p, 48); memcpy(pkg + 48, &im->h, 512); memcpy(pkg + 560, tmp, p.payload_size);
    return 560 + p.payload_size;
}

/* ---- the device ---- */
static void provision(const image_t *im) { memset(cells, 0xFF, sizeof cells); memcpy(cells + SIM.slot_a, im, IMAGE_HDR_SIZE + im->h.size); cut_at = -1; }
static receiver_t R;
static rx_status_t install(uint32_t n, uint32_t chunk)
{
    rx_status_t s = rx_begin(&R, &SIM, &trust, n);
    for (uint32_t i = 0; s == RX_OK && i < n; i += chunk) s = rx_feed(&R, pkg + i, n - i < chunk ? n - i : chunk);
    return s == RX_OK ? rx_finish(&R) : s;
}
static uint32_t boot(void) /* version that runs, 0 = recovery */
{
    image_hdr_t h; return boot_decide(&SIM, &trust, &h) == BOOT_RUN_A ? h.version : 0;
}
static boot_state_t state(void) { journal_t j; journal_load(&j, &SIM); return j.s; }

static void test_update_and_confirm(void)
{
    image_t *v1 = make_image(1, 1, PROG), *v2 = make_image(2, 2, PROG + 57);
    provision(v1); CHECK(boot() == 1); CHECK(install(make_full(v2), 77) == RX_OK);
    CHECK(rx_finish(&R) == RX_OK); /* repeated END */
    CHECK(boot() == 2); CHECK(state().phase == PHASE_TESTING && state().security_floor == 0);
    CHECK(boot_confirm(&SIM)); CHECK(boot() == 2 && boot() == 2 && boot() == 2 && boot() == 2);
    CHECK(state().security_floor == 2 && state().last_result == LAST_CONFIRMED);
}
static void test_unconfirmed_reverts(void)
{
    image_t *v1 = make_image(1, 1, PROG); provision(v1);
    CHECK(install(make_delta(v1, make_image(2, 2, PROG)), 1) == RX_OK);
    for (int i = 0; i < (int)BOOT_MAX_ATTEMPTS; i++) CHECK(boot() == 2);
    CHECK(boot() == 1); CHECK(state().last_result == LAST_REVERTED && state().last_version == 2);
    CHECK(state().phase == PHASE_IDLE && state().security_floor == 0); CHECK(boot() == 1);
    CHECK(install(make_full(make_image(3, 2, PROG)), 256) == RX_OK); CHECK(boot() == 3); /* can try again */
}
static void test_refusals(void)
{
    image_t *v5 = make_image(5, 3, PROG); provision(v5); CHECK(boot() == 5);
    uint8_t before[FLASH_SIZE]; memcpy(before, cells, sizeof cells);
    image_t *x;
    #define REFUSED(n, why) CHECK(install(n, 200) == (why))
    x = make_image(6, 3, PROG); sign(x, other_secret); REFUSED(make_full(x), RX_UNTRUSTED);
    x = make_image(6, 3, PROG); x->h.version = 9; REFUSED(make_full(x), RX_UNTRUSTED); /* edited header */
    x = make_image(6, 3, PROG); x->h.key_id = 2; sign(x, secret); REFUSED(make_full(x), RX_UNTRUSTED);
    x = make_image(6, 3, PROG); x->h.hw_id = 1; sign(x, secret); REFUSED(make_full(x), RX_UNTRUSTED);
    x = make_image(6, 3, PROG); { const uint32_t n = make_full(x); x->h.size = 0xFFFFFF00u; sign(x, secret); memcpy(pkg + 48, &x->h, 512); REFUSED(n, RX_FORMAT); }
    REFUSED(make_full(make_image(5, 3, PROG)), RX_OLD);
    REFUSED(make_full(make_image(4, 9, PROG)), RX_OLD);
    REFUSED(make_delta(make_image(3, 3, PROG), make_image(6, 3, PROG)), RX_BASE);
    CHECK(!memcmp(before, cells, sizeof cells)); /* all refused before touching flash */
    x = make_image(6, 3, PROG); uint32_t n = make_full(x); pkg[1000] ^= 1; REFUSED(n, RX_HASH); CHECK(boot() == 5);
    n = make_full(x); CHECK(rx_begin(&R, &SIM, &trust, n) == RX_OK); CHECK(rx_feed(&R, pkg, 900) == RX_OK);
    CHECK(rx_finish(&R) == RX_SIZE); CHECK(rx_feed(&R, pkg, 1) == RX_SIZE);
    CHECK(rx_begin(&R, &SIM, &trust, 100) == RX_SIZE); CHECK(rx_begin(&R, &SIM, &trust, 0xFFFFFFFFu) == RX_SIZE);
    CHECK(boot() == 5);
}
static void test_anti_rollback(void)
{
    image_t *v1 = make_image(1, 1, PROG); provision(v1); CHECK(install(make_full(make_image(2, 5, PROG)), 256) == RX_OK);
    CHECK(boot() == 2); CHECK(boot_confirm(&SIM));
    CHECK(install(make_full(make_image(3, 4, PROG)), 256) == RX_OLD); /* newer number, revoked security level */
    /* An attacker writes the old signed image straight into slot A: refused. */
    memset(cells + SIM.slot_a, 0xFF, SLOT); memcpy(cells + SIM.slot_a, v1, IMAGE_HDR_SIZE + PROG);
    memset(cells + SIM.slot_b, 0xFF, SLOT); CHECK(boot() == 0);
}
static void test_tampering_with_flash(void)
{
    image_t *v1 = make_image(1, 1, PROG), *v2 = make_image(2, 1, PROG); provision(v1);
    cells[SIM.slot_a + 700] ^= 0x10; CHECK(boot() == 0); /* nothing to fall back on */
    provision(v1); CHECK(install(make_full(v2), 256) == RX_OK); cells[SIM.slot_b + 700] ^= 1;
    CHECK(boot() == 1); CHECK(state().last_result == LAST_REJECTED);
    provision(v1); CHECK(install(make_full(v2), 256) == RX_OK); CHECK(boot() == 2); CHECK(boot_confirm(&SIM));
    cells[SIM.slot_a + 700] ^= 1; CHECK(boot() == 1); CHECK(boot() == 1); /* previous image takes over */
    provision(v1); CHECK(install(make_full(v2), 256) == RX_OK); CHECK(boot() == 2);
    cells[SIM.slot_a + 700] ^= 1; CHECK(boot() == 1); /* damaged while on trial: immediate revert */
}
static void test_no_update_while_on_trial(void)
{
    provision(make_image(1, 1, PROG)); CHECK(install(make_full(make_image(2, 1, PROG)), 256) == RX_OK); CHECK(boot() == 2);
    CHECK(install(make_full(make_image(3, 1, PROG)), 256) == RX_BUSY); CHECK(boot_confirm(&SIM));
    CHECK(install(make_full(make_image(3, 1, PROG)), 256) == RX_OK);
}
static void test_journal_wraps(void)
{
    memset(cells, 0xFF, sizeof cells); cut_at = -1; journal_t j; CHECK(!journal_load(&j, &SIM));
    j.s.seq = 0xFFFFFFF0u;
    for (uint32_t i = 0; i < 1000; i++) { j.s.step = (uint16_t)i; CHECK(journal_save(&j)); journal_t k; CHECK(journal_load(&k, &SIM)); CHECK(k.s.step == i); if (i % 7 == 0) j = k; }
}

/* ---- power cuts ----
 * A device lives through a whole update while power fails at unit k (and, in the
 * random version, again and again). It must run a valid image at every boot. */
static bool simulate_life(long first_cut, bool good, bool more_cuts, bool delta)
{
    static image_t *v1, *v2; static uint32_t n;
    v1 = make_image(1, 1, PROG); v2 = make_image(2, 2, PROG); provision(v1);
    n = delta ? make_delta(v1, v2) : make_full(v2);
    volatile int cuts = 0, boots = 0, hangs = 0; units = 0; cut_at = first_cut;
    volatile bool cut_happened = false;
    if (setjmp(power_lost)) {
        cuts++; cut_happened = true; units = 0;
        cut_at = more_cuts && cuts < 12 ? (long)(rnd() % 4000) : -1;
    }
    for (;;) {
        if (++boots > 60) { CHECK(!"never settles"); return true; }
        const uint32_t v = boot();
        CHECK(v == 1 || v == 2);
        const boot_state_t s = state();
        if (v == 1) {
            if (!good && s.last_result == LAST_REVERTED) { CHECK(s.phase == PHASE_IDLE); CHECK(s.security_floor == 0); break; }
            CHECK(install(n, 256) == RX_OK);
        } else if (v == 2) {
            if (good) {
                CHECK(boot_confirm(&SIM)); CHECK(state().phase == PHASE_IDLE && state().security_floor == 2);
                cut_at = -1; CHECK(boot() == 2); break;
            }
            hangs++; /* never confirms; the watchdog resets it */
            CHECK(hangs <= (int)BOOT_MAX_ATTEMPTS + cuts);
        } else return true;
    }
    return cut_happened;
}
static void every_cut(bool good, bool delta)
{
    long k = 0; while (simulate_life(k, good, false, delta) && !g_fails) k++;
    printf("     power cut at each of %ld points survived\n", k); CHECK(k > 3000);
}
static void test_every_cut_good_update(void) { every_cut(true, false); }
static void test_every_cut_good_delta(void) { every_cut(true, true); }
static void test_every_cut_bad_update(void) { every_cut(false, false); }
static void test_repeated_random_cuts(void) { for (int i = 0; i < 3000 && !g_fails; i++) simulate_life((long)(rnd() % 6000), i & 1, true, i & 2); }

/* ---- hostile patches ---- */
static uint8_t out[600]; static uint32_t out_n; static const uint8_t OLD[300];
static bool d_old(void *c, uint32_t o, void *d, uint32_t n) { (void)c; if (o > 300 || n > 300 - o) { CHECK(!"old out of range"); return false; } memcpy(d, OLD + o, n); return true; }
static bool d_put(void *c, uint8_t b) { (void)c; if (out_n >= 500) { CHECK(!"output overflow"); return false; } out[out_n++] = b; return true; }
static bool patch(const uint8_t *p, uint32_t n) { delta_t d; out_n = 0; delta_init(&d, 300, 500, d_old, d_put, NULL); return delta_feed(&d, p, n) && delta_done(&d); }
static void test_bad_patches(void)
{
    #define P(...) patch((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))
    CHECK(P(1, 0, 0xAC, 2, 0xAC, 2, 0, 1, 0xD7, 4, 0xC8, 1, 0xC8, 1, 0, 0)); CHECK(out_n == 500);
    CHECK(!P(0)); CHECK(!P(1, 1, 5)); CHECK(!P(1, 0, 0xAD, 2)); CHECK(!P(1, 0, 10, 0, 0)); CHECK(!P(1, 0, 10, 11));
    CHECK(!P(2, 0)); CHECK(!P(2, 0xF5, 3)); CHECK(!P(3)); CHECK(!P(1, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 1)); CHECK(!P(1, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F));
}
static void test_fuzz_patches(void)
{
    uint8_t p[64];
    for (int i = 0; i < 1000000; i++) { const uint32_t n = 1 + rnd() % 64; for (uint32_t k = 0; k < n; k++) p[k] = (uint8_t)(rnd() % 3 ? rnd() % 8 : rnd()); patch(p, n); }
}

/* ---- serial protocol ---- */
static uint8_t tx[4096]; static uint32_t tx_n;
static void s_send(void *c, const uint8_t *p, uint32_t n) { (void)c; if (tx_n + n <= sizeof tx) { memcpy(tx + tx_n, p, n); tx_n += n; } }
static service_t S; static uint32_t now_ms;
static void frame(uint8_t type, const uint8_t *p, uint32_t n, int corrupt)
{
    uint8_t f[300] = {SVC_SOF, type, (uint8_t)n, (uint8_t)(n >> 8)}; if (n) memcpy(f + 4, p, n);
    const uint16_t c = service_crc(f + 1, n + 3); f[4 + n] = (uint8_t)c; f[5 + n] = (uint8_t)(c >> 8);
    if (corrupt >= 0) f[(uint32_t)corrupt % (n + 6)] ^= 0x20;
    tx_n = 0; now_ms += 1000; for (uint32_t i = 0; i < n + 6; i++) service_byte(&S, f[i], now_ms);
}
static bool acked(uint32_t *res, uint32_t *off)
{
    if (tx_n != 11 || tx[1] != 'k') return false;
    CHECK(service_crc(tx + 1, 8) == (tx[9] | tx[10] << 8));
    *res = tx[4]; *off = tx[5] | (uint32_t)tx[6] << 8 | (uint32_t)tx[7] << 16; return true;
}
static void test_protocol_on_a_noisy_line(void)
{
    provision(make_image(1, 1, PROG)); const uint32_t n = make_full(make_image(2, 1, PROG)); service_init(&S, &SIM, &trust, s_send, NULL);
    uint32_t res = 9, off = 0; const uint8_t t[4] = {(uint8_t)n, (uint8_t)(n >> 8), 0, 0}; frame('B', t, 4, -1); CHECK(acked(&res, &off) && res == RX_OK);
    int tries = 0;
    while (off < n && tries++ < 1000) {
        uint8_t d[260] = {(uint8_t)off, (uint8_t)(off >> 8)}; const uint32_t k = n - off < 256 ? n - off : 256; memcpy(d + 4, pkg + off, k);
        const uint32_t dice = rnd() % 4; frame('D', d, k + 4, dice == 0 ? (int)rnd() : -1);
        if (dice == 1) frame('D', d, k + 4, -1); /* our ACK got lost: sent twice */
        uint32_t o; if (acked(&res, &o)) { CHECK(res == RX_OK); off = o; }
    }
    CHECK(off == n); frame('E', NULL, 0, -1); CHECK(acked(&res, &off) && res == RX_OK); frame('E', NULL, 0, -1); CHECK(acked(&res, &off) && res == RX_OK);
    frame('I', NULL, 0, -1); CHECK(tx_n == 62 && tx[1] == 'i' && tx[4 + 16] == PHASE_PENDING);
    frame('R', NULL, 0, -1); CHECK(S.reset_requested); CHECK(boot() == 2);
    for (int i = 0; i < 2000000; i++) service_byte(&S, (uint8_t)(rnd() % 5 ? rnd() : SVC_SOF), now_ms);
}

int main(int argc, char **argv) /* test_core [unit | good | delta | bad | random]; default: all */
{
    const char *only = argc > 1 ? argv[1] : NULL;
    #define GROUP(name) if (!only || !strcmp(only, name))
    make_keys();
    GROUP("unit") {
        RUN(test_update_and_confirm); RUN(test_unconfirmed_reverts); RUN(test_refusals); RUN(test_anti_rollback);
        RUN(test_tampering_with_flash); RUN(test_no_update_while_on_trial); RUN(test_journal_wraps);
        RUN(test_bad_patches); RUN(test_fuzz_patches); RUN(test_protocol_on_a_noisy_line);
    }
    GROUP("good") RUN(test_every_cut_good_update);
    GROUP("delta") RUN(test_every_cut_good_delta);
    GROUP("bad") RUN(test_every_cut_bad_update);
    GROUP("random") RUN(test_repeated_random_cuts);
    return DONE() || g_checks == 0;
}
