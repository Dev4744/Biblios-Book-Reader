/* bb_common.h - status codes, CRC-32, little-endian helpers, small I/O helpers. */
#ifndef BB_COMMON_H
#define BB_COMMON_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum {
    BB_OK = 0,
    BB_ERR_IO,
    BB_ERR_NOMEM,
    BB_ERR_FORMAT,   /* not a Biblios file / unsupported version */
    BB_ERR_CORRUPT,  /* checksum or consistency failure */
    BB_ERR_FULL,     /* identifier space exhausted */
    BB_ERR_NOTFOUND,
    BB_ERR_ARG,
    BB_ERR_EMPTY
} bb_status;

const char *bb_strerror(bb_status s);

/* zlib-compatible CRC-32; start with crc = 0 and chain calls. */
uint32_t bb_crc32(uint32_t crc, const void *buf, size_t n);

static inline void bb_put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void bb_put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static inline void bb_put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static inline uint16_t bb_get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t bb_get32(const uint8_t *p) { uint32_t v = 0; for (int i = 3; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static inline uint64_t bb_get64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }

/* fwrite that also feeds a running CRC. */
bb_status bb_fwrite_crc(FILE *f, uint32_t *crc, const void *p, size_t n);
/* fflush + fsync + fclose. Always closes. */
bb_status bb_fclose_sync(FILE *f);
/* Read a whole regular file into a malloc'd buffer (caller frees). */
bb_status bb_read_file(const char *path, uint8_t **buf, size_t *len);
#endif
