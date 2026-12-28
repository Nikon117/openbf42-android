// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs.hpp"
#include <optional>
#include <string>
namespace bf {
struct OriginalGeometryStringReference {std::string className,initializer;};
// GeometryTemplateManager::getTemplate0x303a14 searches the complete name
// first. Only a miss reaches this first-colon split; the complete authored
// name remains the new template identity. Callers still own class admission,
// template construction/caching and the class's IStringInit implementation.
inline std::optional<OriginalGeometryStringReference> originalGeometryStringReference(const std::string& name){
    const auto colon=name.find(':');if(colon==std::string::npos)return {};
    return OriginalGeometryStringReference{name.substr(0,colon),name.substr(colon+1)};
}
// Call only after a miss in the declaration registry. The complete suffix is
// the authored mesh identifier, including any directories or file extension.
inline std::optional<std::string> implicitStandardMeshFile(const Vfs& assets,
        const std::string& prefix,const std::string& id){
    if(id.empty()||id=="none"||id.find("..")!=std::string::npos)return {};
    auto file=id;
    if(auto ref=originalGeometryStringReference(id)){
        if(canonical(ref->className)!="standardmesh"||ref->initializer.empty())return {};
        file=canonical(ref->initializer);
    }
    if(!assets.contains(resolveGeometryFile(assets,prefix,file)))return {};
    return file;
}
}
