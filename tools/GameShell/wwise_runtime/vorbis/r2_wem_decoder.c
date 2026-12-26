/*
 * Wwise 0xFFFF (aoTuV 6.03) RIFF/WAVE Vorbis Decoder
 * Implements wem_decoder.h for both zero-copy memory slices and incremental streaming.
 */
#include "wem_decoder.h"
#include "r2_vorbis_codec.h"
#include "r2_aoTuV_603.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------
 * Per-decoder Vorbis/Ogg RAM accounting hooks
 * ------------------------------------------------------------------------- */
#define R2_OGG_ALLOC_MAGIC 0x52324F47u

typedef struct R2OggAllocHdr {
    size_t size;
    size_t magic;
} R2OggAllocHdr;

static _Thread_local size_t *g_r2_ogg_ram_acc = NULL;

size_t *r2_ogg_ram_push(size_t *acc) {
    size_t *prev = g_r2_ogg_ram_acc;
    g_r2_ogg_ram_acc = acc;
    return prev;
}

void r2_ogg_ram_pop(size_t *prev) {
    g_r2_ogg_ram_acc = prev;
}

void *r2_ogg_malloc(size_t size) {
    size_t req = (size == 0) ? 1 : size;
    if (req > SIZE_MAX - sizeof(R2OggAllocHdr)) {
        return NULL;
    }
    R2OggAllocHdr *hdr = (R2OggAllocHdr *)malloc(sizeof(R2OggAllocHdr) + req);
    if (!hdr) {
        return NULL;
    }
    hdr->size = req;
    hdr->magic = R2_OGG_ALLOC_MAGIC;
    if (g_r2_ogg_ram_acc) {
        *g_r2_ogg_ram_acc += req;
    }
    return (void *)(hdr + 1);
}

void *r2_ogg_calloc(size_t nmemb, size_t size) {
    if (nmemb != 0 && size > SIZE_MAX / nmemb) {
        return NULL;
    }
    size_t total = nmemb * size;
    void *ptr = r2_ogg_malloc(total);
    if (ptr && total > 0) {
        memset(ptr, 0, total);
    }
    return ptr;
}

void *r2_ogg_realloc(void *ptr, size_t size) {
    if (!ptr) {
        return r2_ogg_malloc(size);
    }
    if (size == 0) {
        r2_ogg_free(ptr);
        return NULL;
    }
    if (size > SIZE_MAX - sizeof(R2OggAllocHdr)) {
        return NULL;
    }
    R2OggAllocHdr *hdr = ((R2OggAllocHdr *)ptr) - 1;
    size_t old_size = hdr->size;
    R2OggAllocHdr *nhdr = (R2OggAllocHdr *)realloc(hdr, sizeof(R2OggAllocHdr) + size);
    if (!nhdr) {
        return NULL;
    }
    nhdr->size = size;
    nhdr->magic = R2_OGG_ALLOC_MAGIC;
    if (g_r2_ogg_ram_acc) {
        *g_r2_ogg_ram_acc = (*g_r2_ogg_ram_acc - old_size) + size;
    }
    return (void *)(nhdr + 1);
}

void r2_ogg_free(void *ptr) {
    if (!ptr) {
        return;
    }
    R2OggAllocHdr *hdr = ((R2OggAllocHdr *)ptr) - 1;
    if (hdr->magic == R2_OGG_ALLOC_MAGIC && g_r2_ogg_ram_acc) {
        *g_r2_ogg_ram_acc -= hdr->size;
    }
    free(hdr);
}

/* -------------------------------------------------------------------------
 * Little-endian & bit helpers
 * ------------------------------------------------------------------------- */
static uint16_t u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static int tag_eq(const uint8_t *p, const char *tag4) {
    return p[0] == (uint8_t)tag4[0] &&
           p[1] == (uint8_t)tag4[1] &&
           p[2] == (uint8_t)tag4[2] &&
           p[3] == (uint8_t)tag4[3];
}

static uint32_t r2_ilog(uint32_t v) {
    uint32_t ret = 0;
    while (v) {
        ret++;
        v >>= 1;
    }
    return ret;
}

static uint32_t r2_quantvals(uint32_t entries, uint32_t dimensions) {
    if (dimensions == 0) {
        return 0;
    }
    uint32_t bits = r2_ilog(entries);
    uint32_t vals = (bits > 0) ? (entries >> ((bits - 1u) * (dimensions - 1u) / dimensions)) : 0;
    for (;;) {
        uint64_t acc = 1;
        uint64_t acc1 = 1;
        for (uint32_t i = 0; i < dimensions; i++) {
            acc *= vals;
            acc1 *= (uint64_t)(vals + 1u);
        }
        if (acc <= entries && acc1 > entries) {
            return vals;
        }
        if (acc > entries) {
            vals--;
        } else {
            vals++;
        }
    }
}

/* -------------------------------------------------------------------------
 * LSB-first BitReader / BitWriter
 * ------------------------------------------------------------------------- */
typedef struct R2BitReader {
    const uint8_t *data;
    size_t         size;
    size_t         byte_pos;
    uint32_t       bit_pos;
    size_t         bits_read;
    int            err;
} R2BitReader;

static void br_init(R2BitReader *br, const uint8_t *data, size_t size) {
    br->data = data;
    br->size = size;
    br->byte_pos = 0;
    br->bit_pos = 0;
    br->bits_read = 0;
    br->err = 0;
}

static uint32_t br_read(R2BitReader *br, uint32_t nbits) {
    uint32_t val = 0;
    for (uint32_t i = 0; i < nbits; i++) {
        if (br->byte_pos >= br->size) {
            br->err = 1;
            return 0;
        }
        uint32_t bit = (uint32_t)((br->data[br->byte_pos] >> br->bit_pos) & 1u);
        val |= (bit << i);
        br->bit_pos++;
        br->bits_read++;
        if (br->bit_pos == 8u) {
            br->bit_pos = 0;
            br->byte_pos++;
        }
    }
    return val;
}

typedef struct R2BitWriter {
    uint8_t *buf;
    size_t   cap;
    size_t   len;
    uint8_t  cur_byte;
    uint32_t bits_used;
    int      err;
} R2BitWriter;

static int bw_init(R2BitWriter *bw, size_t init_cap) {
    bw->buf = (uint8_t *)malloc(init_cap);
    if (!bw->buf) {
        bw->cap = 0;
        bw->len = 0;
        bw->err = 1;
        return -1;
    }
    bw->cap = init_cap;
    bw->len = 0;
    bw->cur_byte = 0;
    bw->bits_used = 0;
    bw->err = 0;
    return 0;
}

static void bw_free(R2BitWriter *bw) {
    free(bw->buf);
    bw->buf = NULL;
    bw->cap = 0;
    bw->len = 0;
}

