/* hello.c - exec 加载的第二个用户程序 */
#include "lib.h"

static const char msg[] = "Hello from exec!\n";

int user_main(void) {
    u_write(1, msg, u_strlen(msg));
    u_exit(7);
}
