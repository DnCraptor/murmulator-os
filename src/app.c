#include "app.h"
#include "launcher.h"
#include <string.h>
#include <pico/platform.h>
#include <hardware/flash.h>
#include <pico/bootrom.h>
#include <pico/stdlib.h>
#include <pico/multicore.h>
#include "ff.h"
#include "graphics.h"
#include "keyboard.h"

extern const char TEMP[];
const char _flash_me[] = ".flash_me";

#define M_OS_APP_TABLE_BASE ((size_t*)0x10001000ul) // TODO:
typedef int (*boota_ptr_t)( void *argv );

volatile bool reboot_is_requested = false;

uint32_t flash_size;

// TODO: remove on exit from app (ctx_cleanup?)
static size_t flash_addr = (size_t)M_OS_APP_TABLE_BASE;
static list_t* flash_list = NULL;
typedef struct to_flash_rec {
    size_t offset;
    size_t size;
} to_flash_rec_t;

size_t free_app_flash(void) {
    const size_t limit = XIP_BASE + flash_size - LAUNCHER_RESERVED_SIZE; // the same as on a load of an application
    return flash_addr < limit ? limit - flash_addr : 0;
}

// It should be placed in RAM: os_update overwrites the flash of M-OS itself by flash_block()
static bool __not_in_flash_func(is_flash_eq)(const uint8_t* buffer, size_t flash_target_offset) {
    const uint8_t* e = (const uint8_t*)(XIP_BASE + flash_target_offset);
    for (uint32_t i = 0; i < FLASH_SECTOR_SIZE; ++i) {
        if (e[i] != buffer[i]) {
            return false;
        }
    }
    return true;
}

bool __not_in_flash_func(flash_sector)(const uint8_t* buffer, size_t flash_target_offset) {
    if (is_flash_eq(buffer, flash_target_offset)) { // the block is already eq.s to flash state
        return true;
    }
    gpio_put(PICO_DEFAULT_LED_PIN, true);
    multicore_lockout_start_blocking();
    const uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(flash_target_offset, FLASH_SECTOR_SIZE);
    flash_range_program(flash_target_offset, buffer, FLASH_SECTOR_SIZE);
    restore_interrupts(ints);
    multicore_lockout_end_blocking();
    gpio_put(PICO_DEFAULT_LED_PIN, false);
    return is_flash_eq(buffer, flash_target_offset);
}

void __not_in_flash_func(flash_block)(uint8_t* buffer, size_t flash_target_offset) {
    if (!flash_list) {
        flash_list = new_list_v(0, 0, 0);
    }
    node_t* n = flash_list->first;
    while (n) {
        to_flash_rec_t* rec = (to_flash_rec_t*)n->data;
        if (flash_target_offset >= rec->offset && flash_target_offset < rec->offset + FLASH_SECTOR_SIZE) {
            fgoutf(get_stdout(),
                "WARN: Attempt to use already allocated flash block: [%Xh]-[%Xh] (rejected)\n",
                 flash_target_offset,
                 flash_target_offset + FLASH_SECTOR_SIZE
            );
            return;
        }
        n = n->next;
    }
    to_flash_rec_t* rec = (to_flash_rec_t*)pvPortMalloc(sizeof(to_flash_rec_t));
    rec->offset = flash_target_offset;
    rec->size = FLASH_SECTOR_SIZE;
    flash_addr = flash_target_offset + FLASH_SECTOR_SIZE + XIP_BASE;
    list_push_back(flash_list, rec);
    flash_sector(buffer, flash_target_offset);
}

void reset_flash_blocks(void) {
    if (flash_list) list_cleanup(flash_list);
}

void link_firmware(FIL* pf, const char* pathname) {
    f_open(pf, FIRMWARE_MARKER_FN, FA_CREATE_ALWAYS | FA_CREATE_NEW | FA_WRITE);
    fgoutf(pf, "%s\n", pathname);
    f_close(pf);
}

void vAppTask(void *pv) {
    ((boota_ptr_t)M_OS_APP_TABLE_BASE[0])(pv); // TODO: 0 - 2nd page, what exactly page used by app?
    // goutf("RET_CODE: %d\n", res);
    vTaskDelete( NULL );
    // TODO: ?? return res;
}

void run_app(char * name) {
    xTaskCreate(vAppTask, name, 2048, NULL, configMAX_PRIORITIES - 1, NULL);
}

#include "mez.h"
#if MOS_ELF
#include "elf32.h"

static const char* s = "Unexpected ELF file";

static bool is_elf_app(const elf32_header* ehdr, uint32_t size, const char* name) {
    if (ehdr->common.magic != ELF_MAGIC || size != sizeof(elf32_header)) {
        goutf("It is not an application: '%s'\n", name);
        return false;
    }
    if (ehdr->common.version != 1 || ehdr->common.version2 != 1) {
        goutf("%s '%s' version: %d:%ld\n", s, name, ehdr->common.version, ehdr->common.version2);
        return false;
    }
    if (ehdr->common.arch_class != 1 || ehdr->common.endianness != 1) {
        goutf("%s '%s' class: %d; endian: %d\n", s, name, ehdr->common.arch_class, ehdr->common.endianness);
        return false;
    }
    if (ehdr->common.machine != EM_ARM) {
        goutf("%s '%s' machine type: %d; expected: %d\n", s, name, ehdr->common.machine, EM_ARM);
        return false;
    }
    if (ehdr->common.type != ET_REL || ehdr->sh_entry_size != sizeof(elf32_shdr)) {
        goutf("%s '%s' type: %d; expected: %d (relocatable)\n", s, name, ehdr->common.type, ET_REL);
        return false;
    }
    if (ehdr->common.abi != 0) {
        goutf("%s '%s' ABI type: %d; expected: %d\n", s, name, ehdr->common.abi, 0);
        return false;
    }
    if (ehdr->flags & EF_ARM_ABI_FLOAT_HARD) {
        goutf("%s '%s' EF_ARM_ABI_FLOAT_HARD: %04lXh\n", s, name, ehdr->flags);
        return false;
    }
    return true;
}
#endif