static int bw_push_byte(R2BitWriter *bw, uint8_t b) {
    if (bw->len >= bw->cap) {
        size_t ncap = bw->cap ? bw->cap * 2u : 4096u;
        uint8_t *nb = (uint8_t *)realloc(bw->buf, ncap);
        if (!nb) {
            bw->err = 1;
            return -1;
        }
        bw->buf = nb;
        bw->cap = ncap;
    }
    bw->buf[bw->len++] = b;
    return 0;
}

static void bw_write(R2BitWriter *bw, uint32_t val, uint32_t nbits) {
    if (bw->err) {
        return;
    }
    for (uint32_t i = 0; i < nbits; i++) {
        if ((val >> i) & 1u) {
            bw->cur_byte |= (uint8_t)(1u << bw->bits_used);
        }
        bw->bits_used++;
        if (bw->bits_used == 8u) {
            if (bw_push_byte(bw, bw->cur_byte) != 0) {
                return;
            }
            bw->cur_byte = 0;
            bw->bits_used = 0;
        }
    }
}

static void bw_write_bytes(R2BitWriter *bw, const uint8_t *src, size_t n) {
    for (size_t i = 0; i < n && !bw->err; i++) {
        bw_write(bw, src[i], 8u);
    }
}

static int bw_flush(R2BitWriter *bw) {
    if (bw->err) {
        return -1;
    }
    if (bw->bits_used > 0) {
        if (bw_push_byte(bw, bw->cur_byte) != 0) {
            return -1;
        }
        bw->cur_byte = 0;
        bw->bits_used = 0;
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * Decoder struct & buffered I/O
 * ------------------------------------------------------------------------- */
#define R2_STREAM_BUF_SIZE 8192u
#define R2_MAX_MODES       64u

typedef struct R2WemSeekEntry {
    uint32_t pcm;
    uint32_t byte_off;
} R2WemSeekEntry;

struct R2WemDecoder {
    /* Source mode */
    int            is_stream;
    const uint8_t *mem_data;
    size_t         mem_size;
    size_t         mem_pos;

    R2WemReadFn    read_fn;
    R2WemSeekFn    seek_fn;
    void          *stream_ctx;
    uint8_t       *stream_buf;       /* R2_STREAM_BUF_SIZE bytes (stream mode only) */
    uint64_t       stream_buf_base;
    size_t         stream_buf_len;
    uint64_t       stream_pos;

    /* WEM metadata */
    R2WemInfo      info;
    uint64_t       data_start;       /* file offset of data chunk body */
    uint64_t       data_size;
    uint32_t       seek_table_size;
    uint32_t       vorbis_data_off;  /* offset from data_start to first audio packet */
    uint16_t       max_packet_size;
    uint16_t       last_granule_extra;
    uint8_t        blocksize_0_exp;
    uint8_t        blocksize_1_exp;

    /* Seek table */
    R2WemSeekEntry *seek_table;
    uint32_t        seek_count;

    /* Mode info for mod_packets translation */
    int            mod_packets;
    uint32_t       mode_cnt;
    uint32_t       mode_bits;
    uint8_t        mode_blockflag[R2_MAX_MODES];

    /* 1-packet lookahead buffers */
    uint8_t       *cur_pkt;
    uint8_t       *next_pkt;
    uint8_t       *trans_pkt;
    size_t         pkt_cap;          /* capacity per buffer (cur/next/trans) */
    uint16_t       cur_size;
    uint16_t       next_size;
    int            has_cur_pkt;
    int            has_next_pkt;
    uint64_t       next_read_off;    /* offset relative to data_start of packet after next_pkt */
    uint8_t        prev_blockflag;
    int64_t        packet_no;

    /* Playback state */
    uint64_t       current_sample;
    uint64_t       skip_frames;
    int            eof;

    /* Vorbis state */
    vorbis_info      vi;
    vorbis_comment   vc;
    vorbis_dsp_state vd;
    vorbis_block     vb;
    int              vi_inited;
    int              vc_inited;
    int              vd_inited;
    int              vb_inited;

    /* Exact RAM owned by Vorbis/Ogg for this decoder */
    size_t         vorbis_ram_bytes;
};

static int io_seek(R2WemDecoder *dec, uint64_t offset) {
    if (!dec->is_stream) {
        if (offset > dec->mem_size) {
            return -1;
        }
        dec->mem_pos = (size_t)offset;
        return 0;
    }
    if (offset >= dec->stream_buf_base &&
        offset <= dec->stream_buf_base + (uint64_t)dec->stream_buf_len) {
        dec->stream_pos = offset;
        return 0;
    }
    if (dec->seek_fn(dec->stream_ctx, (int64_t)offset, SEEK_SET) != 0) {
        return -1;
    }
    dec->stream_buf_base = offset;
    dec->stream_buf_len = 0;
    dec->stream_pos = offset;
    return 0;
}

static uint64_t io_tell(const R2WemDecoder *dec) {
    return dec->is_stream ? dec->stream_pos : (uint64_t)dec->mem_pos;
}

static size_t io_read(R2WemDecoder *dec, void *dst, size_t n) {
    if (n == 0) {
        return 0;
    }
    if (!dec->is_stream) {
        size_t avail = (dec->mem_pos < dec->mem_size) ? (dec->mem_size - dec->mem_pos) : 0;
        size_t take = (n < avail) ? n : avail;
        if (take > 0) {
            memcpy(dst, dec->mem_data + dec->mem_pos, take);
            dec->mem_pos += take;
        }
        return take;
    }

    uint8_t *out = (uint8_t *)dst;
    size_t total = 0;

    while (total < n) {
        if (dec->stream_pos >= dec->stream_buf_base &&
            dec->stream_pos < dec->stream_buf_base + (uint64_t)dec->stream_buf_len) {
            size_t buf_off = (size_t)(dec->stream_pos - dec->stream_buf_base);
            size_t avail = dec->stream_buf_len - buf_off;
            size_t need = n - total;
            size_t take = (need < avail) ? need : avail;
            memcpy(out + total, dec->stream_buf + buf_off, take);
            total += take;
            dec->stream_pos += take;
            continue;
        }

        /* Refill buffer from stream_pos */
        size_t need = n - total;
        if (need >= R2_STREAM_BUF_SIZE) {
            /* Direct large read */
            size_t got = dec->read_fn(dec->stream_ctx, out + total, need);
            total += got;
            dec->stream_pos += got;
            dec->stream_buf_base = dec->stream_pos;
            dec->stream_buf_len = 0;
            if (got == 0) {
                break;
            }
        } else {
            size_t got = dec->read_fn(dec->stream_ctx, dec->stream_buf, R2_STREAM_BUF_SIZE);
            dec->stream_buf_base = dec->stream_pos;
            dec->stream_buf_len = got;
            if (got == 0) {
                break;
            }
        }
    }
    return total;
}

static int io_read_exact(R2WemDecoder *dec, void *dst, size_t n) {
    return io_read(dec, dst, n) == n ? 0 : -1;
}

/* -------------------------------------------------------------------------
 * aoTuV 6.03 codebook & WEM setup header reconstruction
 * ------------------------------------------------------------------------- */
static int rebuild_codebook(uint32_t cb_id, R2BitWriter *bw) {
    const uint8_t *bin = r2_aotuv_603_bin;
    size_t bin_size = sizeof(r2_aotuv_603_bin);
    if (bin_size < 8u) {
        return -1;
    }
    uint32_t off_off = u32_le(bin + bin_size - 4u);
    if (off_off >= bin_size - 4u || (bin_size - off_off) % 4u != 0) {
        return -1;
    }
    uint32_t cb_count = (uint32_t)((bin_size - off_off) / 4u);
    if (cb_count < 2u || cb_id >= cb_count - 1u) {
        return -1;
    }
    uint32_t cb_start = u32_le(bin + off_off + cb_id * 4u);
    uint32_t cb_end   = u32_le(bin + off_off + (cb_id + 1u) * 4u);
    if (cb_end < cb_start || cb_end > off_off) {
        return -1;
    }
    uint32_t cb_size = cb_end - cb_start;

    R2BitReader br;
    br_init(&br, bin + cb_start, cb_size);

    uint32_t dimensions = br_read(&br, 4u);
    uint32_t entries    = br_read(&br, 14u);
    if (br.err) {
        return -1;
    }

    bw_write(bw, 0x564342u, 24u);
    bw_write(bw, dimensions, 16u);
    bw_write(bw, entries, 24u);

    uint32_t ordered = br_read(&br, 1u);
    bw_write(bw, ordered, 1u);
    if (ordered) {
        uint32_t initial_len = br_read(&br, 5u);
        bw_write(bw, initial_len, 5u);
        uint32_t cur = 0;
        while (cur < entries && !br.err) {
            uint32_t bits = r2_ilog(entries - cur);
            uint32_t num  = br_read(&br, bits);
            bw_write(bw, num, bits);
            cur += num;
        }
        if (cur > entries || br.err) {
            return -1;
        }
    } else {
        uint32_t cw_len_len = br_read(&br, 3u);
        uint32_t sparse     = br_read(&br, 1u);
        if (br.err || cw_len_len == 0u || cw_len_len > 5u) {
            return -1;
        }
        bw_write(bw, sparse, 1u);
        for (uint32_t i = 0; i < entries && !br.err; i++) {
            uint32_t present = 1u;
            if (sparse) {
                present = br_read(&br, 1u);
                bw_write(bw, present, 1u);
            }
            if (present) {
                uint32_t cw_len = br_read(&br, cw_len_len);
                bw_write(bw, cw_len, 5u);
            }
        }
    }

    uint32_t lookup_type = br_read(&br, 1u);
    bw_write(bw, lookup_type, 4u);
    if (lookup_type == 1u) {
        uint32_t min_v    = br_read(&br, 32u);
        uint32_t max_v    = br_read(&br, 32u);
        uint32_t val_len  = br_read(&br, 4u);
        uint32_t seq_flag = br_read(&br, 1u);
        bw_write(bw, min_v, 32u);
        bw_write(bw, max_v, 32u);
        bw_write(bw, val_len, 4u);
        bw_write(bw, seq_flag, 1u);

        uint32_t qvals = r2_quantvals(entries, dimensions);
        for (uint32_t i = 0; i < qvals && !br.err; i++) {
            uint32_t v = br_read(&br, val_len + 1u);
            bw_write(bw, v, val_len + 1u);
        }
    }

    if (br.err || bw->err) {
        return -1;
    }
    if ((br.bits_read / 8u) + 1u != cb_size) {
        return -1;
    }
    return 0;
}

static int build_and_feed_vorbis_headers(R2WemDecoder *dec, uint32_t avg_bytes_per_sec) {
    /* Packet 0: Identification Header (30 bytes) */
    uint8_t id_pkt[30];
    {
        R2BitWriter bw;
        if (bw_init(&bw, 64u) != 0) return -1;
        bw_write(&bw, 0x01u, 8u);
        bw_write_bytes(&bw, (const uint8_t *)"vorbis", 6u);
        bw_write(&bw, 0u, 32u); /* vorbis_version */
        bw_write(&bw, dec->info.channels, 8u);
        bw_write(&bw, dec->info.sample_rate, 32u);
        bw_write(&bw, 0u, 32u); /* bitrate_maximum */
        bw_write(&bw, avg_bytes_per_sec * 8u, 32u);
        bw_write(&bw, 0u, 32u); /* bitrate_minimum */
        bw_write(&bw, dec->blocksize_0_exp, 4u);
        bw_write(&bw, dec->blocksize_1_exp, 4u);
        bw_write(&bw, 1u, 1u);  /* framing */
        if (bw_flush(&bw) != 0 || bw.len != 30u) {
            bw_free(&bw);
            return -1;
        }
        memcpy(id_pkt, bw.buf, 30u);
        bw_free(&bw);

        ogg_packet op;
        memset(&op, 0, sizeof(op));
        op.packet = id_pkt;
        op.bytes = 30;
        op.b_o_s = 1;
        op.packetno = 0;
        if (vorbis_synthesis_headerin(&dec->vi, &dec->vc, &op) != 0) {
            return -1;
        }
    }

    /* Packet 1: Comment Header */
    {
        uint8_t cmt_pkt[24];
        R2BitWriter bw;
        if (bw_init(&bw, 32u) != 0) return -1;
        bw_write(&bw, 0x03u, 8u);
        bw_write_bytes(&bw, (const uint8_t *)"vorbis", 6u);
        bw_write(&bw, 5u, 32u);
        bw_write_bytes(&bw, (const uint8_t *)"r2wem", 5u);
        bw_write(&bw, 0u, 32u); /* user_comment_list_length */
        bw_write(&bw, 1u, 1u);  /* framing */
        if (bw_flush(&bw) != 0 || bw.len > sizeof(cmt_pkt)) {
            bw_free(&bw);
            return -1;
        }
        size_t cmt_len = bw.len;
        memcpy(cmt_pkt, bw.buf, cmt_len);
        bw_free(&bw);

        ogg_packet op;
        memset(&op, 0, sizeof(op));
        op.packet = cmt_pkt;
        op.bytes = (long)cmt_len;
        op.b_o_s = 0;
        op.packetno = 1;
        if (vorbis_synthesis_headerin(&dec->vi, &dec->vc, &op) != 0) {
            return -1;
        }
    }

    /* Packet 2: Setup Header */
    {
        if (io_seek(dec, dec->data_start + dec->seek_table_size) != 0) {
            return -1;
        }
        uint8_t len_hdr[2];
        if (io_read_exact(dec, len_hdr, 2u) != 0) {
            return -1;
        }
        uint16_t setup_len = u16_le(len_hdr);
        if (setup_len == 0u ||
            (uint64_t)dec->seek_table_size + 2u + setup_len != dec->vorbis_data_off ||
            dec->vorbis_data_off > dec->data_size) {
            return -1;
        }
        uint8_t *setup_raw = (uint8_t *)malloc(setup_len);
        if (!setup_raw) {
            return -1;
        }
        if (io_read_exact(dec, setup_raw, setup_len) != 0) {
            free(setup_raw);
            return -1;
        }

        R2BitReader ss;
        br_init(&ss, setup_raw, setup_len);

        R2BitWriter os;
        if (bw_init(&os, 8192u) != 0) {
            free(setup_raw);
            return -1;
        }

        bw_write(&os, 0x05u, 8u);
        bw_write_bytes(&os, (const uint8_t *)"vorbis", 6u);

        /* Codebooks */
        uint32_t cb_cnt_m1 = br_read(&ss, 8u);
        uint32_t cb_cnt    = cb_cnt_m1 + 1u;
        bw_write(&os, cb_cnt_m1, 8u);
        for (uint32_t i = 0; i < cb_cnt; i++) {
            uint32_t cb_id = br_read(&ss, 10u);
            if (ss.err || rebuild_codebook(cb_id, &os) != 0) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }
        }

        /* Time domain transforms */
        bw_write(&os, 0u, 6u);
        bw_write(&os, 0u, 16u);

        /* Floors */
        uint32_t floor_cnt_m1 = br_read(&ss, 6u);
        uint32_t floor_cnt    = floor_cnt_m1 + 1u;
        bw_write(&os, floor_cnt_m1, 6u);

        for (uint32_t i = 0; i < floor_cnt; i++) {
            bw_write(&os, 1u, 16u); /* floor_type = 1 */
            uint32_t partitions = br_read(&ss, 5u);
            bw_write(&os, partitions, 5u);

            uint32_t part_class[32];
            uint32_t max_class = 0;
            for (uint32_t j = 0; j < partitions; j++) {
                uint32_t pc = br_read(&ss, 4u);
                bw_write(&os, pc, 4u);
                part_class[j] = pc;
                if (pc > max_class) max_class = pc;
            }

            uint32_t class_dim[16];
            for (uint32_t j = 0; j <= max_class; j++) {
                uint32_t dim_m1     = br_read(&ss, 3u);
                uint32_t subclasses = br_read(&ss, 2u);
                bw_write(&os, dim_m1, 3u);
                bw_write(&os, subclasses, 2u);
                class_dim[j] = dim_m1 + 1u;

                if (subclasses != 0u) {
                    uint32_t masterbook = br_read(&ss, 8u);
                    bw_write(&os, masterbook, 8u);
                    if (masterbook >= cb_cnt) {
                        bw_free(&os);
                        free(setup_raw);
                        return -1;
                    }
                }

                uint32_t nsub = 1u << subclasses;
                for (uint32_t k = 0; k < nsub; k++) {
                    uint32_t sb_p1 = br_read(&ss, 8u);
                    bw_write(&os, sb_p1, 8u);
                    if (sb_p1 > 0u && (sb_p1 - 1u) >= cb_cnt) {
                        bw_free(&os);
                        free(setup_raw);
                        return -1;
                    }
                }
            }

            uint32_t mult_m1   = br_read(&ss, 2u);
            uint32_t rangebits = br_read(&ss, 4u);
            bw_write(&os, mult_m1, 2u);
            bw_write(&os, rangebits, 4u);

            for (uint32_t j = 0; j < partitions; j++) {
                uint32_t dims = class_dim[part_class[j]];
                for (uint32_t k = 0; k < dims; k++) {
                    uint32_t x = br_read(&ss, rangebits);
                    bw_write(&os, x, rangebits);
                }
            }
            if (ss.err || os.err) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }
        }

        /* Residues */
        uint32_t res_cnt_m1 = br_read(&ss, 6u);
        uint32_t res_cnt    = res_cnt_m1 + 1u;
        bw_write(&os, res_cnt_m1, 6u);

        for (uint32_t i = 0; i < res_cnt; i++) {
            uint32_t rtype = br_read(&ss, 2u);
            bw_write(&os, rtype, 16u);
            if (rtype > 2u) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }
            uint32_t rbegin   = br_read(&ss, 24u);
            uint32_t rend     = br_read(&ss, 24u);
            uint32_t psize_m1 = br_read(&ss, 24u);
            uint32_t cls_m1   = br_read(&ss, 6u);
            uint32_t clsbook  = br_read(&ss, 8u);
            bw_write(&os, rbegin, 24u);
            bw_write(&os, rend, 24u);
            bw_write(&os, psize_m1, 24u);
            bw_write(&os, cls_m1, 6u);
            bw_write(&os, clsbook, 8u);

            if (clsbook >= cb_cnt) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }

            uint32_t cls_cnt = cls_m1 + 1u;
            uint32_t cascade[64];
            for (uint32_t j = 0; j < cls_cnt; j++) {
                uint32_t low = br_read(&ss, 3u);
                uint32_t bf  = br_read(&ss, 1u);
                uint32_t high = 0;
                bw_write(&os, low, 3u);
                bw_write(&os, bf, 1u);
                if (bf) {
                    high = br_read(&ss, 5u);
                    bw_write(&os, high, 5u);
                }
                cascade[j] = (high << 3u) | low;
            }

            for (uint32_t j = 0; j < cls_cnt; j++) {
                for (uint32_t k = 0; k < 8u; k++) {
                    if (cascade[j] & (1u << k)) {
                        uint32_t rbook = br_read(&ss, 8u);
                        bw_write(&os, rbook, 8u);
                        if (rbook >= cb_cnt) {
                            bw_free(&os);
                            free(setup_raw);
                            return -1;
                        }
                    }
                }
            }
            if (ss.err || os.err) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }
        }

        /* Mappings */
        uint32_t map_cnt_m1 = br_read(&ss, 6u);
        uint32_t map_cnt    = map_cnt_m1 + 1u;
        uint32_t ch_bits    = r2_ilog((uint32_t)(dec->info.channels - 1u));
        bw_write(&os, map_cnt_m1, 6u);

        for (uint32_t i = 0; i < map_cnt; i++) {
            bw_write(&os, 0u, 16u); /* mapping_type = 0 */

            uint32_t submaps_flag = br_read(&ss, 1u);
            bw_write(&os, submaps_flag, 1u);
            uint32_t submaps = 1u;
            if (submaps_flag) {
                uint32_t sm_m1 = br_read(&ss, 4u);
                bw_write(&os, sm_m1, 4u);
                submaps = sm_m1 + 1u;
            }

            uint32_t sp_flag = br_read(&ss, 1u);
            bw_write(&os, sp_flag, 1u);
            if (sp_flag) {
                uint32_t csteps_m1 = br_read(&ss, 8u);
                uint32_t csteps    = csteps_m1 + 1u;
                bw_write(&os, csteps_m1, 8u);
                for (uint32_t j = 0; j < csteps; j++) {
                    uint32_t mag = br_read(&ss, ch_bits);
                    uint32_t ang = br_read(&ss, ch_bits);
                    bw_write(&os, mag, ch_bits);
                    bw_write(&os, ang, ch_bits);
                    if (mag == ang || mag >= dec->info.channels || ang >= dec->info.channels) {
                        bw_free(&os);
                        free(setup_raw);
                        return -1;
                    }
                }
            }

            uint32_t reserved = br_read(&ss, 2u);
            bw_write(&os, reserved, 2u);
            if (reserved != 0u) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }

            if (submaps > 1u) {
                for (uint32_t j = 0; j < dec->info.channels; j++) {
                    uint32_t mux = br_read(&ss, 4u);
                    bw_write(&os, mux, 4u);
                    if (mux >= submaps) {
                        bw_free(&os);
                        free(setup_raw);
                        return -1;
                    }
                }
            }

            for (uint32_t j = 0; j < submaps; j++) {
                uint32_t t_sub = br_read(&ss, 8u);
                uint32_t f_sub = br_read(&ss, 8u);
                uint32_t r_sub = br_read(&ss, 8u);
                bw_write(&os, t_sub, 8u);
                bw_write(&os, f_sub, 8u);
                bw_write(&os, r_sub, 8u);
                if (f_sub >= floor_cnt || r_sub >= res_cnt) {
                    bw_free(&os);
                    free(setup_raw);
                    return -1;
                }
            }
            if (ss.err || os.err) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }
        }

        /* Modes */
        uint32_t mode_cnt_m1 = br_read(&ss, 6u);
        uint32_t mode_cnt    = mode_cnt_m1 + 1u;
        if (mode_cnt > R2_MAX_MODES) {
            bw_free(&os);
            free(setup_raw);
            return -1;
        }
        bw_write(&os, mode_cnt_m1, 6u);
        dec->mode_cnt    = mode_cnt;
        dec->mode_bits   = r2_ilog(mode_cnt_m1);
        dec->mod_packets = (mode_cnt > 1u) ? 1 : 0;

        for (uint32_t i = 0; i < mode_cnt; i++) {
            uint32_t bf  = br_read(&ss, 1u);
            uint32_t map = br_read(&ss, 8u);
            dec->mode_blockflag[i] = (uint8_t)(bf ? 1u : 0u);
            bw_write(&os, bf, 1u);
            bw_write(&os, 0u, 16u); /* windowtype */
            bw_write(&os, 0u, 16u); /* transformtype */
            bw_write(&os, map, 8u);
            if (map >= map_cnt) {
                bw_free(&os);
                free(setup_raw);
                return -1;
            }
        }

        bw_write(&os, 1u, 1u); /* framing */
        if (ss.err || bw_flush(&os) != 0 || ((ss.bits_read + 7u) / 8u) != setup_len) {
            bw_free(&os);
            free(setup_raw);
            return -1;
        }

        ogg_packet op;
        memset(&op, 0, sizeof(op));
        op.packet = os.buf;
        op.bytes = (long)os.len;
        op.b_o_s = 0;
        op.packetno = 2;
        int rc = vorbis_synthesis_headerin(&dec->vi, &dec->vc, &op);
        bw_free(&os);
        free(setup_raw);
        if (rc != 0) {
            return -1;
        }
    }

    return 0;
}

