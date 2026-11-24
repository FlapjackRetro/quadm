// SPDX-License-Identifier: GPL-3.0-or-later
// Applying an xdelta3 (VCDIFF) patch in memory, with xdelta3's own decoder (pinned in deps.lock,
// built with liblzma: AM2R's patches use its LZMA secondary compression). DECISIONS.md #43.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Decodes `patch` against `source` into a buffer from malloc (*out, *out_size; free it). Returns
// 0, or an error with a message in `err` (err_size bytes, NUL-terminated).
int quadm_xdelta_apply(const uint8_t *source, size_t source_size, const uint8_t *patch, size_t patch_size,
                       uint8_t **out, size_t *out_size, char *err, size_t err_size);

#ifdef __cplusplus
}
#endif
