#include "bb_codec.h"

int bb_id_width(uint32_t id) {
    if (id < BB_ID_TIER1) return 1;
    if (id < BB_ID_TIER1 + BB_ID_TIER2) return 2;
    if (id < BB_MAX_IDS) return 3;
    return 0;
}

int bb_id_encode(uint32_t id, uint8_t out[3]) {
    int w = bb_id_width(id);
    if (w == 1) {
        out[0] = (uint8_t)id;
    } else if (w == 2) {
        uint32_t v = id - BB_ID_TIER1;
        out[0] = (uint8_t)(0x80u | (v >> 8)); out[1] = (uint8_t)v;
    } else if (w == 3) {
        uint32_t v = id - BB_ID_TIER1 - BB_ID_TIER2;
        out[0] = (uint8_t)(0xC0u | (v >> 16)); out[1] = (uint8_t)(v >> 8); out[2] = (uint8_t)v;
    }
    return w;
}

int bb_code_width(uint8_t lead) {
    if (lead < 0x80) return 1;
    if (lead < 0xC0) return 2;
    if (lead < 0xE0) return 3;
    return 0;
}

bb_status bb_id_decode(const uint8_t *p, size_t avail, uint32_t *id, int *width) {
    if (avail == 0) return BB_ERR_FORMAT;
    int w = bb_code_width(p[0]);
    if (w == 0 || avail < (size_t)w) return BB_ERR_FORMAT;
    if (w == 1) *id = p[0];
    else if (w == 2) *id = BB_ID_TIER1 + ((((uint32_t)p[0] & 0x3Fu) << 8) | p[1]);
    else *id = BB_ID_TIER1 + BB_ID_TIER2 + ((((uint32_t)p[0] & 0x1Fu) << 16) | ((uint32_t)p[1] << 8) | p[2]);
    if (width) *width = w;
    return BB_OK;
}
