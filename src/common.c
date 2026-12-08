#include "bb_common.h"
#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

const char *bb_strerror(bb_status s) {
    switch (s) {
    case BB_OK: return "ok";
    case BB_ERR_IO: return "I/O error";
    case BB_ERR_NOMEM: return "out of memory";
    case BB_ERR_FORMAT: return "not a Biblios file, or unsupported version";
    case BB_ERR_CORRUPT: return "data is corrupt or inconsistent";
    case BB_ERR_FULL: return "identifier space exhausted";
    case BB_ERR_NOTFOUND: return "not found";
    case BB_ERR_ARG: return "invalid argument";
    case BB_ERR_EMPTY: return "input file is empty";
    }
    return "unknown error";
}

uint32_t bb_crc32(uint32_t crc, const void *buf, size_t n) {
    static uint32_t table[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = 1;
    }
    const uint8_t *p = buf;
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

bb_status bb_fwrite_crc(FILE *f, uint32_t *crc, const void *p, size_t n) {
    if (n == 0) return BB_OK;
    if (fwrite(p, 1, n, f) != n) return BB_ERR_IO;
    if (crc) *crc = bb_crc32(*crc, p, n);
    return BB_OK;
}

bb_status bb_fclose_sync(FILE *f) {
    bb_status st = BB_OK;
    if (fflush(f) != 0 || fsync(fileno(f)) != 0) st = BB_ERR_IO;
    if (fclose(f) != 0) st = BB_ERR_IO;
    return st;
}

bb_status bb_read_file(const char *path, uint8_t **buf, size_t *len) {
    struct stat st;
    if (stat(path, &st) != 0) return errno == ENOENT ? BB_ERR_NOTFOUND : BB_ERR_IO;
    if (!S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > 0x7FFFFFFFull) return BB_ERR_ARG;
    FILE *f = fopen(path, "rb");
    if (!f) return BB_ERR_IO;
    size_t n = (size_t)st.st_size;
    uint8_t *b = malloc(n ? n : 1);
    if (!b) { fclose(f); return BB_ERR_NOMEM; }
    if (n && fread(b, 1, n, f) != n) { free(b); fclose(f); return BB_ERR_IO; }
    fclose(f);
    *buf = b;
    *len = n;
    return BB_OK;
}