bool is_new_app(cmd_ctx_t* ctx) {
    if (!ctx->orig_cmd) {
        gouta("Unable to open file: NULL\n");
        return false;
    }
    FIL* f = (FIL*)pvPortMalloc(sizeof(FIL));
    if (!f || f_open(f, ctx->orig_cmd, FA_READ) != FR_OK) {
        vPortFree(f);
        goutf("Unable to open file: '%s'\n", ctx->orig_cmd);
        return false;
    }
    union {
        uint32_t magic;
#if MOS_ELF
        elf32_header elf;
#endif
    } h = { 0 };
    UINT rb;
    const bool ok = f_read(f, &h, sizeof(h), &rb) == FR_OK && rb >= sizeof(h.magic);
    f_close(f);
    vPortFree(f);
    if (!ok) {
        goutf("Unable to read a header: '%s'\n", ctx->orig_cmd);
        return false;
    }
    if (h.magic != MEZ_MAGIC) { // the header is checked on a load of the application
#if MOS_ELF
        if (!is_elf_app(&h.elf, rb, ctx->orig_cmd)) {
            return false;
        }
#else
        goutf("It is not an application (MEZ): '%s'\n", ctx->orig_cmd);
        return false;
#endif
    }
    ctx->stage = VALID;
    if (ctx->next) {
        if (!is_new_app(ctx->next)) return false;
    }
    return true;
}

void cleanup_bootb_ctx(cmd_ctx_t* ctx) {
    // goutf("cleanup_bootb_ctx [%p]\n", ctx);
    bootb_ctx_t* bootb_ctx = ctx->pboot_ctx;
    if (!bootb_ctx) return;
    if (bootb_ctx->sections) {
        if (flash_list) {
            // [min_addr, max_addr) - range of flash, used by the application
            uint32_t min_addr = 0xFFFFFFFF;
            uint32_t max_addr = 0;
            for (node_t* n = bootb_ctx->sections->first; n; n = n->next) {
                sect_entry_t* se = (sect_entry_t*)n->data;
                uint32_t prg_addr = (uint32_t)se->prg_addr;
                if (prg_addr < SRAM_BASE) {
                    if ( min_addr > prg_addr ) min_addr = prg_addr;
                    if ( max_addr < prg_addr + se->size ) max_addr = prg_addr + se->size;
                }
            }
            min_addr &= ~(FLASH_SECTOR_SIZE - 1);
            flash_addr = (size_t)M_OS_APP_TABLE_BASE;
            node_t* fn = flash_list->first;
            while (fn) {
                node_t* nn = fn->next;
                to_flash_rec_t* fse = (to_flash_rec_t*)fn->data;
                uint32_t faddr = fse->offset + XIP_BASE;
                if (faddr >= min_addr && faddr < max_addr) {
                    list_erase_node(flash_list, fn);
                }
                else {
                    faddr += fse->size;
                    if (flash_addr < faddr) {
                        flash_addr = faddr;
                    }
                }
                fn = nn;
            }
        }
        delete_list(bootb_ctx->sections);
        bootb_ctx->sections = 0;
    }
    vPortFree(bootb_ctx);
    ctx->pboot_ctx = 0;
    // gouta("cleanup_bootb_ctx <<\n");
}

bool run_new_app(cmd_ctx_t* ctx) {
    // todo:
    gouta("tba\n");
    return false;
}

static const char* const app_fns[] = { "__required_m_api_verion", "_init", "main", "_fini", "signal" }; // bootb[]
#define APP_FNS_COUNT (sizeof(app_fns) / sizeof(app_fns[0]))
#define APP_FN_MAIN 2
#define RELS_COUNT 32

typedef struct {
    FIL f; // file of the application
    list_t* /*sect_entry_t*/ sections;
#if MOS_ELF
    FIL* ftmp; // image of the flash, 0 - only RAM is used
    size_t flash_base; // address of the image
    size_t flash_end; // next free address in the image
    uint32_t sh_offset;
    uint32_t sh_num;
    uint32_t sym_offset;
    uint32_t sym_num;
    uint32_t str_offset;
    elf32_rel rels[RELS_COUNT];
#endif
} load_ctx_t;

static bool load_bytes(load_ctx_t* c, uint32_t offset, void* p, UINT sz) {
    UINT br;
    return f_lseek(&c->f, offset) == FR_OK && f_read(&c->f, p, sz, &br) == FR_OK && br == sz;
}

// extra - additional bytes for alignment
static void* load_malloc(uint32_t sz, uint32_t extra) {
    if (sz >= configTOTAL_HEAP_SIZE || sz + extra + RESERVED_RAM > xPortGetFreeHeapSize()) {
        goutf("Not enough RAM (%lu bytes are required)\n", sz);
        return 0;
    }
    return pvPortMalloc(sz ? sz + extra : 1);
}

static size_t next_app_flash(void) {
    return (flash_addr + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1);
}

static bool is_app_flash_enough(uint32_t addr, uint32_t size) {
    const uint32_t limit = XIP_BASE + flash_size - LAUNCHER_RESERVED_SIZE;
    if (addr < limit && size <= limit - addr) {
        return true;
    }
    gouta("Not enough flash\n");
    return false;
}

static void show_flash_range(uint32_t base, uint32_t end) {
    goutf("Going to flash: [%lXh]-[%lXh] %luK\n", base, end, 1 + ((end - base) >> 10));
}

static bool load_to_flash(uint8_t* buffer, uint32_t addr) {
    goutf("Erase and write to flash, offset: %lXh\n", addr - XIP_BASE);
    flash_block(buffer, addr - XIP_BASE);
    if (memcmp((const void*)addr, buffer, FLASH_SECTOR_SIZE) == 0) {
        return true;
    }
    gouta("Failed\n");
    return false;
}

