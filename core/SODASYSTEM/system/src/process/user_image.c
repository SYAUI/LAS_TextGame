/* user_image.c - 内嵌用户程序镜像 */
#include "types.h"

extern const uint8_t _binary_out_user_init_elf_start[];
extern const uint8_t _binary_out_user_init_elf_end[];
extern const uint8_t _binary_out_user_hello_elf_start[];
extern const uint8_t _binary_out_user_hello_elf_end[];
extern const uint8_t _binary_out_user_crash_elf_start[];
extern const uint8_t _binary_out_user_crash_elf_end[];
extern const uint8_t _binary_out_user_wm_elf_start[];
extern const uint8_t _binary_out_user_wm_elf_end[];
extern const uint8_t _binary_out_user_term_elf_start[];
extern const uint8_t _binary_out_user_term_elf_end[];
extern const uint8_t _binary_out_user_clockapp_elf_start[];
extern const uint8_t _binary_out_user_clockapp_elf_end[];
extern const uint8_t _binary_out_user_files_elf_start[];
extern const uint8_t _binary_out_user_files_elf_end[];

typedef struct {
    const char* name;
    const uint8_t* start;
    const uint8_t* end;
} user_image_t;

static const user_image_t images[] = {
    { "init",  _binary_out_user_init_elf_start,  _binary_out_user_init_elf_end  },
    { "hello", _binary_out_user_hello_elf_start, _binary_out_user_hello_elf_end },
    { "crash", _binary_out_user_crash_elf_start, _binary_out_user_crash_elf_end },
    { "soda-wm", _binary_out_user_wm_elf_start, _binary_out_user_wm_elf_end },
    { "soda-term", _binary_out_user_term_elf_start, _binary_out_user_term_elf_end },
    { "soda-clock", _binary_out_user_clockapp_elf_start, _binary_out_user_clockapp_elf_end },
    { "soda-files", _binary_out_user_files_elf_start, _binary_out_user_files_elf_end },
};

int user_image_lookup(const char* name, const uint8_t** data, size_t* size) {
    if (!name || !data || !size) return -1;

    for (size_t i = 0; i < sizeof(images) / sizeof(images[0]); i++) {
        const user_image_t* img = &images[i];
        const char* a = img->name;
        const char* b = name;
        while (*a && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) {
            *data = img->start;
            *size = (size_t)(img->end - img->start);
            return 0;
        }
    }
    return -1;
}
