// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <GLES3/gl3.h>
#include <array>
#include <cstdint>

namespace mobile {
// Reuse the shared diagonal. The maximum index stays below 0xffff,
// including drivers that enable fixed-index primitive restart.
constexpr unsigned quadCapacity=4096;
inline GLuint quadIndices(){
    std::array<uint16_t,quadCapacity*6> data;
    size_t i=0;
    for(unsigned n=0;n<quadCapacity;++n)
        for(unsigned corner:{0,1,2,0,2,3})data[i++]=uint16_t(4*n+corner);
    GLuint buffer=0;
    glGenBuffers(1,&buffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,buffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(data),data.data(),GL_STATIC_DRAW);
    return buffer;
}
}