static bool add_section(list_t* sections, char* del_addr, uint32_t prg_addr, uint32_t num, uint32_t size) {
    sect_entry_t* se = (sect_entry_t*)pvPortMalloc(sizeof(sect_entry_t));
    if (!se) {
        vPortFree(del_addr);
        return false;
    }
    se->del_addr = del_addr;
    se->prg_addr = (char*)prg_addr;
    se->sec_num = num;
    se->size = size;
    list_push_back(sections, se);
    return true;
}

// memory for text (num = 0) or ram (num = 1), returns address of it, 0 - in case of error
static uint32_t alloc_mez_segment(load_ctx_t* c, uint32_t num, uint32_t size, uint32_t align) {
    const uint32_t mask = (1u << align) - 1;
    char* p = (char*)load_malloc(size, mask >= portBYTE_ALIGNMENT ? mask : 0);
    const uint32_t addr = ((uint32_t)p + mask) & ~mask;
    return p && add_section(c->sections, p, addr, num, size) ? addr : 0;
}

// Loader of .mez applications, see mez.h
static bool load_mez(load_ctx_t* c, bootb_ctx_t* bootb_ctx, bool use_flash) {
    mez_header_t h;
    uint32_t rest = f_size(&c->f) - sizeof(h);
    bool ok = load_bytes(c, 0, &h, sizeof(h)) && h.text_align <= 12 && h.ram_align <= 12 && !h.reserved && h.text_size;
    const uint32_t sizes[] = { h.rels_size, h.text_size, h.data_size };
    for (uint32_t i = 0; ok && i < 3; ++i) {
        ok = sizes[i] <= rest;
        rest -= sizes[i];
    }
    ok = ok && !rest && h.bss_size < configTOTAL_HEAP_SIZE && h.fns[APP_FN_MAIN];
    for (uint32_t i = 0; ok && i < MEZ_FNS_COUNT; ++i) {
        ok = h.fns[i] < h.text_size && (!h.fns[i] || (h.fns[i] & 1));
    }
    if (!ok) {
        gouta("Wrong MEZ header\n");
        return false;
    }
    if (h.cpu && h.cpu != 11 && h.cpu != 12) { // v6-M, v6S-M
        goutf("Unsupported CPU architecture: %d, the application is not for Cortex-M0+\n", h.cpu);
        return false;
    }
    if (!use_flash) {
        HeapStats_t stat;
        vPortGetHeapStats(&stat);
        if ((stat.xAvailableHeapSpaceInBytes >> 1) < h.text_size + h.data_size + h.bss_size ||
            stat.xSizeOfLargestFreeBlockInBytes < h.text_size + (1u << h.text_align) + 64
        ) {
            use_flash = true;
            gouta("Attempt to use flash (by size)\n");
        }
    }
    uint32_t base[2] = { 0, 0 }; // text, ram
    if (use_flash) {
        base[0] = next_app_flash();
        if (!is_app_flash_enough(base[0], h.text_size) || !add_section(c->sections, 0, base[0], 0, h.text_size)) {
            return false;
        }
        show_flash_range(base[0], base[0] + h.text_size);
    } else {
        base[0] = alloc_mez_segment(c, 0, h.text_size, h.text_align);
    }
    const uint32_t ram_size = h.data_size + h.bss_size;
    if (ram_size) {
        base[1] = alloc_mez_segment(c, 1, ram_size, h.ram_align);
    }
    if (!base[0] || (ram_size && !base[1])) {
        return false;
    }
    uint8_t* const rels = (uint8_t*)load_malloc(h.rels_size, 0);
    uint8_t* const buffer = use_flash ? (uint8_t*)load_malloc(FLASH_SECTOR_SIZE, 0) : 0;
    ok = rels && (buffer || !use_flash) && load_bytes(c, sizeof(h), rels, h.rels_size);
    const uint8_t* rel = rels;
    const uint8_t* const rels_end = rels + h.rels_size;
    const uint32_t image_size = h.text_size + h.data_size;
    uint32_t pos = 0; // of the next word to be changed
    uint32_t target = 0; // address to be added to it
    bool has_rel = false;
    for (uint32_t off = 0; ok && off < image_size; ) {
        uint8_t* p = (uint8_t*)base[0];
        uint32_t n = h.text_size;
        if (off >= h.text_size) {
            p = (uint8_t*)base[1];
            n = h.data_size;
        } else if (use_flash) {
            p = buffer;
            n = h.text_size - off;
            if (n > FLASH_SECTOR_SIZE) n = FLASH_SECTOR_SIZE;
            memset(buffer, 0xFF, FLASH_SECTOR_SIZE);
        }
        ok = load_bytes(c, sizeof(h) + h.rels_size + off, p, n);
        while (ok) {
            if (!has_rel) {
                if (rel == rels_end) break;
                uint32_t v = 0;
                for (uint32_t shift = 0; rel < rels_end; shift += 7) {
                    const uint8_t b = *rel++;
                    v |= (uint32_t)(b & 0x7F) << shift;
                    if (!(b & 0x80) || shift >= 28) break;
                }
                pos += v >> 1;
                target = base[v & 1];
                has_rel = true;
            }
            if (pos >= off + n) break; // it is not for this part
            ok = target && pos >= off && pos + 4 <= off + n;
            if (ok) {
                uint32_t v; // it may be not aligned
                memcpy(&v, p + pos - off, 4);
                v += target;
                memcpy(p + pos - off, &v, 4);
                has_rel = false;
            }
        }
        if (ok && p == buffer) {
            ok = load_to_flash(buffer, base[0] + off);
        }
        off += n;
    }
    ok = ok && !has_rel && rel == rels_end;
    vPortFree(buffer);
    vPortFree(rels);
    if (!ok) {
        gouta("Unable to load MEZ image\n");
        return false;
    }
    if (ram_size) {
        memset((void*)(base[1] + h.data_size), 0, h.bss_size);
    }
    for (uint32_t i = 0; i < MEZ_FNS_COUNT; ++i) {
        bootb_ctx->bootb[i] = (bootb_ptr_t)(h.fns[i] ? base[0] + h.fns[i] : 0);
    }
    return true;
}

