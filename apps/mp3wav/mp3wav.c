#include "m-os-api.h"
#include "m-os-api-sdtfn.h"
#include "m-os-api-math.h"
#undef switch

// memory of the decoder should be filled with zeros
#define MPDEC_ALLOCATOR(x) calloc(1, x)
#define MPDEC_FREE(x) free(x)

#include "coder.h"

#define IN_SIZE  4096 // more than two frames (up to 1441 bytes each)
#define FRAME    (MAX_NGRAN * MAX_NCHAN * MAX_NSAMP) // 16-bit values
#define BUFFS    4 // of the player, a power of 2; about 0.1 s for 44.1 kHz
#define SILENCE  64

typedef struct wav {
    char riff[4];
    uint32_t file_size; // -8
    char wave_fmt[8];
    uint32_t h_size;
    uint16_t pcm;
    uint16_t ch;
    uint32_t freq;
    uint32_t bytes_per_second;
    uint16_t bytes_per_sample;
    uint16_t bits;
    char data[4];
    uint32_t data_size;
} wav_t;

static FIL fi, fo;
static uint8_t in[IN_SIZE + 8]; // zeros after the end of data, to do not read a header out of it
static int pos, len;
static bool eof;
static HMP3Decoder dec;
static MP3FrameInfo first; // samprate == 0 - is not found yet

static bool fill(void) {
    UINT rb;
    len -= pos;
    memmove(in, in + pos, len);
    pos = 0;
    if (f_read(&fi, in + len, IN_SIZE - len, &rb) != FR_OK) return false;
    len += rb;
    eof = len < IN_SIZE;
    memset(in + len, 0, 8);
    return true;
}

static bool header(int off, MP3FrameInfo* i) {
    return off < len && !MP3GetNextFrameInfo(dec, i, in + off) && i->size > 24 &&
        (!first.samprate || (first.samprate == i->samprate && first.nChans == i->nChans));
}

// find the next frame; 0 - no more frames, < 0 - error
static int next_frame(void) {
    MP3FrameInfo i, n;
    while (!marked_to_exit) {
        if (!eof && len - pos < IN_SIZE / 2 && !fill()) return -1;
        int off = MP3FindSyncWord(in + pos, len - pos);
        if (off < 0) {
            if (eof) break;
            pos = len - 1; // it may be a half of the sync word
            continue;
        }
        if (off) {
            pos += off;
            continue; // there may be not enough data
        }
        if (header(pos, &i) && pos + i.size <= len) {
            if (first.samprate) return i.size;
            // other data may look like a header, so the first one should be followed by the same
            first = i;
            if (pos + i.size == len || header(pos + i.size, &n)) return i.size;
            first.samprate = 0;
        }
        ++pos;
    }
    return 0;
}

// returns count of 16-bit values; 0 - the end, < 0 - error
static int decode(int16_t* out) {
    int size = next_frame();
    if (size <= 0) return size;
    uint8_t* p = in + pos;
    int left = len - pos;
    MP3Decode(dec, &p, &left, out, 0); // silence for a broken frame
    pos += size;
    return first.outputSamps;
}

static bool skip_tag(void) { // ID3v2
    if (!fill()) return false;
    if (len < 10 || strncmp((char*)in, "ID3", 3) != 0) return true;
    uint32_t size = 10 + ((in[6] & 0x7F) << 21 | (in[7] & 0x7F) << 14 | (in[8] & 0x7F) << 7 | (in[9] & 0x7F));
    pos = len = 0;
    return f_lseek(&fi, size) == FR_OK && fill();
}

static bool write(const void* p, UINT size) {
    UINT wb;
    return f_write(&fo, p, size, &wb) == FR_OK && wb == size;
}

static bool write_header(uint32_t data_size) {
    static wav_t w = { "RIFF", 0, "WAVEfmt ", 16, 1, 0, 0, 0, 0, 16, "data", 0 };
    w.file_size = data_size + sizeof(w) - 8;
    w.data_size = data_size;
    w.ch = first.nChans;
    w.freq = first.samprate;
    w.bytes_per_sample = w.ch << 1;
    w.bytes_per_second = w.freq * w.bytes_per_sample;
    return f_lseek(&fo, 0) == FR_OK && write(&w, sizeof(w));
}

static int convert(FIL* err, int16_t* pcm, int n) {
    uint32_t size = 0;
    bool ok = write_header(0);
    while (ok && n > 0 && !marked_to_exit) {
        ok = write(pcm, n << 1);
        if (ok) {
            size += n << 1;
            n = decode(pcm);
        }
    }
    if (!write_header(size)) ok = false; // correct header for the converted part in any case
    if (f_close(&fo) != FR_OK) ok = false;
    if (!ok) fprintf(err, "Unable to write the file\n");
    printf("%lu s\n", size / (first.samprate * first.nChans << 1));
    return ok ? n : -2;
}