/* -------------------------------------------------------------------------
 * mod_packets lookahead & translation
 * ------------------------------------------------------------------------- */
static int ensure_pkt_cap(R2WemDecoder *dec, size_t needed) {
    if (needed <= dec->pkt_cap) {
        return 0;
    }
    size_t ncap = (needed + 255u) & ~(size_t)255u;
    uint8_t *p1 = (uint8_t *)realloc(dec->cur_pkt, ncap);
    if (!p1) return -1;
    dec->cur_pkt = p1;

    uint8_t *p2 = (uint8_t *)realloc(dec->next_pkt, ncap);
    if (!p2) return -1;
    dec->next_pkt = p2;

    uint8_t *p3 = (uint8_t *)realloc(dec->trans_pkt, ncap + 4u);
    if (!p3) return -1;
    dec->trans_pkt = p3;

    dec->pkt_cap = ncap;
    return 0;
}

static uint32_t pkt_mode_num(const R2WemDecoder *dec, const uint8_t *payload, uint16_t size) {
    if (dec->mode_bits == 0u || size == 0u) {
        return 0u;
    }
    return (uint32_t)payload[0] & ((1u << dec->mode_bits) - 1u);
}

static int read_raw_packet_at_cursor(R2WemDecoder *dec, uint8_t **dst_buf_ptr, uint16_t *out_size) {
    if (dec->next_read_off + 2u > dec->data_size) {
        return 1; /* EOF */
    }
    uint8_t hdr[2];
    if (io_read_exact(dec, hdr, 2u) != 0) {
        return -1;
    }
    uint16_t sz = u16_le(hdr);
    if (dec->next_read_off + 2u + (uint64_t)sz > dec->data_size) {
        return -1;
    }
    if (sz > 0u) {
        if (ensure_pkt_cap(dec, sz) != 0) {
            return -1;
        }
        /* Re-resolve pointer after potential realloc */
        uint8_t *buf = *dst_buf_ptr;
        if (io_read_exact(dec, buf, sz) != 0) {
            return -1;
        }
    }
    dec->next_read_off += 2u + (uint64_t)sz;
    *out_size = sz;
    return 0;
}

