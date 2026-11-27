/* init.c - 用户态进程模型测试程序 */
#include "lib.h"

static const char hello[] = "Hello from user mode!\n";
static const char child_msg[] = "child running\n";
static const char parent_msg[] = "parent: child exited\n";
static const char wait_bad[] = "parent: wait failed\n";
static const char exec_msg[] = "parent: exec hello\n";
static const char exec_bad[] = "parent: exec failed\n";

int user_main(void) {
    u_write(1, hello, u_strlen(hello));

    long child = u_fork();
    if (child == 0) {
        u_write(1, child_msg, u_strlen(child_msg));
        u_exit(42);
    }

    int status = 0;
    long w = u_wait(&status);
    if (w == child && status == 42) {
        u_write(1, parent_msg, u_strlen(parent_msg));
    } else {
        u_write(1, wait_bad, u_strlen(wait_bad));
    }

    u_write(1, exec_msg, u_strlen(exec_msg));
    long r = u_exec("hello");
    u_write(1, exec_bad, u_strlen(exec_bad));
    u_exit((int)r);
}
