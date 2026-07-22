#ifndef UART_H
#define UART_H

#include <stdint.h>

void uart_init(void);
void uart_putc(char c);
void uart_puts(const char *s);
void uart_put_uint(uint32_t v);

/* Writes raw bytes with no '\n' -> "\r\n" translation - unlike uart_puts,
 * safe for binary payloads (e.g. a framed sensor reading) that may
 * legitimately contain a 0x0A byte. */
void uart_write_bytes(const uint8_t *buf, uint32_t len);

#endif /* UART_H */
