#ifndef R2_WEM_DECODER_H
#define R2_WEM_DECODER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque stream/memory Wwise 0xFFFF Vorbis decoder handle */
typedef struct R2WemDecoder R2WemDecoder;

typedef struct R2WemInfo {
    uint32_t sample_rate;
    uint16_t channels;
    uint32_t total_samples;     /* PCM frames per channel (0 if unknown) */
    uint32_t loop_start;        /* Loop start sample frame (0 if none) */
    uint32_t loop_end;          /* Loop end sample frame (0 if none) */
    uint8_t  has_loop;
} R2WemInfo;

/* Custom read/seek callback for file/pread/ring-buffer streaming (avoids loading entire 16 MB music WEM into RAM) */
typedef size_t (*R2WemReadFn)(void *ctx, void *dst, size_t bytes);
typedef int    (*R2WemSeekFn)(void *ctx, int64_t offset, int whence);

R2WemDecoder *r2_wem_open_memory(const uint8_t *data, size_t size, R2WemInfo *out_info);
R2WemDecoder *r2_wem_open_stream(R2WemReadFn read_fn, R2WemSeekFn seek_fn, void *ctx, R2WemInfo *out_info);

/* Decode interleaved float32 PCM frames (up to max_frames). Returns frames decoded, 0 on EOF, <0 on error. */
int32_t r2_wem_read_float(R2WemDecoder *dec, float *out_pcm, int32_t max_frames);
int     r2_wem_seek_sample(R2WemDecoder *dec, uint64_t sample_frame);
void    r2_wem_close(R2WemDecoder *dec);
size_t  r2_wem_decoder_ram_bytes(const R2WemDecoder *dec);

#ifdef __cplusplus
}
#endif

#endif /* R2_WEM_DECODER_H */
