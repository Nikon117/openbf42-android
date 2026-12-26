// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "rfa.hpp"
namespace bf {
struct Image {uint32_t width=0,height=0;Bytes rgba;};
Image decodeDDS(const Bytes& bytes);
// Decode the same upper-left samples retained by successive half-size uploads.
Image decodeDDSForUpload(const Bytes& bytes,uint32_t limit);
std::vector<Image> decodeDDSMipmaps(const Bytes& bytes);
}
