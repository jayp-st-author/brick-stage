#include "clicks.h"
#include <cassert>
#include <cstdio>

int main() {
    ClickTrack c;
    int16_t pcm[2*511];
    c.reset(false);
    int64_t base=12345;
    int onsets=0;
    bool active=false;
    for(int i=0;i<560000;i+=511) {
        c.render(pcm,511,base+i);
        for(int j=0;j<511;j++) {
            assert(pcm[2*j]==pcm[2*j+1]);
            if(!active && pcm[2*j]) {
                assert(i+j==48000+24000*onsets);
                int64_t frame=base+i+j;
                assert(c.timeMs(onsets,frame-1,0)==0);
                assert(c.timeMs(onsets,frame+480,4010000000)==4000);
                assert(c.timeMs(onsets,frame+24001,0)==-1);
                ++onsets;
            }
            active=pcm[2*j]!=0;
        }
    }
    assert(onsets==20);
    c.reset(true);
    for(int i=0;i<300;i++)c.render(pcm,192,i*192);
    assert(!c.produced && !pcm[0]);
    c.trigger=true;
    c.render(pcm,192,57600);
    assert(pcm[0] && c.produced==1 && c.positions[0]==57600);
    for(int i=301;i<600;i++)c.render(pcm,192,i*192);
    assert(c.produced==1 && !pcm[0]);
    puts("48 kHz metronome, manual response, timestamp conversion and restart passed");
}