#if MOS_ELF
// Loader of .elf applications.
// The sections are not loaded recursively: an address is assigned to the section on the first link to it (or to one
// of the functions below), and the section is placed to the end of the list. So the list grows, while it is processed.
// In case of flash is used, only one section is kept in RAM, till it is written to the temporary file.
static bool load_shdr(load_ctx_t* c, uint32_t sec_num, elf32_shdr* psh) {
    if (sec_num < c->sh_num && load_bytes(c, c->sh_offset + sec_num * sizeof(elf32_shdr), psh, sizeof(elf32_shdr))) {
        return true;
    }
    goutf("Unable to read section #%lu info\n", sec_num);
    return false;
}

// Address of the section in the loaded application, 0 - in case of error
static uint32_t sec_prg_addr(load_ctx_t* c, uint32_t sec_num) {
    for (node_t* n = c->sections->first; n; n = n->next) {
        sect_entry_t* se = (sect_entry_t*)n->data;
        if (se->sec_num == sec_num) {
            return (uint32_t)se->prg_addr;
        }
    }
    elf32_shdr sh;
    if (!load_shdr(c, sec_num, &sh)) {
        return 0;
    }
    const uint32_t mask = sh.sh_addralign ? sh.sh_addralign - 1 : 0;
    if (!(sh.sh_flags & SHF_ALLOC) || (mask & sh.sh_addralign) || mask >= FLASH_SECTOR_SIZE) {
        goutf("Unsupported section #%lu\n", sec_num);
        return 0;
    }
    char* del_addr = 0;
    uint32_t prg_addr;
    if (c->ftmp && !(sh.sh_flags & SHF_WRITE)) {
        prg_addr = (c->flash_end + mask) & ~mask;
        if (!is_app_flash_enough(prg_addr, sh.sh_size)) {
            return 0;
        }
        c->flash_end = prg_addr + sh.sh_size;
    } else {
        del_addr = (char*)load_malloc(sh.sh_size, mask >= portBYTE_ALIGNMENT ? mask : 0);
        if (!del_addr) {
            return 0;
        }
        prg_addr = ((uint32_t)del_addr + mask) & ~mask;
    }
    if (!add_section(c->sections, del_addr, prg_addr, sec_num, sh.sh_size)) {
        return 0;
    }
    #if DEBUG_APP_LOAD
    goutf("Section #%d (%d bytes) -> %ph\n", sec_num, sh.sh_size, prg_addr);
    #endif
    return prg_addr;
}

// BL, p - instruction to be fixed, pc - its address in the loaded application
static bool link_thm_call(uint16_t* p, uint32_t pc, uint32_t target) {
    const uint32_t i0 = p[0];
    const uint32_t i1 = p[1];
    if ((i0 & 0xF800) != 0xF000 || (i1 & 0xD000) != 0xD000) {
        return false;
    }
    // offset is S:I1:I2:imm10:imm11:0, where I1 = !(J1 ^ S); I2 = !(J2 ^ S)
    uint32_t s = (i0 >> 10) & 1;
    uint32_t offset = (0 - s) << 24;
    offset |= (((i1 >> 13) ^ s ^ 1) & 1) << 23;
    offset |= (((i1 >> 11) ^ s ^ 1) & 1) << 22;
    offset |= (i0 & 0x03FF) << 12;
    offset |= (i1 & 0x07FF) << 1;
    offset += target - pc;
    if (offset + (1u << 24) >= (1u << 25)) { // +/- 16 MB, it is not possible to call flash from RAM
        return false;
    }
    s = offset >> 31;
    p[0] = 0xF000 | (s << 10) | ((offset >> 12) & 0x03FF);
    p[1] = 0xD000 | ((((offset >> 23) ^ s ^ 1) & 1) << 13) | ((((offset >> 22) ^ s ^ 1) & 1) << 11) | ((offset >> 1) & 0x07FF);
    return true;
}

static bool link_section(load_ctx_t* c, const sect_entry_t* se, uint8_t* ram, const elf32_shdr* prel) {
    const uint32_t num = prel->sh_size / sizeof(elf32_rel);
    for (uint32_t i = 0; i < num; ++i) {
        const uint32_t n = i % RELS_COUNT;
        if (!n) {
            const uint32_t cnt = num - i < RELS_COUNT ? num - i : RELS_COUNT;
            if (!load_bytes(c, prel->sh_offset + i * sizeof(elf32_rel), c->rels, cnt * sizeof(elf32_rel))) {
                goutf("Unable to read REL record #%lu of section #%d\n", i, se->sec_num);
                return false;
            }
        }
        const uint32_t offset = c->rels[n].rel_offset;
        const uint32_t sym_num = c->rels[n].rel_info >> 8;
        const uint32_t type = c->rels[n].rel_info & 0xFF;
        elf32_sym sym;
        if (sym_num >= c->sym_num || !load_bytes(c, c->sym_offset + sym_num * sizeof(sym), &sym, sizeof(sym))) {
            goutf("Unable to read .symtab record #%lu\n", sym_num);
            return false;
        }
        if (sym.st_shndx == SHN_UNDEF || sym.st_shndx >= SHN_LORESERVE) {
            char name[40] = { 0 };
            load_bytes(c, c->str_offset + sym.st_name, name, sizeof(name) - 1); // it may be shorter, than requested
            goutf("Undefined (%Xh) symbol: '%s'\n", sym.st_shndx, name);
            return false;
        }
        const uint32_t target = sec_prg_addr(c, sym.st_shndx);
        if (!target) {
            return false;
        }
        bool ok = se->size >= 4 && offset <= se->size - 4;
        if (ok && type == R_ARM_ABS32) {
            uint32_t v; // the link may be not aligned
            memcpy(&v, ram + offset, 4);
            v += target + sym.st_value;
            memcpy(ram + offset, &v, 4);
        } else if (ok && type == R_ARM_THM_CALL && !(offset & 1)) {
            ok = link_thm_call((uint16_t*)(ram + offset), (uint32_t)se->prg_addr + offset, target + sym.st_value);
        } else {
            ok = false;
        }
        if (!ok) {
            goutf("Unsupported REL type: %lu, section #%d + %lXh\n", type, se->sec_num, offset);
            return false;
        }
    }
    return true;
}

