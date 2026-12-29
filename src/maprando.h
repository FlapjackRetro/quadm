// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "randomize.h"

namespace quadm::maprando {
bool generate(const randomize::Dirs &dirs, const std::string &seed, const std::string &skill,
              const std::string &progression, const randomize::LogicChoice::MapOptions &options,
              Json &result, std::string &error);
bool patch(const randomize::Dirs &dirs, const Json &seed, const std::vector<uint8_t> &input,
           std::vector<uint8_t> &output, std::string &error);
}
