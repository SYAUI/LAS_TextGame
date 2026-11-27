/* crash.c - 用户态非法访问测试程序 */
#include "lib.h"

int user_main(void) {
    long r = u_write(1, (const void*)0x1000, 4);
    if (r != -1) u_exit(1);

    volatile unsigned long* p = (volatile unsigned long*)0x1000;
    *p = 0x1234;
    u_exit(0);
}