static bool load_section(load_ctx_t* c, const sect_entry_t* se) {
    elf32_shdr sh;
    if (!load_shdr(c, se->sec_num, &sh)) {
        return false;
    }
    uint8_t* ram = (uint8_t*)(se->del_addr ? se->prg_addr : load_malloc(se->size, 0));
    if (!ram) {
        return false;
    }
    bool ok = true;
    if (sh.sh_type == SHT_NOBITS) {
        memset(ram, 0, se->size);
    } else if (!load_bytes(c, sh.sh_offset, ram, se->size)) {
        goutf("Unable to read section #%d\n", se->sec_num);
        ok = false;
    }
    for (uint32_t i = 1; ok && i < c->sh_num; ++i) {
        ok = load_shdr(c, i, &sh);
        if (!ok || sh.sh_info != se->sec_num) continue;
        if (sh.sh_type == REL_SEC) {
            ok = link_section(c, se, ram, &sh);
        } else if (sh.sh_type == SHT_RELA) {
            goutf("Unsupported RELA section #%lu\n", i);
            ok = false;
        }
    }
    if (!se->del_addr) {
        if (ok) {
            UINT bw;
            ok = f_lseek(c->ftmp, (size_t)se->prg_addr - c->flash_base) == FR_OK &&
                 f_write(c->ftmp, ram, se->size, &bw) == FR_OK && bw == se->size;
            if (!ok) {
                goutf("Unable to write %lu bytes to '%s'\n", se->size, _flash_me);
            }
        }
        vPortFree(ram);
    }
    return ok;
}

// M-OS works on Cortex-M0+ (ARMv6-M) only, an application for Cortex-M33 (M-OS 2) uses unknown instructions
static bool is_supported_cpu(load_ctx_t* c, const elf32_shdr* psh) {
    uint8_t b[128];
    const uint32_t sz = psh->sh_size < sizeof(b) ? psh->sh_size : sizeof(b);
    if (!load_bytes(c, psh->sh_offset, b, sz)) {
        return false;
    }
    // 'A', length (4 bytes), "aeabi", 0, Tag_File (1), length (4 bytes), pairs of tag and value
    for (uint32_t i = 16; i + 1 < sz; i += 2) {
        const uint8_t tag = b[i];
        if (tag == 4 || tag == 5) { // Tag_CPU_raw_name, Tag_CPU_name
            while (i + 1 < sz && b[i + 1]) ++i;
        } else if (tag == 6) { // Tag_CPU_arch
            const uint8_t arch = b[i + 1];
            if (arch == 11 || arch == 12) { // v6-M, v6S-M
                return true;
            }
            goutf("Unsupported CPU architecture: %d, the application is not for Cortex-M0+\n", arch);
            return false;
        } else {
            break; // all other tags are placed after Tag_CPU_arch
        }
    }
    return true; // not specified
}

static bool load_sections(load_ctx_t* c, bootb_ctx_t* bootb_ctx) {
    elf32_header ehdr;
    if (!load_bytes(c, 0, &ehdr, sizeof(ehdr))) {
        gouta("Unable to read an ELF file header\n");
        return false;
    }
    c->sh_offset = ehdr.sh_offset;
    c->sh_num = ehdr.sh_num;
    elf32_shdr sh;
    uint32_t str_num = 0;
    for (uint32_t i = 1; i < c->sh_num; ++i) {
        if (!load_shdr(c, i, &sh)) {
            return false;
        }
        if (sh.sh_type == SHT_SYMTAB) {
            c->sym_offset = sh.sh_offset;
            c->sym_num = sh.sh_size / sizeof(elf32_sym);
            str_num = sh.sh_link;
        } else if (sh.sh_type == SHT_ARM_ATTRIBUTES && !is_supported_cpu(c, &sh)) {
            return false;
        }
    }
    if (!str_num) {
        gouta("Unable to find .symtab section\n");
        return false;
    }
    if (!load_shdr(c, str_num, &sh)) {
        return false;
    }
    c->str_offset = sh.sh_offset;
    // lookup for the functions to be called by M-OS
    struct {
        uint32_t sec_num;
        uint32_t value;
    } fns[APP_FNS_COUNT] = { 0 };
    char* strtab = (char*)load_malloc(sh.sh_size, 0);
    if (!strtab) {
        return false;
    }
    bool ok = sh.sh_size && load_bytes(c, sh.sh_offset, strtab, sh.sh_size) && !strtab[sh.sh_size - 1];
    for (uint32_t i = 0; ok && i < c->sym_num; ++i) {
        elf32_sym sym;
        ok = load_bytes(c, c->sym_offset + i * sizeof(sym), &sym, sizeof(sym)) && sym.st_name < sh.sh_size;
        if (!ok || sym.st_info != STR_TAB_GLOBAL_FUNC || sym.st_shndx >= SHN_LORESERVE) continue;
        for (uint32_t j = 0; j < APP_FNS_COUNT; ++j) {
            if (strcmp(app_fns[j], strtab + sym.st_name) == 0) {
                fns[j].sec_num = sym.st_shndx;
                fns[j].value = sym.st_value;
            }
        }
    }
    vPortFree(strtab);
    if (!ok) {
        gouta("Unable to read .symtab/.strtab sections\n");
        return false;
    }
    if (!fns[APP_FN_MAIN].sec_num) {
        gouta("'main' global function is not found\n");
        return false;
    }
    for (uint32_t j = 0; j < APP_FNS_COUNT; ++j) {
        if (!fns[j].sec_num) continue;
        const uint32_t addr = sec_prg_addr(c, fns[j].sec_num);
        if (!addr) {
            return false;
        }
        bootb_ctx->bootb[j] = (bootb_ptr_t)(addr + fns[j].value);
    }
    for (node_t* n = c->sections->first; n; n = n->next) {
        if (!load_section(c, (const sect_entry_t*)n->data)) {
            return false;
        }
    }
    return true;
}

