// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace bf {
// PPC adds modulo 2^32. Both counters belong to one observation lifetime.
inline void addSpottedCounter(int32_t& value,int32_t increment){
    const uint32_t sum=uint32_t(value)+uint32_t(increment);
    value=int32_t(int64_t(sum)-(sum>INT32_MAX?int64_t(1)<<32:0));
}
}
