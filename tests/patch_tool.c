/* Applies a patch with the firmware's decoder: patch_tool OLD PATCH NEW_SIZE > new */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "delta.h"

static uint8_t old[1 << 20], out[1 << 20], patch[1 << 20];
static uint32_t old_n, out_n;
static bool rd(void *c, uint32_t o, void *d, uint32_t n) { (void)c; if (o > old_n || n > old_n - o) abort(); memcpy(d, old + o, n); return true; }
static bool put(void *c, uint8_t b) { (void)c; if (out_n >= sizeof out) return false; out[out_n++] = b; return true; }
static uint32_t load(const char *name, uint8_t *dst, size_t cap)
{
    FILE *f = fopen(name, "rb");
    if (!f) { perror(name); exit(2); }
    const size_t n = fread(dst, 1, cap, f);
    fclose(f);
    return (uint32_t)n;
}
int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    old_n = load(argv[1], old, sizeof old);
    const uint32_t n = load(argv[2], patch, sizeof patch);
    delta_t d;
    delta_init(&d, old_n, (uint32_t)strtoul(argv[3], NULL, 10), rd, put, NULL);
    if (!delta_feed(&d, patch, n) || !delta_done(&d)) return 1;
    fwrite(out, 1, out_n, stdout);
    return 0;
}
