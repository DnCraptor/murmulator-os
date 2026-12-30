#include "m-os-api.h"
#include "m-os-api-sdtfn.h"
#include "m-os-api-math.h"

#define BUFFS    8 // a power of 2
#define MAX_SIZE 8192 // of a buffer, in bytes
#define MIN_SIZE 512
#define SILENCE  64
#define MAX_FREQ 96000

typedef struct chunk {
    char id[4];
    uint32_t size;
} chunk_t;

typedef struct fmt {
    uint16_t tag; // 1 - PCM, 0xFFFE - see sub_tag
    uint16_t ch;
    uint32_t freq;
    uint32_t bytes_per_second;
    uint16_t bytes_per_sample; // for all channels
    uint16_t bits; // for one channel
    // the following part exists only for the size >= 40
    uint16_t ext_size;
    uint16_t valid_bits;
    uint32_t ch_mask;
    uint16_t sub_tag;
} fmt_t;

static FIL f;
static FIL* err;
static fmt_t w;
static uint32_t left; // bytes of the sound to be read
static uint32_t buff_size; // in bytes
static char* buffs;
static size_t sizes[BUFFS]; // in 16-bit values
static volatile uint32_t rd, wr; // counters of played and filled buffers
static volatile uint32_t missed;
static volatile bool playing, last;
static int16_t silence[SILENCE];

static bool read(void* p, UINT size) {
    UINT rb;
    return f_read(&f, p, size, &rb) == FR_OK && rb == size;
}

static void print_tags(uint32_t size) { // LIST
    static const struct { char id[4]; char name[12]; } names[] = {
        { "INAM", "Title" }, { "IART", "Artist" }, { "IPRD", "Album" }, { "IGNR", "Genre" }, { "ICRD", "Date" },
        { "ICMT", "Comment" }, { "ICOP", "Copyright" }, { "ISFT", "Software" }
    };
    char s[80];
    chunk_t c;
    if (size < 4 || !read(s, 4) || strncmp(s, "INFO", 4) != 0) return;
    size -= 4;
    while (size > sizeof(c) && read(&c, sizeof(c))) {
        size -= sizeof(c);
        if (c.size > size) return;
        FSIZE_t next = f_tell(&f) + c.size + (c.size & 1);
        size_t n = c.size < sizeof(s) - 1 ? c.size : sizeof(s) - 1;
        if (!read(s, n)) return;
        s[n] = 0;
        for (char* p = s; *p; ++p) {
            if ((uint8_t)*p < ' ') *p = ' ';
        }
        const char* name = NULL;
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            if (strncmp(names[i].id, c.id, 4) == 0) name = names[i].name;
        }
        if (name) {
            printf("%s: %s\n", name, s);
        } else {
            printf("%c%c%c%c: %s\n", c.id[0], c.id[1], c.id[2], c.id[3], s);
        }
        if (size <= c.size + 1 || f_lseek(&f, next) != FR_OK) return;
        size -= c.size + (c.size & 1);
    }
}

// read everything before the sound
static bool header(const char* name) {
    char riff[12];
    chunk_t c;
    if (!read(riff, 12) || strncmp(riff, "RIFF", 4) != 0 || strncmp(riff + 8, "WAVE", 4) != 0) {
        fprintf(err, "It is not a wav file: '%s'\n", name);
        return false;
    }
    while (read(&c, sizeof(c))) {
        FSIZE_t start = f_tell(&f);
        FSIZE_t rest = f_size(&f) - start;
        if (strncmp(c.id, "data", 4) == 0) {
            if (!w.ch) break;
            left = c.size < rest ? c.size : rest; // the size may be unknown, if the file was not finished
            return true;
        }
        if (c.size >= rest) break;
        if (strncmp(c.id, "fmt ", 4) == 0) {
            if (c.size < 16 || !read(&w, c.size < sizeof(w) ? c.size : sizeof(w))) break;
            if (w.tag == 0xFFFE && c.size >= 40) w.tag = w.sub_tag;
            if (w.tag != 1) {
                fprintf(err, "Unsupported format: %d (1 - PCM is expected)\n", w.tag);
                return false;
            }
            if (w.ch != 1 && w.ch != 2) {
                fprintf(err, "Unsupported number of channels: %d (1 or 2 is expected)\n", w.ch);
                return false;
            }
            if (w.bits != 8 && w.bits != 16 && w.bits != 24 && w.bits != 32) {
                fprintf(err, "Unsupported bits per sample: %d (8, 16, 24 or 32 is expected)\n", w.bits);
                return false;
            }
            if (!w.freq || w.freq > MAX_FREQ) {
                fprintf(err, "Unsupported frequency: %lu Hz (up to %d is expected)\n", w.freq, MAX_FREQ);
                return false;
            }
        } else if (strncmp(c.id, "LIST", 4) == 0) {
            print_tags(c.size);
        }
        if (f_lseek(&f, start + c.size + (c.size & 1)) != FR_OK) break;
    }
    fprintf(err, "No sound in the file: '%s'\n", name);
    return false;
}

