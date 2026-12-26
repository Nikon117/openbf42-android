// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "original_console_float.hpp"
#include <array>
#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
namespace bf {
// Vec2 operator0x822ba0 and GeometryTemplate.scale converter0x3192d4
// and the BundleTemplate child-rotation converter at 0x183d28 reuse one
// float across the component reads. Object placement uses separate locals.
template<size_t N>std::array<float,N> originalConsoleReusedFloatComponents(
    const std::string& argument,const std::string& property) {
    static_assert(N>0);
    std::istringstream input(argument);input.imbue(std::locale::classic());
    float component;
    if(!readOriginalConsoleFloat(input,component)||!std::isfinite(component))
        throw std::runtime_error("Unestablished "+property+" first component: "+argument);
    std::array<float,N> result;result[0]=component;
    for(size_t axis=1;axis<N;++axis){
        char separator;
        // num_get<float> at 0x80270c skips the destination store on
        // failbit. Subsequent formatted reads on the failed stream make no
        // writes either. The preceding successfully read axis remains here.
        if(input>>separator){
            float next;
            if(readOriginalConsoleFloat(input,next)){
                if(!std::isfinite(next))throw std::runtime_error("Non-finite "+property+" component: "+argument);
                component=next;
            }
        }
        result[axis]=component;
    }
    return result; // These original converters do not validate trailing text.
}
// Single-value setters extract one number from a stream (for example,
// Windows EngineTemplate torque, 0x52c5c0). They do not require EOF. Keep
// the ordinary complete numeric tokens cheap for live vehicle properties.
inline float originalConsoleScalar(const std::string& argument,const char* property){
    const int saved=errno;
    errno=0;
    char* end=nullptr;
#ifdef __ANDROID__
    const float value=std::strtof(argument.c_str(),&end);
#else
    const float value=strtof_l(argument.c_str(),&end,LC_C_LOCALE);
#endif
    const bool complete=end!=argument.c_str()&&end==argument.data()+argument.size()&&errno!=ERANGE;
    errno=saved;
    if(complete&&std::isfinite(value))return value;
    // Includes the original decimal grammar, finite checks and failed
    // extraction behavior. In particular a comma is not a decimal point.
    return originalConsoleReusedFloatComponents<1>(argument,property)[0];
}
}
