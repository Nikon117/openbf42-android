// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <filesystem>

namespace bf {
// Shared across levels and mods. Android builds generate the tables from formulas.
struct RetailGameplayTables {
    std::array<float,101> steering{},preparation{},declining{};
    std::array<float,21> recoilReturn{};
    std::array<float,9> recoilClimb{};
};
void initializeRetailValuesForLevel(const std::filesystem::path& level);
const RetailGameplayTables& retailGameplayTables();
const float* retailRecoilValues(bool returns);
}
