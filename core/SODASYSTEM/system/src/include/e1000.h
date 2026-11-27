/* e1000.h - Intel e1000 网卡驱动 */
#ifndef SODA_E1000_H
#define SODA_E1000_H

#include "types.h"

int  e1000_init(void);
int  e1000_ready(void);
void e1000_print_info(void);
uint32_t e1000_irq_count(void);

#endif