static int prime_packet_cursor(R2WemDecoder *dec, uint64_t rel_off) {
    if (io_seek(dec, dec->data_start + rel_off) != 0) {
        return -1;
    }
    dec->next_read_off = rel_off;
    dec->has_cur_pkt = 0;
    dec->has_next_pkt = 0;

    int rc = read_raw_packet_at_cursor(dec, &dec->cur_pkt, &dec->cur_size);
    if (rc < 0) return -1;
    if (rc > 0) return 0; /* no packets */
    dec->has_cur_pkt = 1;

    /* Note: ensure_pkt_cap in second call may realloc cur_pkt too, so pass &dec->next_pkt */
    rc = read_raw_packet_at_cursor(dec, &dec->next_pkt, &dec->next_size);
    if (rc < 0) return -1;
    if (rc == 0) {
        dec->has_next_pkt = 1;
    }
    return 0;
}

static int advance_packet_cursor(R2WemDecoder *dec) {
    if (!dec->has_next_pkt) {
        dec->has_cur_pkt = 0;
        dec->cur_size = 0;
        return 0;
    }
    /* Swap cur_pkt and next_pkt pointers */
    uint8_t *tmp = dec->cur_pkt;
    dec->cur_pkt = dec->next_pkt;
    dec->next_pkt = tmp;
    dec->cur_size = dec->next_size;
    dec->has_cur_pkt = 1;
    dec->has_next_pkt = 0;
    dec->next_size = 0;

    int rc = read_raw_packet_at_cursor(dec, &dec->next_pkt, &dec->next_size);
    if (rc < 0) return -1;
    if (rc == 0) {
        dec->has_next_pkt = 1;
    }
    return 0;
}

