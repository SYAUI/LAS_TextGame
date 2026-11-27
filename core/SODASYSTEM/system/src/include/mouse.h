/* mouse.h - PS/2 鼠标 */
#ifndef SODA_MOUSE_H
#define SODA_MOUSE_H

#include "types.h"

int  mouse_init(void);
int  mouse_ready(void);
void mouse_set_desktop_mode(int on);
void mouse_get_state(int* x, int* y, int* buttons);
uint32_t mouse_packets(void);
void mouse_print_status(void);

#endif
