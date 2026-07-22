#include <stdint.h>
#include "uart.h"

/*
 * ARM CMSDK APB UART, as wired up on the MPS2+ AN385 FPGA image and
 * modeled by QEMU (hw/char/cmsdk-apb-uart.c). UART0 is mapped to the
 * QEMU chardev that -nographic connects to stdio.
 */
#define UART0_BASE 0x40004000u

struct cmsdk_uart {
    volatile uint32_t DATA;      /* 0x00: data */
    volatile uint32_t STATE;     /* 0x04: bit0 TX buffer full, bit1 RX buffer full */
    volatile uint32_t CTRL;      /* 0x08: bit0 TX enable, bit1 RX enable */
    volatile uint32_t INTSTATUS; /* 0x0C */
    volatile uint32_t BAUDDIV;   /* 0x10: baud rate divisor, min 16 */
};

#define UART0 ((struct cmsdk_uart *)UART0_BASE)

#define UART_STATE_TX_FULL (1u << 0)
#define UART_CTRL_TX_EN    (1u << 0)
#define UART_CTRL_RX_EN    (1u << 1)

void uart_init(void)
{
    UART0->BAUDDIV = 16; /* minimum divisor; QEMU's model doesn't rate-limit TX */
    UART0->CTRL = UART_CTRL_TX_EN | UART_CTRL_RX_EN;
}

void uart_putc(char c)
{
    while (UART0->STATE & UART_STATE_TX_FULL) {
        /* wait for space in the TX buffer */
    }
    UART0->DATA = (uint32_t)(uint8_t)c;
}

void uart_puts(const char *s)
{
    while (*s) {
        if (*s == '\n') {
            uart_putc('\r');
        }
        uart_putc(*s++);
    }
}

void uart_write_bytes(const uint8_t *buf, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        uart_putc((char)buf[i]);
    }
}

void uart_put_uint(uint32_t v)
{
    char digits[10]; /* max uint32_t is 10 decimal digits */
    int n = 0;

    if (v == 0) {
        uart_putc('0');
        return;
    }

    while (v > 0) {
        digits[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0) {
        uart_putc(digits[--n]);
    }
}
