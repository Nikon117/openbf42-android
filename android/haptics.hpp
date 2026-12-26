// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace mobile {
// Only a locally realized shot reaches this observer. Mounted fire wins
// when multiple weapons discharge in the same display frame.
class GameHaptics {
public:
    bool enabled=false;
    struct Frame {bool fire=false,mounted=false;} frame;
    void begin(){frame={};}
    void fire(bool mounted=false){
        if(enabled){frame.fire=true;frame.mounted|=mounted;}
    }
};
}
