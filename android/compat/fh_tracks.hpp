// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstring>

namespace fh_tracks {
// Only these legacy bundles pair a skin with a different donor's springs,
// or place their spring markers in a neighbouring bogie bundle.
inline bool restPose(const char* part){
    for(auto name:{"crusader_iiitrackl","crusader_iiitrackr","m19_dustertrackl","m19_dustertrackr",
                   "markvi_track_left","markvi_track_right","markvidesert_track_left","markvidesert_track_right",
                   "m3stuarttrackl","m3stuarttrackr"})
        if(!std::strcmp(part,name))return true;
    return false;
}
}