static bool flash_image(load_ctx_t* c) {
    if (c->flash_end == c->flash_base) {
        return true;
    }
    show_flash_range(c->flash_base, c->flash_end);
    uint8_t* buffer = (uint8_t*)load_malloc(FLASH_SECTOR_SIZE, 0);
    bool ok = buffer && f_lseek(c->ftmp, 0) == FR_OK;
    for (size_t addr = c->flash_base; ok && addr < c->flash_end; addr += FLASH_SECTOR_SIZE) {
        UINT br;
        ok = f_read(c->ftmp, buffer, FLASH_SECTOR_SIZE, &br) == FR_OK && br;
        ok = ok && load_to_flash(buffer, addr);
    }
    vPortFree(buffer);
    return ok;
}

static bool open_flash_image(load_ctx_t* c) {
    char* tmp = get_ctx_var(get_cmd_startup_ctx(), TEMP);
    char* flash_me_file = concat(tmp ? tmp : "", _flash_me);
    c->ftmp = (FIL*)pvPortMalloc(sizeof(FIL));
    bool ok = c->ftmp && f_open(c->ftmp, flash_me_file, FA_READ | FA_WRITE | FA_CREATE_ALWAYS) == FR_OK;
    if (!ok) {
        goutf("Unable to open file '%s'\n", flash_me_file);
        vPortFree(c->ftmp);
        c->ftmp = 0;
    }
    vPortFree(flash_me_file);
    c->flash_base = c->flash_end = next_app_flash();
    return ok;
}

static bool load_elf(load_ctx_t* c, bootb_ctx_t* bootb_ctx, bool use_flash) {
    if (!use_flash && (xPortGetFreeHeapSize() >> 1) < f_size(&c->f)) {
        use_flash = true;
        gouta("Attempt to use flash (by size)\n");
    }
    const bool ok = (!use_flash || open_flash_image(c)) && load_sections(c, bootb_ctx) && (!c->ftmp || flash_image(c));
    if (c->ftmp) {
        f_close(c->ftmp);
        vPortFree(c->ftmp);
    }
    return ok;
}
#endif

bool load_app(cmd_ctx_t* ctx) {
    if (!ctx->orig_cmd) {
        gouta("Unable to load file: NULL\n");
        return false;
    }
    cleanup_bootb_ctx(ctx);
    bool ok = false;
    load_ctx_t* c = 0;
    bootb_ctx_t* bootb_ctx = 0;
    if (xPortGetFreeHeapSize() > sizeof(load_ctx_t) + 2048) { // + some reserve for the list of sections
        c = (load_ctx_t*)pvPortCalloc(1, sizeof(load_ctx_t));
        bootb_ctx = (bootb_ctx_t*)pvPortCalloc(1, sizeof(bootb_ctx_t));
    }
    if (!bootb_ctx || !c) {
        gouta("Not enough RAM\n");
        vPortFree(bootb_ctx);
        goto e;
    }
    ctx->pboot_ctx = bootb_ctx;
    c->sections = bootb_ctx->sections = new_list_v(0, (dealloc_fn_ptr_t)sect_entry_deallocator, 0);
    if (f_open(&c->f, ctx->orig_cmd, FA_READ) != FR_OK) {
        goutf("Unable to open file: '%s'\n", ctx->orig_cmd);
        goto e;
    }
    if (ctx->forse_flash) {
        gouta("Attempt to use flash (Alt+Enter)\n");
    }
#if MOS_ELF
    uint32_t magic;
    if (load_bytes(c, 0, &magic, sizeof(magic)) && magic == ELF_MAGIC) {
        ok = load_elf(c, bootb_ctx, ctx->forse_flash);
    } else
#endif
    ok = load_mez(c, bootb_ctx, ctx->forse_flash);
    f_close(&c->f);
e:
    vPortFree(c);
    if (!ok) {
        cleanup_bootb_ctx(ctx);
        goutf("Failed to load '%s'\n", ctx->orig_cmd);
        ctx->ret_code = -1;
        if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) vTaskDelay(3000); // the screen may be redrawn by COMSPEC
        return false;
    }
    #if DEBUG_APP_LOAD
    for (size_t i = 0; i < APP_FNS_COUNT; ++i) goutf("%s: [%p]\n", app_fns[i], bootb_ctx->bootb[i]);
    #endif
    ctx->stage = LOAD;
    return !ctx->next || load_app(ctx->next);
}

// Video driver: an application, `main` of it installs the driver and returns 0, and it stays in RAM till reboot.
// It is executed before start of the scheduler, so there are no tasks and context there
bool load_driver(const char* pathname) {
    cmd_ctx_t* ctx = (cmd_ctx_t*)pvPortCalloc(1, sizeof(cmd_ctx_t));
    if (!ctx) return false;
    ctx->orig_cmd = copy_str(pathname);
    if (load_app(ctx)) {
        bootb_ptr_t* fns = ctx->pboot_ctx->bootb;
        const int rav = fns[0] ? fns[0]() : MIN_API_VERSION;
        if (rav > M_API_VERSION || rav < DRV_API_VERSION) {
            goutf("'%s' uses M-API v.%d, provided: %d\n", pathname, rav, M_API_VERSION);
        } else {
            if (fns[1]) fns[1]();
            const graphics_driver_t* prev = get_graphics_driver();
            if (fns[2]() == 0 && get_graphics_driver() != prev && graphics_set_mode(graphics_get_default_mode())) {
                return true;
            }
            graphics_install_driver(0, 0, 0);
            graphics_set_mode(graphics_get_default_mode());
            goutf("'%s' is not started\n", pathname);
        }
    }
    remove_ctx(ctx);
    return false;
}

