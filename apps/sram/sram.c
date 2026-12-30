#include "../memtest.h"

#define SIZE (16 << 10)

static void w8(uint32_t a, uint32_t v) { *(volatile uint8_t*)a = v; }
static void w16(uint32_t a, uint32_t v) { *(volatile uint16_t*)a = v; }
static void w32(uint32_t a, uint32_t v) { *(volatile uint32_t*)a = v; }
static uint32_t r8(uint32_t a) { return *(volatile uint8_t*)a; }
static uint32_t r16(uint32_t a) { return *(volatile uint16_t*)a; }
static uint32_t r32(uint32_t a) { return *(volatile uint32_t*)a; }

int main(void) {
    marked_to_exit = false;
    void* buf = malloc(SIZE);
    if (!buf) return NO_MEMORY;
    uint32_t p = (uint32_t)buf;
    printf("SRAM: %dK at %Xh\n", SIZE >> 10, p);
    int res = test(p, SIZE, 8, w8, r8);
    if (res == OK) res = test(p, SIZE, 16, w16, r16);
    if (res == OK) res = test(p, SIZE, 32, w32, r32);
    free(buf);
    return res;
}
