#pragma once
#include <stdint.h>

// MEZ - compact image of an application, it is made from a relocatable .elf file by tools/elf2mez.py
// Layout of the file: header, relocations, text, data. All of numbers are little endian.
// text - read only part (code and constants), is placed in RAM or flash
// ram  - writable part, is placed in RAM only: data from the file and bss (zeros) after it
//
// Each relocation is a 32-bit word of the image (text + data), where an address of text or ram should be added.
// It is stored as ((offset - offset of the previous one) << 1) | (1 for an address in ram, 0 - in text), 7 bits per
// byte, lower bits first, bit 7 is set for all of bytes, except the last one.
// In case of flash is used, the file is processed by sectors, so a word should not cross a bound of them.
#define MEZ_MAGIC 0x315A454Du // MEZ1
#define MEZ_FNS_COUNT 5

typedef struct mez_header {
    uint32_t magic;
    uint8_t cpu; // the same as Tag_CPU_arch in .ARM.attributes: 11, 12 - ARMv6-M; 0 - not specified
    uint8_t text_align; // log2, not more than 12 (sector of the flash)
    uint8_t ram_align; // log2, not more than 12
    uint8_t reserved; // 0
    uint32_t rels_size; // all of sizes are in bytes
    uint32_t text_size;
    uint32_t data_size;
    uint32_t bss_size;
    uint32_t fns[MEZ_FNS_COUNT]; // offsets in text with bit 0 set (Thumb), 0 - there is no such function
} mez_header_t; // 44 bytes
