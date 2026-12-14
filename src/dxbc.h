#pragma once
#include <stdint.h>
void dxbc_checksum(const uint8_t *blob, uint32_t size, uint32_t out[4]);
uint8_t *dxbc_patch_svpos(const uint8_t *blob, uint32_t size, float inv_sx, float inv_sy, uint32_t *out_size, int *n_reads);
