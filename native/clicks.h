#pragma once
#include <atomic>
#include <cstdint>

// 48 kHz stereo. Publish the first frame of each click to the non-realtime reader.
struct ClickTrack {
    static constexpr int beats=20;
    std::atomic<bool> trigger{false};
    std::atomic<int> produced{0};
    int64_t positions[beats];
    bool manual;
    int cursor, next, age;

    void reset(bool response) {
        manual=response;
        trigger=false;
        produced=cursor=0;
        next=manual?-1:48000;
        age=720;
    }
    void render(int16_t* out,int frames,int64_t first) {
        int count=produced.load(std::memory_order_relaxed);
        if(manual && trigger.exchange(false))next=cursor;
        for(int i=0;i<frames;++i,++cursor) {
            if(count<beats && cursor==next) {
                positions[count]=first+i;
                produced.store(++count,std::memory_order_release);
                next=manual?-1:next+24000;
                age=0;
            }
            int value=age<720?(720-age)*(age%48<24?12:-12):0;
            out[2*i]=out[2*i+1]=int16_t(value);
            ++age;
        }
    }
    int64_t timeMs(int index,int64_t frame,int64_t ns) const {
        if(index<0 || index>=produced.load(std::memory_order_acquire))return 0;
        int64_t elapsed=frame-positions[index];
        if(elapsed<0)return 0;
        if(elapsed>24000)return -1;
        return (ns-elapsed*1000000/48+500000)/1000000;
    }
};
