/**
 * @file apps/example/benchmark/ports/mps2_uart.h
 * @brief CMSDK APB UART0 setup and output for MPS2-AN386.
 */

#ifndef MPS2_UART_H
#define MPS2_UART_H

#include <stddef.h>
#include <stdint.h>

/** @brief CMSDK UART0 data register at `0x40004000`. */
#define MPS2_UART_DATA (*(volatile uint32_t *)0x40004000u)
/** @brief CMSDK UART0 state register at `0x40004004`; bit 0 is TXFULL. */
#define MPS2_UART_STATE (*(volatile uint32_t *)0x40004004u)
/** @brief CMSDK UART0 control register at `0x40004008`; bit 0 enables TX. */
#define MPS2_UART_CTRL (*(volatile uint32_t *)0x40004008u)
/** @brief CMSDK UART0 baud divider register at `0x40004010`. */
#define MPS2_UART_BAUDDIV (*(volatile uint32_t *)0x40004010u)
/** @brief MPS2-AN386 peripheral clock frequency in Hz. */
#define MPS2_UART_CLOCK_HZ 25000000u
/** @brief UART baud rate used by the benchmark console. */
#define MPS2_UART_BAUD_RATE 115200u
/** @brief Integer baud divisor accepted by the CMSDK UART. */
#define MPS2_UART_BAUD_DIV (MPS2_UART_CLOCK_HZ / MPS2_UART_BAUD_RATE)

/** @brief Configure CMSDK UART0 for transmit at 115200 baud. */
static inline void mps2_uart_init(void)
{
    MPS2_UART_BAUDDIV = MPS2_UART_BAUD_DIV;
    MPS2_UART_CTRL = 1u;
}

/**
 * @brief Write bytes to CMSDK UART0, waiting for its single-byte TX buffer.
 * @param data Source bytes to transmit.
 * @param size Number of bytes to transmit.
 */
static inline void mps2_uart_write(const char *data, size_t size)
{
    for (size_t i = 0u; i < size; i++) {
        while ((MPS2_UART_STATE & 1u) != 0u) {
        }
        MPS2_UART_DATA = (unsigned char)data[i];
    }
}

#endif
