/* Start-up code and core peripherals common to the Cortex-M3 and M4 ports. */
#include "port.h"

#define REG(a) (*(volatile uint32_t *)(a))
#define SYST_CSR REG(0xE000E010u)
#define SYST_RVR REG(0xE000E014u)
#define SYST_CVR REG(0xE000E018u)
#define SCB_ICSR REG(0xE000ED04u)
#define SCB_VTOR REG(0xE000ED08u)
#define SCB_AIRCR REG(0xE000ED0Cu)

extern uint32_t _sidata[], _sdata[], _edata[], _sbss[], _ebss[], _estack[];
static volatile uint32_t ms;

void Reset_Handler(void);
void Reset_Handler(void)
{
    const uint32_t *src = _sidata;
    for (uint32_t *d = _sdata; d < _edata;) *d++ = *src++;
    for (uint32_t *d = _sbss; d < _ebss;) *d++ = 0;
    main();
    for (;;) {}
}

/* Spin: the watchdog turns any crash into a reset, which counts as an attempt. */
static void Fault_Handler(void) { for (;;) {} }
static void SysTick_Handler(void) { ms++; }

typedef void (*handler_t)(void);
__attribute__((section(".vectors"), used)) static const struct {
    uint32_t *stack;
    handler_t h[15];
    handler_t irq[96]; /* none used; present so that a stray one is caught */
} vectors = {
    _estack,
    {Reset_Handler, Fault_Handler, Fault_Handler, Fault_Handler, Fault_Handler, Fault_Handler, 0, 0,
     0, 0, Fault_Handler, Fault_Handler, 0, Fault_Handler, SysTick_Handler},
    {[0 ... 95] = Fault_Handler}};

void systick_start(void)
{
    SYST_RVR = port_cpu_hz / 1000u - 1u;
    SYST_CVR = 0;
    SYST_CSR = 7u;
}
uint32_t millis(void) { return ms; }

void system_reset(void)
{
    __asm volatile("dsb");
    SCB_AIRCR = 0x05FA0004u;
    __asm volatile("dsb");
    for (;;) {}
}

void jump_to_image(uint32_t table)
{
    __asm volatile("cpsid i");
    SYST_CSR = 0;
    SCB_ICSR = 1u << 25; /* clear a pending SysTick */
    SCB_VTOR = table;
    __asm volatile("dsb\n isb");
    const uint32_t sp = REG(table), pc = REG(table + 4u);
    __asm volatile("msr msp, %0\n cpsie i\n bx %1" : : "r"(sp), "r"(pc));
    __builtin_unreachable();
}

void print(const char *s)
{
    while (*s) port_putc((uint8_t)*s++);
}
void print_u32(uint32_t v)
{
    char b[11];
    int i = 10;
    b[10] = 0;
    do b[--i] = (char)('0' + v % 10u); while (v /= 10u);
    print(b + i);
}
void print_version(uint32_t v)
{
    print_u32(v >> 24);
    print(".");
    print_u32((v >> 16) & 0xFFu);
    print(".");
    print_u32(v & 0xFFFFu);
}
