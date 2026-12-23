/* Bootloader: decide, then jump or stay put. Never runs unverified code. */
#include "bootlogic.h"
#include "port.h"
#include "trust.h"

#ifdef PORT_QEMU
void port_load_flash(void);
#endif

int main(void)
{
    port_wdt_start();
    port_init();
#ifdef PORT_QEMU
    port_load_flash();
#endif
    static image_hdr_t h;
    const trust_t trust = trust_get();
    const flash_t *f = port_flash();
    print("\r\nboot: checking\r\n");
    if (boot_decide(f, &trust, &h) == BOOT_RUN_A) {
        port_wdt_kick();
        print("boot: starting ");
        print_version(h.version);
        print("\r\n");
        jump_to_image(f->slot_a + IMAGE_HDR_SIZE);
    }
    /* Reprogram over SWD. Kicking the watchdog avoids endless flash traffic. */
    print("boot: no valid image, halted\r\n");
    for (uint32_t n = 0;; n++) {
        port_wdt_kick();
        port_led(n & 0x40000u);
    }
}
