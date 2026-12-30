#include "m-os-api.h"

static void bytes(const char* name, uint32_t sz) {
    printf("  %-15s %7d (%dK)\n", name, sz, sz >> 10);
}

int main(void) {
    HeapStats_t stat;
    vPortGetHeapStats(&stat);
    printf("SRAM : %dK\n", get_cpu_ram_size() >> 10);
    printf("FLASH: %dK (%dK free)\n", get_cpu_flash_size() >> 10, free_app_flash() >> 10);
    uint32_t sz = psram_size();
    if (sz) printf("PSRAM: %dK\n", sz >> 10);
    sz = swap_size();
    if (sz) printf("SWAP : %dK (%dK in SRAM)\n", sz >> 10, swap_base_size() >> 10);
    printf("VIDEO: %dx%d, %d bit (%dK in heap)\n",
           get_screen_width(), get_screen_height(), get_screen_bitness(), get_buffer_size() >> 10);
    printf("HEAP : %dK\n", get_heap_total() >> 10);
    bytes("free", stat.xAvailableHeapSpaceInBytes);
    bytes("min. free ever", stat.xMinimumEverFreeBytesRemaining);
    bytes("largest block", stat.xSizeOfLargestFreeBlockInBytes);
    bytes("smallest block", stat.xSizeOfSmallestFreeBlockInBytes);
    printf("  free blocks: %d, allocations: %d, frees: %d\n",
           stat.xNumberOfFreeBlocks, stat.xNumberOfSuccessfulAllocations, stat.xNumberOfSuccessfulFrees);
    return 0;
}
