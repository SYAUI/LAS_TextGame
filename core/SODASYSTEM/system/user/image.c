/* image.c - PNG/JPEG thumbnail decoder */
#include "image.h"
#include "lib.h"
#include "libgui.h"
#include "desktop.h"
#include <stddef.h>
#include <string.h>

#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 2048
#define STBI_ASSERT(x) ((void)0)

static unsigned char* img_arena;
static unsigned long img_used;
static int img_shm;
#define IMG_ARENA_BYTES (4u * 1024u * 1024u)
#define IMG_FILE_MAX    (512u * 1024u)

static void* img_alloc(size_t n) {
    if (!img_arena || n == 0) return 0;
    unsigned long p = (img_used + 15u) & ~15u;
    if (p + (unsigned long)n > IMG_ARENA_BYTES) return 0;
    img_used = p + (unsigned long)n;
    return img_arena + p;
}

#define STBI_MALLOC(sz) img_alloc(sz)
#define STBI_REALLOC(p,newsz) img_alloc(newsz)
#define STBI_REALLOC_SIZED(p,oldsz,newsz) img_alloc(newsz)
#define STBI_FREE(p) ((void)(p))

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

int abs(int v) { return v < 0 ? -v : v; }

int image_init(void) {
    if (img_arena) return 0;
    img_shm = (int)u_shm_create(IMG_ARENA_BYTES);
    if (img_shm <= 0) return -1;
    img_arena = (unsigned char*)(SODA_SHM_BASE +
                 (unsigned long)(img_shm - 1) * SODA_SHM_STRIDE);
    img_used = 0;
    return 0;
}

int image_thumb(const char* path, unsigned int* out) {
    if (!img_arena || !path || !out) return 0;
    int fd = (int)u_open(path, U_O_RDONLY);
    if (fd < 0) return 0;
    long n = u_read(fd, img_arena, IMG_FILE_MAX);
    u_close(fd);
    if (n <= 0) return 0;
    img_used = ((unsigned long)n + 15u) & ~15u;

    int w = 0, h = 0, comp = 0;
    unsigned char* px = stbi_load_from_memory(img_arena, (int)n,
                                              &w, &h, &comp, 3);
    if (!px || w <= 0 || h <= 0) { img_used = 0; return 0; }

    for (int ty = 0; ty < 64; ty++) {
        int sy = ty * h / 64;
        for (int tx = 0; tx < 64; tx++) {
            int sx = tx * w / 64;
            const unsigned char* p = px + ((unsigned long)sy * (unsigned long)w
                                           + (unsigned long)sx) * 3u;
            out[ty * 64 + tx] = gui_rgb(p[2], p[1], p[0]);
        }
    }
    img_used = 0;
    return 1;
}