static int16_t* buffs;
static volatile uint32_t rd, wr; // counters of played and decoded buffers
static volatile uint32_t missed;
static volatile bool playing, last;
static int16_t silence[SILENCE];

static char* pcm_next(size_t* size) { // is executed on core#1
    bool was = playing;
    if (was) ++rd;
    playing = rd != wr;
    if (playing) {
        *size = first.outputSamps;
        return (char*)(buffs + (rd & (BUFFS - 1)) * FRAME);
    }
    if (was && !last) ++missed;
    *size = SILENCE;
    return (char*)silence;
}

static int play(int n) {
    bool keys = !get_cmd_ctx()->detached; // the keyboard belongs to other application otherwise
    bool started = false;
    wr = 1; // the first one is decoded already
    while (!marked_to_exit && !(keys && getch_now() == CHAR_CODE_ESC)) {
        if (n > 0 && wr - rd < BUFFS) {
            n = decode(buffs + (wr & (BUFFS - 1)) * FRAME);
            __asm volatile ("" ::: "memory"); // samples should be stored before the counter
            if (n > 0) ++wr;
            continue;
        }
        if (n <= 0) last = true;
        if (!started) {
            started = true;
            pcm_set_buffer(NULL, 0, 0, NULL); // forget the buffer of the previous player
            pcm_setup(first.samprate);
            pcm_set_buffer(silence, first.nChans, SILENCE, pcm_next);
        }
        if (last && rd == wr) break;
        vTaskDelay(1);
    }
    if (started) {
        pcm_cleanup();
        pcm_set_buffer(NULL, 0, 0, NULL);
        vTaskDelay(2); // core#1 may be still in the callback
    }
    if (missed) printf("Decoder was late %lu times\n", missed);
    return n;
}

int main(void) {
    marked_to_exit = false;
    cmd_ctx_t* ctx = get_cmd_ctx();
    FIL* err = ctx->std_err;
    if (ctx->argc < 2 || ctx->argc > 3) {
        fprintf(err, "Usage: mp3wav [file.mp3] - play the file ([Esc] or [Ctrl]+[C] to stop)\n"
                     "       mp3wav [file.mp3] [file.wav] - convert it\n");
        return 1;
    }
    const char* source = ctx->argv[1];
    const char* target = ctx->argc == 3 ? ctx->argv[2] : NULL;
    if (f_open(&fi, source, FA_READ) != FR_OK) {
        fprintf(err, "Unable to open file: '%s'\n", source);
        return 2;
    }
    int res = 3;
    dec = MP3InitDecoder();
    buffs = malloc((target ? 1 : BUFFS) * FRAME * sizeof(int16_t));
    if (!dec || !buffs) {
        fprintf(err, "Not enough RAM\n");
        goto e1;
    }
    int n = skip_tag() ? decode(buffs) : -1;
    if (n > 0) {
        printf("%d Hz, %d channel(s), %d kbit/s\n", first.samprate, first.nChans, first.bitrate / 1000);
        if (target) {
            if (f_open(&fo, target, FA_READ) == FR_OK) {
                bool same = fo.obj.fs == fi.obj.fs && fo.obj.sclust == fi.obj.sclust;
                f_close(&fo);
                if (same) {
                    fprintf(err, "It is the same file: '%s'\n", target);
                    goto e1;
                }
            }
            if (f_open(&fo, target, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
                fprintf(err, "Unable to create file: '%s'\n", target);
                goto e1;
            }
            n = convert(err, buffs, n);
        } else {
            n = play(n);
        }
    } else if (!n && !marked_to_exit) {
        fprintf(err, "No MP3 frames in the file: '%s'\n", source);
        goto e1;
    }
    if (n < 0) {
        if (n == -1) fprintf(err, "Unable to read file: '%s'\n", source);
    } else if (!marked_to_exit) {
        res = 0;
    } else {
        printf("Interrupted\n");
    }
e1:
    free(buffs);
    MP3FreeDecoder(dec);
    f_close(&fi);
    return res;
}

#include "bitstream.c"
#include "buffers.c"
#include "dct32.c"
#include "dequant.c"
#include "dqchan.c"
#include "huffman.c"
#include "hufftabs.c"
#include "imdct.c"
#include "mp3dec.c"
#include "mp3tabs.c"
#include "polyphase.c"
#include "scalfact.c"
#include "stproc.c"
#include "subband.c"
#include "trigtabs.c"
