// SPDX-License-Identifier: GPL-3.0-or-later
// SHA-256 (FIPS 180-4), for checking pinned downloads (deps.lock) and AM2R patch data.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace quadm {

class Sha256 {
public:
    Sha256();
    void update(const uint8_t *data, size_t size);
    std::string hex();   // finishes the hash: lowercase hex

private:
    void block(const uint8_t *p);
    uint32_t h_[8];
    uint8_t buf_[64];
    size_t used_ = 0;
    uint64_t total_ = 0;
};

std::string sha256_hex(const uint8_t *data, size_t size);
std::string sha256_file(const std::string &path);   // "" if it can't be read

}  // namespace quadm