static int feed_current_packet(R2WemDecoder *dec) {
    if (!dec->has_cur_pkt || dec->cur_size == 0u) {
        return -1;
    }

    ogg_packet op;
    memset(&op, 0, sizeof(op));

    if (!dec->mod_packets) {
        /* Single-mode WEMs (mode_cnt == 1) already store standard Vorbis packets */
        dec->prev_blockflag = 0;
        op.packet = dec->cur_pkt;
        op.bytes = (long)dec->cur_size;
    } else {
        uint32_t mode_num = pkt_mode_num(dec, dec->cur_pkt, dec->cur_size);
        if (mode_num >= dec->mode_cnt) {
            return -1;
        }
        uint8_t cur_bf = dec->mode_blockflag[mode_num];
        uint8_t next_bf = 0;
        if (dec->has_next_pkt && dec->next_size > 0u) {
            uint32_t nm = pkt_mode_num(dec, dec->next_pkt, dec->next_size);
            if (nm < dec->mode_cnt) {
                next_bf = dec->mode_blockflag[nm];
            }
        }

        /* Translate mod_packets -> standard Vorbis audio packet */
        uint32_t extra_bits = 1u + (cur_bf ? 2u : 0u);
        uint32_t header_bits = 1u + dec->mode_bits + (cur_bf ? 2u : 0u);
        uint32_t hdr_val = (mode_num << 1u);
        if (cur_bf) {
            hdr_val |= ((uint32_t)(dec->prev_blockflag & 1u) << (1u + dec->mode_bits));
            hdr_val |= ((uint32_t)(next_bf & 1u) << (2u + dec->mode_bits));
        }

        size_t out_bytes = ((size_t)dec->cur_size * 8u + extra_bits + 7u) / 8u;
        if (ensure_pkt_cap(dec, out_bytes) != 0) {
            return -1;
        }

        uint8_t *out = dec->trans_pkt;
        const uint8_t *in = dec->cur_pkt;
        size_t in_bytes = dec->cur_size;

        uint32_t rem0 = (uint32_t)in[0] >> dec->mode_bits;
        uint32_t acc = hdr_val | (rem0 << header_bits);
        uint32_t acc_bits = (8u - dec->mode_bits) + header_bits;

        size_t oi = 0;
        while (acc_bits >= 8u) {
            out[oi++] = (uint8_t)(acc & 0xFFu);
            acc >>= 8u;
            acc_bits -= 8u;
        }
        for (size_t ii = 1; ii < in_bytes; ii++) {
            uint32_t combined = acc | ((uint32_t)in[ii] << acc_bits);
            out[oi++] = (uint8_t)(combined & 0xFFu);
            acc = combined >> 8u;
        }
        if (acc_bits > 0u) {
            out[oi++] = (uint8_t)(acc & 0xFFu);
        }

        dec->prev_blockflag = cur_bf;
        op.packet = out;
        op.bytes = (long)oi;
    }

    op.b_o_s = 0;
    op.e_o_s = dec->has_next_pkt ? 0 : 1;
    op.granulepos = -1;
    op.packetno = dec->packet_no++;

    if (vorbis_synthesis(&dec->vb, &op) != 0) {
        return -1;
    }
    if (vorbis_synthesis_blockin(&dec->vd, &dec->vb) != 0) {
        return -1;
    }

    if (advance_packet_cursor(dec) != 0) {
        return -1;
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * Shared Open Initialization
 * ------------------------------------------------------------------------- */
static R2WemDecoder *wem_open_common(R2WemDecoder *dec, R2WemInfo *out_info) {
    size_t *prev_acc = r2_ogg_ram_push(&dec->vorbis_ram_bytes);

    uint8_t riff_hdr[12];
    if (io_read_exact(dec, riff_hdr, 12u) != 0) {
        goto fail;
    }
    if (!tag_eq(riff_hdr, "RIFF") || !tag_eq(riff_hdr + 8, "WAVE")) {
        goto fail;
    }
    uint64_t riff_end = 8u + (uint64_t)u32_le(riff_hdr + 4);
    if (!dec->is_stream && riff_end > dec->mem_size) {
        riff_end = dec->mem_size;
    }

    int have_fmt = 0;
    int have_data = 0;
    uint32_t avg_bps = 0;

    while (io_tell(dec) + 8u <= riff_end) {
        uint8_t chdr[8];
        if (io_read_exact(dec, chdr, 8u) != 0) {
            goto fail;
        }
        uint32_t csz = u32_le(chdr + 4);
        uint64_t body_pos = io_tell(dec);
        if (body_pos + (uint64_t)csz > riff_end) {
            goto fail;
        }

        if (tag_eq(chdr, "fmt ")) {
            if (csz < 66u) {
                goto fail;
            }
            uint8_t fmt[66];
            if (io_read_exact(dec, fmt, 66u) != 0) {
                goto fail;
            }
            uint16_t format_tag = u16_le(fmt + 0x00);
            uint16_t channels   = u16_le(fmt + 0x02);
            uint32_t srate      = u32_le(fmt + 0x04);
            avg_bps             = u32_le(fmt + 0x08);
            uint16_t cb_size    = u16_le(fmt + 0x10);
            if (format_tag != 0xFFFFu || (channels != 1u && channels != 2u) || srate == 0u || cb_size < 48u) {
                goto fail;
            }
            dec->info.sample_rate = srate;
            dec->info.channels = channels;
            dec->info.total_samples = u32_le(fmt + 0x18);
            dec->seek_table_size = u32_le(fmt + 0x28);
            dec->vorbis_data_off = u32_le(fmt + 0x2C);
            dec->max_packet_size = u16_le(fmt + 0x30);
            dec->last_granule_extra = u16_le(fmt + 0x32);
            dec->blocksize_0_exp = fmt[0x40];
            dec->blocksize_1_exp = fmt[0x41];
            if (dec->blocksize_0_exp < 6u || dec->blocksize_0_exp > 13u ||
                dec->blocksize_1_exp < dec->blocksize_0_exp || dec->blocksize_1_exp > 13u) {
                goto fail;
            }
            have_fmt = 1;
            uint64_t next_pos = body_pos + (uint64_t)csz + (uint64_t)(csz & 1u);
            if (next_pos > riff_end) next_pos = riff_end;
            if (io_seek(dec, next_pos) != 0) goto fail;
        } else if (tag_eq(chdr, "smpl")) {
            if (csz >= 60u) {
                uint8_t smpl[60];
                if (io_read_exact(dec, smpl, 60u) != 0) {
                    goto fail;
                }
                uint32_t loop_cnt = u32_le(smpl + 0x1C);
                if (loop_cnt >= 1u) {
                    dec->info.has_loop = 1u;
                    dec->info.loop_start = u32_le(smpl + 0x2C);
                    dec->info.loop_end = u32_le(smpl + 0x30);
                }
            }
            uint64_t next_pos = body_pos + (uint64_t)csz + (uint64_t)(csz & 1u);
            if (next_pos > riff_end) next_pos = riff_end;
            if (io_seek(dec, next_pos) != 0) goto fail;
        } else if (tag_eq(chdr, "data")) {
            dec->data_start = body_pos;
            dec->data_size = csz;
            have_data = 1;
            break;
        } else {
            uint64_t next_pos = body_pos + (uint64_t)csz + (uint64_t)(csz & 1u);
            if (next_pos > riff_end) next_pos = riff_end;
            if (io_seek(dec, next_pos) != 0) goto fail;
        }
    }

    if (!have_fmt || !have_data) {
        goto fail;
    }
    if ((dec->seek_table_size % 4u) != 0u ||
        dec->vorbis_data_off < dec->seek_table_size + 2u ||
        dec->vorbis_data_off > dec->data_size) {
        goto fail;
    }

    /* Read seek table if present */
    if (dec->seek_table_size > 0u) {
        dec->seek_count = dec->seek_table_size / 4u;
        dec->seek_table = (R2WemSeekEntry *)malloc((size_t)dec->seek_count * sizeof(R2WemSeekEntry));
        if (!dec->seek_table) {
            goto fail;
        }
        if (io_seek(dec, dec->data_start) != 0) {
            goto fail;
        }
        uint32_t cur_pcm = 0;
        uint32_t cur_off = dec->seek_table_size;
        uint8_t chunk[1024];
        uint32_t idx = 0;
        while (idx < dec->seek_count) {
            uint32_t batch = dec->seek_count - idx;
            if (batch > 256u) batch = 256u;
            if (io_read_exact(dec, chunk, (size_t)batch * 4u) != 0) {
                goto fail;
            }
            for (uint32_t j = 0; j < batch; j++) {
                uint16_t dpcm   = u16_le(chunk + j * 4u);
                uint16_t dbytes = u16_le(chunk + j * 4u + 2u);
                cur_pcm += dpcm;
                cur_off += dbytes;
                dec->seek_table[idx + j].pcm = cur_pcm;
                dec->seek_table[idx + j].byte_off = cur_off;
            }
            idx += batch;
        }
    }

    /* Initialize Vorbis headers */
    vorbis_info_init(&dec->vi);
    dec->vi_inited = 1;
    vorbis_comment_init(&dec->vc);
    dec->vc_inited = 1;

    if (build_and_feed_vorbis_headers(dec, avg_bps) != 0) {
        goto fail;
    }
    if (vorbis_synthesis_init(&dec->vd, &dec->vi) != 0) {
        goto fail;
    }
    dec->vd_inited = 1;
    if (vorbis_block_init(&dec->vd, &dec->vb) != 0) {
        goto fail;
    }
    dec->vb_inited = 1;

    size_t init_pkt_cap = dec->max_packet_size >= 2048u ? (size_t)dec->max_packet_size + 64u : 2048u;
    if (ensure_pkt_cap(dec, init_pkt_cap) != 0) {
        goto fail;
    }

    dec->prev_blockflag = 0;
    dec->packet_no = 3;
    dec->current_sample = 0;
    dec->skip_frames = 0;
    dec->eof = (dec->info.total_samples == 0u) ? 1 : 0;

    if (prime_packet_cursor(dec, dec->vorbis_data_off) != 0) {
        goto fail;
    }

    if (out_info) {
        *out_info = dec->info;
    }
    r2_ogg_ram_pop(prev_acc);
    return dec;

fail:
    r2_ogg_ram_pop(prev_acc);
    r2_wem_close(dec);
    return NULL;
}

/* -------------------------------------------------------------------------
 * Public API
 * ------------------------------------------------------------------------- */
R2WemDecoder *r2_wem_open_memory(const uint8_t *data, size_t size, R2WemInfo *out_info) {
    if (!data || size < 12u) {
        return NULL;
    }
    R2WemDecoder *dec = (R2WemDecoder *)calloc(1u, sizeof(R2WemDecoder));
    if (!dec) {
        return NULL;
    }
    dec->is_stream = 0;
    dec->mem_data = data;
    dec->mem_size = size;
    dec->mem_pos = 0;
    return wem_open_common(dec, out_info);
}

R2WemDecoder *r2_wem_open_stream(R2WemReadFn read_fn, R2WemSeekFn seek_fn, void *ctx, R2WemInfo *out_info) {
    if (!read_fn || !seek_fn) {
        return NULL;
    }
    R2WemDecoder *dec = (R2WemDecoder *)calloc(1u, sizeof(R2WemDecoder));
    if (!dec) {
        return NULL;
    }
    dec->stream_buf = (uint8_t *)malloc(R2_STREAM_BUF_SIZE);
    if (!dec->stream_buf) {
        free(dec);
        return NULL;
    }
    dec->is_stream = 1;
    dec->read_fn = read_fn;
    dec->seek_fn = seek_fn;
    dec->stream_ctx = ctx;
    return wem_open_common(dec, out_info);
}

int32_t r2_wem_read_float(R2WemDecoder *dec, float *out_pcm, int32_t max_frames) {
    if (!dec || max_frames < 0 || (!out_pcm && max_frames > 0)) {
        return -1;
    }
    if (max_frames == 0 || dec->eof || dec->current_sample >= dec->info.total_samples) {
        return 0;
    }

    size_t *prev_acc = r2_ogg_ram_push(&dec->vorbis_ram_bytes);
    int32_t frames_written = 0;
    uint16_t ch_cnt = dec->info.channels;

    while (frames_written < max_frames && dec->current_sample < dec->info.total_samples) {
        float **pcm = NULL;
        int avail = vorbis_synthesis_pcmout(&dec->vd, &pcm);
        if (avail > 0) {
            if (dec->skip_frames > 0u) {
                int to_skip = ((uint64_t)avail < dec->skip_frames) ? avail : (int)dec->skip_frames;
                vorbis_synthesis_read(&dec->vd, to_skip);
                dec->skip_frames -= (uint64_t)to_skip;
                dec->current_sample += (uint64_t)to_skip;
                continue;
            }

            uint64_t rem_total = (uint64_t)dec->info.total_samples - dec->current_sample;
            uint64_t rem_out   = (uint64_t)(max_frames - frames_written);
            int take = avail;
            if ((uint64_t)take > rem_total) take = (int)rem_total;
            if ((uint64_t)take > rem_out)   take = (int)rem_out;

            if (ch_cnt == 2u) {
                const float *c0 = pcm[0];
                const float *c1 = pcm[1];
                float *dst = out_pcm + (size_t)frames_written * 2u;
                for (int i = 0; i < take; i++) {
                    dst[i * 2]     = c0[i];
                    dst[i * 2 + 1] = c1[i];
                }
            } else {
                const float *c0 = pcm[0];
                float *dst = out_pcm + (size_t)frames_written;
                memcpy(dst, c0, (size_t)take * sizeof(float));
            }

            vorbis_synthesis_read(&dec->vd, take);
            frames_written += take;
            dec->current_sample += (uint64_t)take;
            if (dec->current_sample >= dec->info.total_samples) {
                dec->eof = 1;
                break;
            }
            continue;
        }

        if (!dec->has_cur_pkt) {
            dec->eof = 1;
            break;
        }
        if (feed_current_packet(dec) != 0) {
            r2_ogg_ram_pop(prev_acc);
            return -1;
        }
    }

    r2_ogg_ram_pop(prev_acc);
    return frames_written;
}

int r2_wem_seek_sample(R2WemDecoder *dec, uint64_t sample_frame) {
    if (!dec) {
        return -1;
    }

    size_t *prev_acc = r2_ogg_ram_push(&dec->vorbis_ram_bytes);

    if (sample_frame >= dec->info.total_samples) {
        vorbis_synthesis_restart(&dec->vd);
        dec->current_sample = dec->info.total_samples;
        dec->skip_frames = 0;
        dec->prev_blockflag = 0;
        dec->has_cur_pkt = 0;
        dec->has_next_pkt = 0;
        dec->eof = 1;
        r2_ogg_ram_pop(prev_acc);
        return 0;
    }

    uint64_t target = sample_frame;
    uint64_t start_off = dec->vorbis_data_off;
    uint64_t start_pcm = 0;

    if (target > 0u) {
        if (dec->seek_count > 0u && dec->seek_table) {
            /* Binary search for largest j with seek_table[j].pcm <= target */
            if (target >= dec->seek_table[0].pcm) {
                uint32_t lo = 0;
                uint32_t hi = dec->seek_count - 1u;
                while (lo < hi) {
                    uint32_t mid = lo + (hi - lo + 1u) / 2u;
                    if (dec->seek_table[mid].pcm <= target) {
                        lo = mid;
                    } else {
                        hi = mid - 1u;
                    }
                }
                start_off = dec->seek_table[lo].byte_off;
                start_pcm = dec->seek_table[lo].pcm;
            }
        } else {
            /* Linear packet header scan for non-seek-table WEMs */
            uint64_t scan_off = dec->vorbis_data_off;
            if (io_seek(dec, dec->data_start + scan_off) != 0) {
                r2_ogg_ram_pop(prev_acc);
                return -1;
            }
            uint32_t prev_bs = 0;
            uint64_t cur_pcm = 0;
            int is_first = 1;
            while (scan_off + 2u <= dec->data_size) {
                uint8_t phdr[3];
                size_t want = (scan_off + 3u <= dec->data_size) ? 3u : 2u;
                if (io_read_exact(dec, phdr, want) != 0) {
                    r2_ogg_ram_pop(prev_acc);
                    return -1;
                }
                uint16_t psz = u16_le(phdr);
                if (psz == 0u || scan_off + 2u + (uint64_t)psz > dec->data_size) {
                    r2_ogg_ram_pop(prev_acc);
                    return -1;
                }
                uint32_t m = (dec->mode_bits > 0u) ? ((uint32_t)phdr[2] & ((1u << dec->mode_bits) - 1u)) : 0u;
                if (m >= dec->mode_cnt) {
                    r2_ogg_ram_pop(prev_acc);
                    return -1;
                }
                uint32_t cur_bs = 1u << (dec->mode_blockflag[m] ? dec->blocksize_1_exp : dec->blocksize_0_exp);

                if (is_first) {
                    /* P_0 emits 0 samples; start_off/start_pcm already at (vorbis_data_off, 0) */
                    is_first = 0;
                    prev_bs = cur_bs;
                } else {
                    uint64_t next_pcm = cur_pcm + ((prev_bs + cur_bs) >> 2u);
                    if (next_pcm > target) {
                        break;
                    }
                    start_off = scan_off;
                    start_pcm = next_pcm;
                    cur_pcm = next_pcm;
                    prev_bs = cur_bs;
                }

                scan_off += 2u + (uint64_t)psz;
                if (io_seek(dec, dec->data_start + scan_off) != 0) {
                    r2_ogg_ram_pop(prev_acc);
                    return -1;
                }
            }
        }
    }

    if (vorbis_synthesis_restart(&dec->vd) != 0) {
        r2_ogg_ram_pop(prev_acc);
        return -1;
    }

    dec->prev_blockflag = 0;
    dec->packet_no = 3;
    dec->eof = 0;

    if (prime_packet_cursor(dec, start_off) != 0) {
        r2_ogg_ram_pop(prev_acc);
        return -1;
    }

    /* Feed priming packet P_k (emits 0 samples, sets right-half overlap buffer) */
    if (dec->has_cur_pkt) {
        if (feed_current_packet(dec) != 0) {
            r2_ogg_ram_pop(prev_acc);
            return -1;
        }
    }

    dec->current_sample = start_pcm;
    dec->skip_frames = target - start_pcm;

    r2_ogg_ram_pop(prev_acc);
    return 0;
}

void r2_wem_close(R2WemDecoder *dec) {
    if (!dec) {
        return;
    }
    size_t *prev_acc = r2_ogg_ram_push(&dec->vorbis_ram_bytes);
    if (dec->vb_inited) {
        vorbis_block_clear(&dec->vb);
        dec->vb_inited = 0;
    }
    if (dec->vd_inited) {
        vorbis_dsp_clear(&dec->vd);
        dec->vd_inited = 0;
    }
    if (dec->vc_inited) {
        vorbis_comment_clear(&dec->vc);
        dec->vc_inited = 0;
    }
    if (dec->vi_inited) {
        vorbis_info_clear(&dec->vi);
        dec->vi_inited = 0;
    }
    r2_ogg_ram_pop(prev_acc);

    free(dec->cur_pkt);
    free(dec->next_pkt);
    free(dec->trans_pkt);
    free(dec->seek_table);
    free(dec->stream_buf);
    free(dec);
}

size_t r2_wem_decoder_ram_bytes(const R2WemDecoder *dec) {
    if (!dec) {
        return 0;
    }
    size_t total = sizeof(R2WemDecoder);
    if (dec->stream_buf) {
        total += R2_STREAM_BUF_SIZE;
    }
    if (dec->seek_table) {
        total += (size_t)dec->seek_count * sizeof(R2WemSeekEntry);
    }
    if (dec->pkt_cap > 0u) {
        total += dec->pkt_cap * 3u + 4u;
    }
    total += dec->vorbis_ram_bytes;
    return total;
}
