#include "runtime.h"

// Replace the radio calls at the game's WirelessManager boundary. The retail
// code still runs the lobby, synchronizes song starts and judges every player.
bool GameData::wireless() {
    auto& c=main;
    auto& r=c.r;
    const u32 wh=c.get(dataAddress(0x216f978),4);
    auto state=[&](int value){c.put(wh+0x2f08,value,4);};
    u32 answer=1;
    switch(c.pc+(usa?0x3c:0)) {
    case 0x203c438: // initialize
        band={};
        state(1);
        break;
    case 0x203a720: // channel measurement
        c.put(wh+0xcd0,1,2);
        state(7);
        break;
    case 0x203c124: // start parent
        band={Band::Host,0,1};
        c.put(wh+0xcaa,0,2);
        c.put(wh+0xcac,1,2);
        state(5);
        break;
    case 0x203b220: // start scan
        band={Band::Scan};
        state(2);
        break;
    case 0x203a318:
        // When the player selects the empty room, let them enter a new address.
        if (band.mode!=Band::Scan || band.mask || r[14]+(usa?0x3c:0)!=0x208dac8)return false;
        band.mode=Band::Prompt;
        answer=0;
        break;
    case 0x203a34c: { // refresh the manual LAN entry
        if(band.mode!=Band::Scan)return false;
        const char* name="LAN Room";
        c.put(wh+0x10c,180,4);
        c.put(wh+0x4c+0x3c,0x24,2);
        c.put(wh+0x4c+0x3e,16,2);
        c.put(wh+0x4c+0x40,1,2);
        for(int i=0;i<8;i++)c.put(wh+0x9c+i*2,name[i],2);
        return false;
    }
    case 0x203b494: // end scan, keep the selected descriptor for connect
        state(1);
        break;
    case 0x203b55c:
        if(!band.seat || band.seat>=4 || band.error || !band.mask) {
            state(9);
            answer=0;
            break;
        }
        band.mode=Band::Join;
        c.put(wh+0xcaa,band.seat,2);
        c.put(wh+0xcac,band.mask,2);
        state(5);
        break;
    case 0x203a03c: // state poll
        if(!band.error)return false;
        state(9);
        c.put(wh+0xcb0,5,4);
        answer=9;
        break;
    case 0x203a300:
        if(!band.mode)return false;
        answer=band.mode==Band::Scan?0:band.mask;
        c.put(wh+0xcac,answer,2);
        break;
    case 0x203a9c0:
        if(band.mode!=Band::Host || r[1]<1 || r[1]>3)return false;
        band.mask&=~(1<<r[1]);
        break;
    case 0x203a234: // step data sharing
        band.tick=1;
        for(int i=0;i<84;i+=4)store(band.rows[band.seat]+i,c.get(r[1]+i,4));
        break;
    case 0x203a2c4: { // received player data
        unsigned id=r[1];
        if(id>=4 || !(band.mask&(1<<id)))answer=0;
        else {
            answer=wh+0x2d00+id*84;
            for(int i=0;i<84;i+=4)c.put(answer+i,fetch<u32>(band.rows[id]+i),4);
        }
        break;
    }
    case 0x203b998: case 0x203bd2c:
        band={};state(1);
        break;
    case 0x203c554: case 0x203bb94:
        band={};state(0);
        break;
    default:return false;
    }
    r[0]=answer;
    c.branch(r[14]);
    c.left-=8;
    return true;
}
