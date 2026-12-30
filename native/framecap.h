#pragma once
#include <algorithm>
#include <cstdint>

// FrameCap.java. One per panel, called only by the game thread. Never wait for a display.
class FrameCap {
    int rate=0;
    int64_t next=0;
    bool pending=false;
public:
    bool due(int64_t now,int fps,bool changed) {
        pending|=changed;
        if (!pending || (fps && fps==rate && now<next)) return false;
        if (fps) {
            const int64_t period=1000000000/fps;
            // Keep the cadence through audio jitter, discard missed deadlines after stalls.
            next=std::max((fps!=rate?now:next)+period,now+period/2);
        }
        rate=fps;
        pending=false;
        return true;
    }
};