volatile bootb_ptr_t bootb_sync_signal = NULL;
#if DEBUG_HEAP_SIZE
void vShowAlloc( void );
#endif

static void exec_sync(cmd_ctx_t* ctx) {
    #if DEBUG_APP_LOAD
         goutf("orig_cmd: [%p] %s, pipe: [%p] ", ctx, ctx->orig_cmd, ctx->next);
         if (ctx->argc) {
            goutf("%d argc [", ctx->argc);
            for(int i = 0; i < ctx->argc; i++) {
                goutf("%s ", ctx->argv[i]);
            }
            goutf("]\n");
         } else {
            goutf("0 argc\n");
         }
    #endif
    const TaskHandle_t th = xTaskGetCurrentTaskHandle();
    vTaskSetThreadLocalStoragePointer(th, 0, ctx);

    bootb_ctx_t* bootb_ctx = ctx->pboot_ctx;
    #if DEBUG_APP_LOAD
    goutf("__required_m_api_verion: [%p]\n", bootb_ctx->bootb[0]);
    #endif
    int rav = bootb_ctx->bootb[0] ? bootb_ctx->bootb[0]() : MIN_API_VERSION;
    #if DEBUG_APP_LOAD
    goutf("rav: %d\n", rav);
    #endif
    if (rav > M_API_VERSION) {
        goutf("Required by application '%s' M-API version %d is grater than provided (%d)\n",  ctx->argv[0], rav, M_API_VERSION);
        ctx->ret_code = -2;
        return;
    }
    if (rav < MIN_API_VERSION) { // unsupported earliest versions
        goutf("Application '%s' uses M-API version %d, that less than minimal required version: %d\n", ctx->argv[0], rav, MIN_API_VERSION);
        ctx->ret_code = -3;
        return;
    }
    if (bootb_ctx->bootb[1]) {
        bootb_ctx->bootb[1]();
        #if DEBUG_APP_LOAD
        gouta("_init done\n");
        #endif
    }
    #if DEBUG_APP_LOAD
    goutf("EXEC main: [%p]\n", bootb_ctx->bootb[2]);
    goutf("EXEC signal: [%p]\n", bootb_sync_signal);
    #endif
    bootb_sync_signal = bootb_ctx->bootb[4];
    int res = bootb_ctx->bootb[2] ? bootb_ctx->bootb[2]() : -3;
    bootb_sync_signal = NULL;
    #if DEBUG_APP_LOAD
    goutf("EXEC RET_CODE: %d -> _fini: %p\n", res, bootb_ctx->bootb[3]);
    #endif
    if (bootb_ctx->bootb[3]) {
        bootb_ctx->bootb[3]();
        #if DEBUG_APP_LOAD
        gouta("_fini done\n");
        #endif
    }
    ctx->ret_code = res;
}

static void vAppDetachedTask(void *pv) {
    cmd_ctx_t* ctx = (cmd_ctx_t*)pv;
    #if DEBUG_APP_LOAD
    goutf("vAppDetachedTask: %s [%p]\n", ctx->orig_cmd, ctx);
    #endif
    const TaskHandle_t th = xTaskGetCurrentTaskHandle();
    vTaskSetThreadLocalStoragePointer(th, 0, ctx);
    exec_sync(ctx);
    remove_ctx(ctx);
    #if DEBUG_APP_LOAD
    goutf("vAppDetachedTask: [%p] <<<\n", ctx);
    #endif
    vTaskDelete( NULL );
}

void exec(cmd_ctx_t* ctx) {
    cmd_ctx_t* const first = ctx;
    do {
        cmd_ctx_t* pipe_ctx = ctx->next;
        #if DEBUG_APP_LOAD
        goutf("EXEC [%p]->[%p]\n", ctx, pipe_ctx);
        #endif
        if (ctx->detached) {
            cmd_ctx_t* ctxi = clone_ctx(ctx);
            #if DEBUG_APP_LOAD
            goutf("Clone ctx [%p]->[%p]\n", ctx, ctxi);
            #endif
            if (pdPASS != xTaskCreate(vAppDetachedTask, ctxi->argv[0], 1024/*x 4 = 4096*/, ctxi, configMAX_PRIORITIES - 1, NULL)) {
                goutf("Unable to start '%s'\n", ctxi->orig_cmd);
                remove_ctx(ctxi);
            }
            cleanup_ctx(ctx);
        } else {
            exec_sync(ctx);
            cleanup_bootb_ctx(ctx);
            if (ctx->stage != PREPARED) { // it is expected cmd/cmd0 will prepare ctx for next run for application, in other case - cleanup ctx
                cleanup_ctx(ctx);
            }
#if DEBUG_HEAP_SIZE
    {
        vShowAlloc();
        size_t free_sz = xPortGetFreeHeapSize();
        goutf(" free_sz: %d\n", free_sz);
    }
#endif
            #if DEBUG_APP_LOAD
            goutf("EXEC [%p] <<\n", ctx);
            #endif
        }
        if (ctx != first) { // was created for the pipe
            vTaskSetThreadLocalStoragePointer(xTaskGetCurrentTaskHandle(), 0, first);
            remove_ctx(ctx);
        }
        ctx = pipe_ctx;
    } while(ctx);
}

