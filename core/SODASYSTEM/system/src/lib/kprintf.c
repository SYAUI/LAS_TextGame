/* kprintf.c - 格式化输出 */
#include "lib.h"
#include "kernel.h"

/* 32 位无符号整数转字符串 */
static char* utoa_buf(char* end, unsigned int num, unsigned int base, int upper) {
    static const char digits_lo[] = "0123456789abcdef";
    static const char digits_up[] = "0123456789ABCDEF";
    const char* digits = upper ? digits_up : digits_lo;
    char* p = end;
    *p = '\0';
    if (num == 0) {
        *--p = '0';
        return p;
    }
    while (num) {
        *--p = digits[num % base];
        num /= base;
    }
    return p;
}

/* 64 位无符号整数转十六进制字符串 */
static char* utoa64_hex(char* end, uint64_t num, int upper) {
    static const char digits_lo[] = "0123456789abcdef";
    static const char digits_up[] = "0123456789ABCDEF";
    const char* digits = upper ? digits_up : digits_lo;
    char* p = end;
    *p = '\0';
    if (num == 0) {
        *--p = '0';
        return p;
    }
    while (num) {
        *--p = digits[(unsigned int)(num & 0xF)];
        num >>= 4;
    }
    return p;
}

/* 64 位无符号整数转十进制字符串 */
static char* utoa64_dec(char* end, uint64_t num) {
    char* p = end;
    *p = '\0';
    if (num == 0) {
        *--p = '0';
        return p;
    }
    while (num) {
        *--p = (char)('0' + (unsigned int)(num % 10));
        num /= 10;
    }
    return p;
}

static int emit_pad(char c, int n) {
    int count = 0;
    while (n-- > 0) {
        terminal_putchar(c);
        count++;
    }
    return count;
}

static int emit_str(const char* s, int n) {
    int count = 0;
    while (n-- > 0) {
        terminal_putchar(*s++);
        count++;
    }
    return count;
}

int vkprintf(const char* fmt, va_list ap) {
    int count = 0;

    for (const char* p = fmt; *p; p++) {
        if (*p != '%') {
            terminal_putchar(*p);
            count++;
            continue;
        }

        p++;

        int left_align = 0, zero_pad = 0, plus = 0, space = 0;
        for (;; p++) {
            if (*p == '-')      left_align = 1;
            else if (*p == '0') zero_pad = 1;
            else if (*p == '+') plus = 1;
            else if (*p == ' ') space = 1;
            else break;
        }

        int width = 0;
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + (*p - '0');
            p++;
        }

        int precision = -1;
        if (*p == '.') {
            p++;
            precision = 0;
            while (*p >= '0' && *p <= '9') {
                precision = precision * 10 + (*p - '0');
                p++;
            }
        }

        int long_count = 0;
        while (*p == 'l') {
            long_count++;
            p++;
        }
        while (*p == 'h') p++;
        if (*p == 'z') {
            long_count = 1;
            p++;
        }

        char type = *p;
        char buf[40];
        const char* s = buf;
        int  len = 0;
        int  zero_extend = 0;
        char sign = 0;
        int  is_pointer = 0;

        switch (type) {
            case 'd':
            case 'i': {
                if (long_count >= 1) {
                    long long sv = va_arg(ap, long long);
                    uint64_t uv;
                    if (sv < 0) {
                        sign = '-';
                        uv = (uint64_t)(-(sv + 1)) + 1;
                    } else {
                        if (plus)       sign = '+';
                        else if (space) sign = ' ';
                        uv = (uint64_t)sv;
                    }
                    s = utoa64_dec(buf + sizeof(buf) - 1, uv);
                } else {
                    int v = va_arg(ap, int);
                    unsigned int uv;
                    if (v < 0) {
                        sign = '-';
                        uv = (unsigned int)(-(v + 1)) + 1;
                    } else {
                        if (plus)       sign = '+';
                        else if (space) sign = ' ';
                        uv = (unsigned int)v;
                    }
                    s = utoa_buf(buf + sizeof(buf) - 1, uv, 10, 0);
                }
                len = (int)((buf + sizeof(buf) - 1) - s);
                if (precision > len) zero_extend = precision - len;
                break;
            }
            case 'u': {
                if (long_count >= 1) {
                    unsigned long v = va_arg(ap, unsigned long);
                    s = utoa64_dec(buf + sizeof(buf) - 1, (uint64_t)v);
                } else {
                    unsigned int v = va_arg(ap, unsigned int);
                    s = utoa_buf(buf + sizeof(buf) - 1, v, 10, 0);
                }
                len = (int)((buf + sizeof(buf) - 1) - s);
                if (precision > len) zero_extend = precision - len;
                break;
            }
            case 'x':
            case 'X': {
                int upper = (type == 'X');
                if (long_count >= 1) {
                    unsigned long v = va_arg(ap, unsigned long);
                    s = utoa64_hex(buf + sizeof(buf) - 1, (uint64_t)v, upper);
                } else {
                    unsigned int v = va_arg(ap, unsigned int);
                    s = utoa_buf(buf + sizeof(buf) - 1, v, 16, upper);
                }
                len = (int)((buf + sizeof(buf) - 1) - s);
                if (precision > len) zero_extend = precision - len;
                break;
            }
            case 'p': {
                uintptr_t v = (uintptr_t)va_arg(ap, void*);
                s = utoa64_hex(buf + sizeof(buf) - 1, (uint64_t)v, 0);
                len = (int)((buf + sizeof(buf) - 1) - s);
                if (len < 16) zero_extend = 16 - len;
                is_pointer = 1;
                break;
            }
            case 'c': {
                buf[0] = (char)va_arg(ap, int);
                s = buf;
                len = 1;
                break;
            }
            case 's': {
                s = va_arg(ap, const char*);
                if (!s) s = "(null)";
                if (precision >= 0) {
                    int n = 0;
                    while (n < precision && s[n]) n++;
                    len = n;
                } else {
                    len = (int)strlen(s);
                }
                break;
            }
            case '%': {
                terminal_putchar('%');
                count++;
                continue;
            }
            default: {
                terminal_putchar('%');
                terminal_putchar(type);
                count += 2;
                continue;
            }
        }

        int total = len + zero_extend;
        if (sign)       total++;
        if (is_pointer) total += 2;
        int pad = width > total ? width - total : 0;

        if (!left_align && !zero_pad) {
            count += emit_pad(' ', pad);
        }
        if (sign) {
            terminal_putchar(sign);
            count++;
        }
        if (is_pointer) {
            terminal_putchar('0');
            terminal_putchar('x');
            count += 2;
        }
        if (!left_align && zero_pad) {
            count += emit_pad('0', pad);
        }
        count += emit_pad('0', zero_extend);
        count += emit_str(s, len);
        if (left_align) {
            count += emit_pad(' ', pad);
        }
    }

    return count;
}

int kprintf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int count = vkprintf(fmt, ap);
    va_end(ap);
    return count;
}
