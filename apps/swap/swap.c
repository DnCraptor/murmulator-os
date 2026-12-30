#include "../memtest.h"

int main(void) {
    marked_to_exit = false;
    uint32_t sz = swap_size();
    if (!sz) {
        printf("Swap is off\n");
        return NO_MEMORY;
    }
    uint32_t page = swap_page_size();
    uint32_t pages = swap_pages();
    printf("SWAP: %dK\nSRAM: %dK at %Xh (%d pages by %d bytes)\nPages index at %Xh\n",
           sz >> 10, swap_base_size() >> 10, swap_base(), pages, page, swap_pages_base());
    if (sz > page) for (uint32_t a = page - 3; a < page; ++a) { // parts of the value are at different pages
        uint32_t v = 0x10203040 + a;
        ram_page_write32(a, v);
        ram_page_write16(a, v);
        if (ram_page_read32(a) != v || ram_page_read16(a) != (uint16_t)v) {
            printf("Cross-page error at %Xh\n", a);
            return FAILED;
        }
    }
    int res = test_api(sz, 96, 93);
    if (res == OK) for (uint32_t i = 0; i < pages; ++i) {
        if (!(swap_pages_base()[i] & 0x7FFF)) {
            printf("Page %d is not used\n", i);
            res = FAILED;
        }
    }
    return res;
}
