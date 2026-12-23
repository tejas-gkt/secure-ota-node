/* Demo application. APP_BEHAVIOUR selects what kind of release this is:
 *   0 good    self-test passes, image is confirmed
 *   1 hangs   stops responding after start-up: the watchdog must recover
 *   2 fails   self-test fails: never confirms, resets                     */
#include "bootlogic.h"
#include "port.h"
#include "service.h"
#include "trust.h"

#ifndef APP_BEHAVIOUR
#define APP_BEHAVIOUR 0
#endif

static service_t service;

static void send(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    while (n--) port_putc(*p++);
}

/* Replace with checks that matter for the product: sensors answer, the network
 * comes up and, above all, the update channel itself still works. */
static bool self_test(void)
{
    image_hdr_t h;
    const flash_t *f = port_flash();
    return APP_BEHAVIOUR != 2 && f->read(f->ctx, f->slot_a, &h, sizeof h) && h.magic == IMAGE_MAGIC;
}

int main(void)
{
    port_init();
    systick_start();
    const trust_t trust = trust_get();
    const flash_t *f = port_flash();

    print("app: " APP_NAME "\r\n");
#if APP_BEHAVIOUR == 1
    for (;;) {}
#endif
    if (!self_test()) {
        print("app: self-test failed\r\n");
        system_reset();
    }
    print(boot_confirm(f) ? "app: confirmed\r\n" : "app: confirm failed\r\n");

    service_init(&service, f, &trust, send, 0);
    uint32_t blink = millis();
    bool led = false;
    while (!service.reset_requested) {
        port_wdt_kick();
        const int c = port_getc();
        if (c >= 0) service_byte(&service, (uint8_t)c, millis());
        if (millis() - blink >= BLINK_MS) {
            blink += BLINK_MS;
            port_led(led = !led);
        }
    }
    for (const uint32_t t = millis(); millis() - t < 20u;) {} /* let the reply out */
    system_reset();
}
