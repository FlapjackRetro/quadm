/* SPDX-License-Identifier: GPL-3.0-or-later
 * Compiles the fetched stb_image.h / stb_image_write.h (deps/src/stb, pinned in deps.lock) for the
 * sprite bank's PNG files. The files themselves are public domain / MIT. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include QUADM_STB_IMAGE_FILE
#include QUADM_STB_IMAGE_WRITE_FILE
