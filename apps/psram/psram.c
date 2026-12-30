#include "../memtest.h"

int main(void) {
    marked_to_exit = false;
    uint32_t sz = psram_size();
    if (!sz) {
        printf("PSRAM is not found\n");
        return NO_MEMORY;
    }
    uint8_t id[8];
    psram_id(id);
    printf("PSRAM: %dK\nMF ID: %02X; KGD: %02X; EID: %02X%02X-%02X%02X-%02X%02X\n",
           sz >> 10, id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7]);
    return test_api(sz, 73, 76);
}
