// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

// No STL objects or exceptions cross the boundary between the APK libraries.
// All pointers are borrowed only for the duration of the call.
struct ModPatchHost {
    unsigned abi;
    const char* id;
    const char* version;
    const char* level; // null while opening the menu
    const char* mode;
    size_t lexicons;
    void* context;
    int (*read)(void*,const char*,const uint8_t**,size_t*);
    int (*replace)(void*,const char*,const uint8_t*,size_t);
    void (*message)(const char*);
};
using ApplyModPatch=int (*)(const ModPatchHost*);

using SupplyAdjustment=bool (*)(const char* level,float amount,float* damage);
struct ModDriverInput {
    int id;
    float x,z,forwardX,forwardZ,speed,seconds,throttle,yaw;
};
struct ModDriverState { unsigned point;float stillTime,reverseTime,lastX,lastZ,travelSpeed; };
using DriveRoute=void (*)(ModDriverInput*,ModDriverState*);
