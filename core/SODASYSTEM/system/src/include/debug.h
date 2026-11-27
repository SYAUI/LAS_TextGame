/* debug.h - 调试与自测入口 */
#ifndef SODA_DEBUG_H
#define SODA_DEBUG_H

#include "types.h"

#ifndef SODA_DEBUG
#define SODA_DEBUG 0
#endif

#if SODA_DEBUG
int  debug_dispatch(int argc, char* argv[]);
void debug_print_help(void);
#else
static inline int debug_dispatch(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    return 0;
}
static inline void debug_print_help(void) {
}
#endif

#endif
