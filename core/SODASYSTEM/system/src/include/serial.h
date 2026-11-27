/* serial.h - COM1 串口收发 */
#ifndef SODA_SERIAL_H
#define SODA_SERIAL_H

#include "types.h"

void serial_init(void);
int  serial_ready(void);
void serial_putc(char c);
void serial_write(const char* s);

void serial_enable_rx(void);
int  serial_getchar(void);
int  serial_has_input(void);
uint32_t serial_rx_count(void);
void serial_print_info(void);

#endif