void mallocFailedHandler() {
    gouta("WARN: malloc failed\n");
    {
        HeapStats_t stat;
        vPortGetHeapStats(&stat);
        goutf(
            "Heap memory: %d (%dK)\n"
            " available bytes total: %d (%dK)\n"
            "         largets block: %d (%dK)\n",
            configTOTAL_HEAP_SIZE, configTOTAL_HEAP_SIZE >> 10,
            stat.xAvailableHeapSpaceInBytes, stat.xAvailableHeapSpaceInBytes >> 10,
            stat.xSizeOfLargestFreeBlockInBytes, stat.xSizeOfLargestFreeBlockInBytes >> 10
        );
        goutf(
            "        smallest block: %d (%dK)\n"
            "           free blocks: %d\n"
            "    min free remaining: %d (%dK)\n"
            "           allocations: %d\n"
            "                 frees: %d\n",
            stat.xSizeOfSmallestFreeBlockInBytes, stat.xSizeOfSmallestFreeBlockInBytes >> 10,
            stat.xNumberOfFreeBlocks,
            stat.xMinimumEverFreeBytesRemaining, stat.xMinimumEverFreeBytesRemaining >> 10,
            stat.xNumberOfSuccessfulAllocations, stat.xNumberOfSuccessfulFrees
        );
    }
}

void overflowHook( TaskHandle_t pxTask, char *pcTaskName ) {
    goutf("WARN: stack overflow on task: '%s'\n", pcTaskName);
}

void vCmdTask(void *pv) {
    const TaskHandle_t th = xTaskGetCurrentTaskHandle();
    cmd_ctx_t* ctx = get_cmd_startup_ctx();
    vTaskSetThreadLocalStoragePointer(th, 0, ctx);
    while(1) {
#if DEBUG_HEAP_SIZE
    {
        vShowAlloc();
        size_t free_sz = xPortGetFreeHeapSize();
        goutf(" free_sz: %d (before)\n", free_sz);
    }
#endif
        if (!ctx->argc && !ctx->argv) {
            ctx->argc = 1;
            ctx->argv = (char**)pvPortMalloc(sizeof(char*));
            char* comspec = get_ctx_var(ctx, "COMSPEC");
            ctx->argv[0] = copy_str(comspec);
            if(ctx->orig_cmd) vPortFree(ctx->orig_cmd);
            ctx->orig_cmd = copy_str(comspec);
        }
        // goutf("Lookup for: %s\n", ctx->orig_cmd);
        // goutf("be [%p]\n", xPortGetFreeHeapSize());
        bool b_exists = exists(ctx);
        // goutf("ae [%p]\n", xPortGetFreeHeapSize());
        if (b_exists) {
            size_t len = strlen(ctx->orig_cmd); // TODO: more than one?
            // goutf("Command found: %s\n", ctx->orig_cmd);
            if (len > 3 && strcmp(ctx->orig_cmd + len - 4, ".uf2") == 0) {
                if(load_firmware(ctx->orig_cmd)) { // TODO: by ctx
                    ctx->stage = LOAD;
                    vTaskSetThreadLocalStoragePointer(th, 0, ctx);
                    //run_app(ctx->orig_cmd);
                    ((boota_ptr_t)M_OS_APP_TABLE_BASE[0])(ctx->orig_cmd); // TODO: 0 - 2nd page, what exactly page used by app?
                    // goutf("RET_CODE: %d\n", res);
                    ctx->stage = EXECUTED;
                    cleanup_ctx(ctx);
                } else {
                    goutf("Unable to execute command: '%s' (failed to load it)\n", ctx->orig_cmd);
                    ctx->stage = INVALIDATED;
                    goto e;
                }
            } else if(is_new_app(ctx)) {
                // gouta("Command has appropriate format\n");
                if (load_app(ctx)) {
                    // goutf("Load passed for: %s\n", ctx->orig_cmd);
                    exec(ctx);
                   // while(!__getch());
                    // goutf("Exec passed for: %s\n", ctx->orig_cmd);
                } else {
                    goutf("Unable to execute command: '%s' (failed to load it)\n", ctx->orig_cmd);
                    ctx->stage = INVALIDATED;
                    goto e;
                }
            } else {
                goutf("Unable to execute command: '%s' (unknown format)\n", ctx->orig_cmd);
                ctx->stage = INVALIDATED;
                goto e;
            }
        } else {
            goutf("Illegal command: '%s'\n", ctx->orig_cmd);
            ctx->stage = INVALIDATED;
            goto e;
        }
        // repair system context
        ctx = get_cmd_startup_ctx();
        vTaskSetThreadLocalStoragePointer(th, 0, ctx);
        continue;
e:
        remove_pipe(ctx);
        cleanup_bootb_ctx(ctx);
        cleanup_ctx(ctx);
    }
    vTaskDelete( NULL );
}

// support sygnal for current "sync_ctx" context only for now
void app_signal(void) {
    if (bootb_sync_signal) bootb_sync_signal();
}

int kill(uint32_t task_number) {
    configRUN_TIME_COUNTER_TYPE ulTotalRunTime;
    volatile UBaseType_t uxArraySize = uxTaskGetNumberOfTasks();
    TaskStatus_t *pxTaskStatusArray = pvPortMalloc( uxArraySize * sizeof( TaskStatus_t ) );
    uxArraySize = uxTaskGetSystemState( pxTaskStatusArray, uxArraySize, &ulTotalRunTime );
    int res = 0;
    for ( UBaseType_t x = 0; x < uxArraySize; x++ ) {
        if (pxTaskStatusArray[ x ].xTaskNumber == task_number) {
            res = 1;
            cmd_ctx_t* ctx = (cmd_ctx_t*) pvTaskGetThreadLocalStoragePointer(pxTaskStatusArray[ x ].xHandle, 0);
            if (ctx) {
                ctx->stage = SIGTERM;
                if (ctx->pboot_ctx && ctx->pboot_ctx->bootb[4]) {
                    ctx->pboot_ctx->bootb[4](); // signal SIGTERM
                    res = 2;
                }
            } else {
                res = 3;
            }
            break;
        }
    }
    vPortFree( pxTaskStatusArray );
    return res;
}

void __not_in_flash_func(reboot_me)(void) {
    reboot_is_requested = true;
}