// fill one buffer by 16-bit values, returns count of them; 0 - the end, < 0 - error
static int fill(int16_t* out) {
    uint32_t bytes = w.bits >> 3;
    uint32_t n = buff_size / (bytes < 2 ? 2 : bytes) & ~1; // values
    if (n > left / bytes) n = left / bytes;
    if (w.ch == 2) n &= ~1;
    if (!n) return 0;
    uint8_t* p = (uint8_t*)out;
    if (bytes == 1) p += n; // to be converted in place
    if (!read(p, n * bytes)) return -1;
    left -= n * bytes;
    if (bytes == 1) {
        for (uint32_t i = 0; i < n; ++i) out[i] = (p[i] ^ 0x80) << 8;
    } else if (bytes > 2) { // two high bytes
        p += bytes - 2;
        for (uint32_t i = 0; i < n; ++i, p += bytes) out[i] = p[0] | p[1] << 8;
    }
    return n;
}

static char* pcm_next(size_t* size) { // is executed on core#1
    bool was = playing;
    if (was) ++rd;
    playing = rd != wr;
    if (playing) {
        uint32_t i = rd & (BUFFS - 1);
        *size = sizes[i];
        return buffs + i * buff_size;
    }
    if (was && !last) ++missed;
    *size = SILENCE;
    return (char*)silence;
}

static bool play(void) {
    bool keys = !get_cmd_ctx()->detached; // the keyboard belongs to other application otherwise
    bool started = false;
    int n = 1;
    while (!marked_to_exit && !(keys && getch_now() == CHAR_CODE_ESC)) {
        if (n > 0 && wr - rd < BUFFS) {
            uint32_t i = wr & (BUFFS - 1);
            n = fill((int16_t*)(buffs + i * buff_size));
            if (n > 0) {
                sizes[i] = n;
                __asm volatile ("" ::: "memory"); // samples should be stored before the counter
                ++wr;
            }
            continue;
        }
        if (n <= 0) last = true;
        if (!started) {
            started = true;
            pcm_set_buffer(NULL, 0, 0, NULL); // forget the buffer of the previous player
            pcm_setup(w.freq);
            pcm_set_buffer(silence, w.ch, SILENCE, pcm_next);
        }
        if (last && rd == wr) break;
        vTaskDelay(1);
    }
    if (started) {
        pcm_cleanup();
        pcm_set_buffer(NULL, 0, 0, NULL);
        vTaskDelay(2); // core#1 may be still in the callback
    }
    if (missed) printf("Reading was late %lu times\n", missed);
    return n >= 0;
}

int main(void) {
    marked_to_exit = false;
    cmd_ctx_t* ctx = get_cmd_ctx();
    err = ctx->std_err;
    if (ctx->argc < 2 || ctx->argc > 3) { // the second parameter was used before, it is ignored now
        fprintf(err, "Usage: wav [file.wav] - play the file ([Esc] or [Ctrl]+[C] to stop)\n");
        return 1;
    }
    const char* name = ctx->argv[1];
    if (f_open(&f, name, FA_READ) != FR_OK) {
        fprintf(err, "Unable to open file: '%s'\n", name);
        return 2;
    }
    int res = 3;
    if (!header(name)) goto e1;
    printf("%lu Hz, %d channel(s), %d bits, %lu s\n", w.freq, w.ch, w.bits, left / (w.freq * w.ch * (w.bits >> 3)));

    HeapStats_t stat;
    vPortGetHeapStats(&stat);
    buff_size = MAX_SIZE;
    // a half of RAM is for other applications
    while (buff_size > MIN_SIZE && buff_size * BUFFS > stat.xSizeOfLargestFreeBlockInBytes >> 1) buff_size >>= 1;
    if (stat.xSizeOfLargestFreeBlockInBytes > buff_size * BUFFS + 64) buffs = malloc(buff_size * BUFFS);
    if (!buffs) {
        fprintf(err, "Not enough RAM\n");
        goto e1;
    }
    if (!play()) {
        fprintf(err, "Unable to read file: '%s'\n", name);
    } else if (marked_to_exit) {
        printf("Interrupted\n");
    } else {
        res = 0;
    }
    free(buffs);
e1:
    f_close(&f);
    return res;
}
