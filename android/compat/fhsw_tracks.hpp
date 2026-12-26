// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "fh_tracks.hpp"
namespace fhsw_tracks {
inline bool restPose(const char* part){
    if(fh_tracks::restPose(part))return true;
    // Legacy FH chassis and replacement skins differ in bone order, length
    // and the number of non-rendered spring helpers on each side.
    for(auto name:{"brummbartrackl","brummbartrackr",
                   "type94lac_trackl","type94lac_trackr","m6ht_track_l","m6ht_track_r",
                   "ratte_l_track","ratte_r_track"})
        if(!std::strcmp(part,name))return true;
    return false;
}
}
