/* vfs.c - 用户态文件系统接口测试 */
#include "lib.h"

static const char msg[] = "Hello from VFS user program!\n";
static const char data[] = "written by user vfs\n";
static const char open_fail[] = "vfs: open hello failed\n";
static const char read_fail[] = "vfs: read hello failed\n";
static const char write_fail[] = "vfs: write user failed\n";

int user_main(void) {
    u_write(1, msg, u_strlen(msg));

    int fd = (int)u_open("/HELLO.TXT", U_O_RDONLY);
    if (fd < 0) {
        u_write(1, open_fail, u_strlen(open_fail));
        u_exit(1);
    }

    char buf[128];
    long n = u_read(fd, buf, sizeof(buf) - 1);
    u_close(fd);
    if (n < 0) {
        u_write(1, read_fail, u_strlen(read_fail));
        u_exit(2);
    }
    buf[n] = 0;
    u_write(1, buf, (unsigned long)n);

    fd = (int)u_open("/USER.TXT", U_O_CREAT | U_O_WRONLY | U_O_TRUNC);
    if (fd < 0) {
        u_write(1, write_fail, u_strlen(write_fail));
        u_exit(3);
    }
    u_write(fd, data, u_strlen(data));
    u_close(fd);

    u_stat_t st;
    if (u_stat("/USER.TXT", &st) == 0) {
        static const char sz[] = "vfs: USER.TXT size=";
        u_write(1, sz, u_strlen(sz));
        char num[16];
        int p = 0;
        unsigned int v = st.size;
        if (v == 0) num[p++] = '0';
        while (v) { num[p++] = (char)('0' + v % 10); v /= 10; }
        char out[17];
        for (int i = 0; i < p; i++) out[i] = num[p - 1 - i];
        out[p] = '\n';
        u_write(1, out, (unsigned long)p + 1);
    }

    fd = (int)u_open("/HELLO.TXT", U_O_RDONLY);
    if (fd >= 0) {
        u_seek(fd, 6, U_SEEK_SET);
        long n2 = u_read(fd, buf, 4);
        u_close(fd);
        if (n2 == 4) {
            u_write(1, "vfs seek: ", 10);
            u_write(1, buf, 4);
            u_write(1, "\n", 1);
        }
    }

    if (u_mkdir("/UTMP") == 0) {
        int t = (int)u_open("/UTMP/X.TXT", U_O_CREAT | U_O_WRONLY | U_O_TRUNC);
        if (t >= 0) {
            u_write(t, "tmp", 3);
            u_close(t);
        }
        u_rename("/UTMP/X.TXT", "/UTMP/Y.TXT");
        u_unlink("/UTMP/Y.TXT");
        u_unlink("/UTMP");
        u_write(1, "vfs mkdir/rename/unlink ok\n", 27);
    }

    fd = (int)u_open("/", U_O_RDONLY);
    if (fd >= 0) {
        u_dirent_t de;
        while (u_readdir(fd, &de) == 1) {
            u_write(1, de.name, u_strlen(de.name));
            u_write(1, "\n", 1);
        }
        u_close(fd);
    }

    u_exit(0);
}
