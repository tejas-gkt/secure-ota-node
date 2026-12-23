/* The few things that differ between the emulated and the real board. */
#ifndef PORT_H
#define PORT_H

#include "flash.h"

void port_init(void);              /* UART, flash access. No interrupts.      */
const flash_t *port_flash(void);
void port_putc(uint8_t c);
int port_getc(void);               /* -1 when nothing was received            */
void port_wdt_start(void);         /* once started it cannot be stopped       */
void port_wdt_kick(void);
void port_led(bool on);
extern const uint32_t port_cpu_hz;
extern const uint32_t port_hw_id;

/* cortex_m.c */
void systick_start(void);
uint32_t millis(void);
_Noreturn void system_reset(void);
_Noreturn void jump_to_image(uint32_t vector_table);
void print(const char *s);
void print_u32(uint32_t v);
void print_version(uint32_t v);

int main(void);

#endif
