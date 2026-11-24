/* SPDX-License-Identifier: GPL-3.0-or-later
 * Compiles the fetched stb_vorbis.c (deps/src/stb, pinned in deps.lock) as its own small library,
 * so its warnings stay out of QuadM's code. The file itself is public domain / MIT. */
#define STB_VORBIS_NO_PUSHDATA_API
#include QUADM_STB_VORBIS_FILE
