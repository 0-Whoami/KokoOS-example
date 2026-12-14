/**
 * @file apps/example/benchmark/ports/freertos/startup.c
 * @brief Minimal Cortex-M4 reset and exception vectors for MPS2-AN386.
 */

#include <stdint.h>

extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

extern int main(void);
extern void vPortSVCHandler(void);
extern void xPortPendSVHandler(void);
extern void xPortSysTickHandler(void);

/** @brief Default exception handler. */
static void default_handler(void)
{
    for (;;) {
        __asm__ volatile("wfi");
    }
}

/** @brief Initializes RAM and starts the FreeRTOS application. */
void Reset_Handler(void)
{
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }
    for (dst = &_sbss; dst < &_ebss; dst++) {
        *dst = 0u;
    }
    (void)main();
    default_handler();
}

/** @brief Cortex-M4 vector table with FreeRTOS exception entry points. */
typedef union {
    uintptr_t stack;
    void (*handler)(void);
} vector_entry_t;

__attribute__((section(".isr_vector"), used))
const vector_entry_t isr_vector[16] = {
    {.stack = (uintptr_t)&_estack},
    {.handler = Reset_Handler},
    {.handler = default_handler},
    {.handler = default_handler},
    {.handler = default_handler},
    {.handler = default_handler},
    {.handler = default_handler},
    {.stack = 0u}, {.stack = 0u}, {.stack = 0u}, {.stack = 0u},
    {.handler = vPortSVCHandler},
    {.handler = default_handler},
    {.stack = 0u},
    {.handler = xPortPendSVHandler},
    {.handler = xPortSysTickHandler},
};
