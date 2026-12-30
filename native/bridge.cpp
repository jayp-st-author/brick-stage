#include "runtime.h" 
struct AdxHistory {
    s32 last, older;
    constexpr s32 decode(int nibble, s32 scale, u32 a, u32 b, s32 bias) {
        s32 prediction = s32(last*a + older*b) >> 12;
        older = last;
        last = std::clamp(prediction + ((nibble^8)-8)*scale + bias, -32768, 32767);
        return last;
    }
};

constexpr bool testAdx() {
    constexpr u8 a[] = {0x81,0x23,0x45,0x67,0xfe,0xdc,0xba,0x98,0x76,0x54,0x32,0x10,0xff,0,0x88,0x77};
    constexpr u8 b[] = {0x01,0x99,0xcb,0xad,0x77,0x78,0xff,0xf0,0,0x03,0x12,0x34,0x56,0xef,0xec,0x10};
    AdxHistory left{13000,16000}, right{-32000,-31000};
    for (u8 byte : a) for (int shift : {4,0}) {
        left.decode((byte>>shift)&15,317,7075,-3056,0);
        right.decode((byte>>shift)&15,4001,7075,-3056,0);
    }
    if (left.last!=-374 || left.older!=-1686 || right.last!=32767 || right.older!=-7100) return false;
    for (u8 byte : b) for (int shift : {4,0})
        left.decode((byte>>shift)&15,317,7075,-3056,0);
    return left.last==10827 && left.older==11750;
}
static_assert(testAdx());

// BLRP supplies the predictor history and scales. Only the inner sample loop
// moves to the host, so seeking, stream refills and stem automation stay intact.
void adx(Task& c, bool stereo) {
    auto r = c.r;
    auto word = [&](u32 at) { return c.get(at,4); };
    const s32 bias = word(c.g->dataAddress(0x02176090));
    auto block = [&](u32 src, u32& dst, s32 scale, u32& last, u32& older, u32 a, u32 b) {
        AdxHistory history{s32(last),s32(older)};
        for (unsigned i=0; i<16; ++i) {
            u32 input;
            input=c.get(src+i,1);
            for (int shift : {4,0}) {
                s32 value = history.decode((input>>shift)&15,scale,a,b,bias);
                c.put(dst,u16(value),2);
                dst += 2;
            }
        }
        last = history.last;
        older = history.older;
    };
    if (stereo) {
        block(r[0],    r[2], word(r[13]+12), r[8],r[6],r[5],r[4]);
        block(r[0]+18, r[11],word(r[13]+8),  r[7],r[9],r[5],r[4]);
        ++sound::stereoBlocks;
    } else {
        block(r[0],r[2],r[9],r[12],r[5],r[8],r[7]);
        ++sound::monoBlocks;
    }
    r[0] += 16;
    // Account for the block in the hardware scheduler without iterating ARM opcodes.
    c.left -= stereo ? 256 : 128;
    c.pc = c.g->audioAddress(stereo ? 0x0210dfb4 : 0x0210d824);
}


void sendWords(Task& c) {
    auto r=c.r;
    do {
        r[2]=c.get(r[0],4);
        r[0]+=4;
        c.put(r[1],r[2],4);
        c.left-=3;
    } while(s32(r[0])<s32(r[12]) && c.left>0);
    c.pc=c.g->audioAddress(0x021370bc);
}

void Task::fail(u32 at) {
    INFO("Unmapped BLRP %d%s %08x from %08x lr %08x sp %08x mode %x frame %u",sub?7:9,thumb?"T":"",at,pc,r[14],r[13],status(),g->frames);
    g->failed=true;
    left=0;
}

u32 Task::shift(u32 x,int kind,u8 k,bool set) {
    if(!k) return x;
    if(kind==3) {
        x=ror(x,k);
        if(set) carry=x>>31;
        return x;
    }
    if(kind==2) k=std::min<int>(k,32);
    if(set) carry=k<=32 && ((x>>(kind?k-1:32-k))&1);
    if(kind==2) return s32(x)>>std::min<int>(31,k);
    return k>=32?0:kind?x>>k:x<<k;
}
u32 Task::sat(s64 x) {
    if(x>INT32_MAX || x<INT32_MIN) mode|=1<<27;
    return std::clamp<s64>(x,INT32_MIN,INT32_MAX);
}
u32 Task::status() const {
    return mode|(u32(n)<<31)|(z<<30)|(carry<<29)|(v<<28)|(thumb<<5);
}
void Task::setStatus(u32 x,u32 mask,bool save) {
    if(save) {
        auto& s=psr[mode&31];
        s=(s&~mask)|(x&mask);
        return;
    }
    x=(status()&~mask)|(x&mask);
    int old=mode&31, target=x&31;
    if(old!=target) {
        sp[old]=r[13]; lr[old]=r[14];
        r[13]=sp[target]; r[14]=lr[target];
    }
    mode=x&0x0fffffdf;
    n=x>>31; z=x>>30&1; carry=x>>29&1; v=x>>28&1; thumb=x&32;
}
void Task::restore(u32 target) {
    setStatus(saved(),~0u,false);
    pc=target&(thumb?~1u:~3u);
}
void Task::control(int key,u32 value) {
    sys[key]=value;
    if(key==0x704) { halted=true; left=0; }
}
void Task::multi(int base,u32 mask,bool load,bool before,bool up,bool update,bool user) {
    int bytes=__builtin_popcount(mask)*4;
    u32 at=r[base]-(up?0:bytes)+(up==before?4:0);
    u32 end=r[base]+(up?bytes:-bytes);
    bool restorePC=user && load && (mask&32768);
    while(mask) {
        int i=__builtin_ctz(mask);
        mask&=mask-1;
        bool alt=user && !restorePC && (mode&31)!=31;
        u32& dest=alt && i==13?sp[31]:alt && i==14?lr[31]:r[i];
        if(load) {
            u32 value=get(at,4);
            if(i==15) {
                if(update) r[base]=end;
                if(restorePC) restore(value); else branch(value);
                return;
            }
            dest=value;
        } else put(at,dest,4);
        at+=4;
    }
    if(update) r[base]=end;
}

#include <cmath>
void Task::bios(unsigned id) {
#ifndef __ANDROID__
    static bool traced[256];
    if(!traced[id]) {INFO("service %x at %x",id,pc);traced[id]=true;}
#endif
    switch(id) {
    case 3: left-=std::min(r[0],10000u);if(sub)left=0;r[0]=0;break;
    case 4: case 5: case 6:
        halted=true;left=0;break;
    case 9: {
        s64 a=s32(r[0]),b=s32(r[1]);
        s64 q=b?a/b:(a<0?1:-1);
        r[0]=q; r[1]=a-b*q; r[3]=std::abs(q); break;
    }
    case 11: case 12: {
        int width=(id==12 || (r[2]&0x4000000))?4:2;
        u32 count=r[2]&0x1fffff;
        for(u32 i=0;i<count;i++) {
            put(r[1],get(r[0],width),width);
            if(!(r[2]&0x1000000)) r[0]+=width;
            r[1]+=width;
        }
        break;
    }
    case 13:r[0]=std::sqrt(double(r[0]));break;
    case 14:{
        u16 crc=r[0];
        for(u32 i=0;i<r[2];i++) {
            crc^=get(r[1]+i,1);
            for(int b=0;b<8;b++) crc=(crc>>1)^((crc&1)?0xa001:0);
        }
        r[0]=crc; break;
    }
    case 15:r[0]=0;break;
    case 0x12: {
        // ARM C library semihost console, used by the retail diagnostic logger.
        if(pc>=g->audioAddress(0x021069f0) && pc<=g->audioAddress(0x02106a24) && r[0]==3) {
            static char line[256];
            static int used;
            char ch=get(r[1],1);
            if(ch=='\n' || used==255){line[used]=0;INFO("BLRP: %s",line);used=0;}
            else line[used++]=ch;
            break;
        }
        fail(pc);
        break;
    }
    case 0x1a:r[0]=std::lround(std::sin(r[0]*3.141592653589793/128)*32768);break;
    case 0x1b:r[0]=std::lround((std::exp2(r[0]/768.)-1)*65536);break;
    case 0x1c: {
        // BLRP adds the corresponding hardware divider in the upper byte.
        int db=int(std::min(723u,r[0]))-723;
        int divider=db<-240?16:db<-120?4:db<-60?2:1;
        r[0]=std::min(127l,std::lround(127*divider*std::pow(10.,db/200.)));
        break;
    }
    default:INFO("Unknown service %x",id);fail(pc);
    }
}


// The front end already supplies calibrated panel coordinates. Deliver them at the
// same game poll as the buttons, without waiting for the accessory SPI queue.
void samplePen(Task& c) {
#if defined(__ANDROID__) || defined(BRICK_WINDOWS)
    extern int readPen();
    c.g->touch=readPen();
#endif
    int pos=c.g->touch;
    if (pos>=0) {
        c.put(c.g->dataAddress(0x216f8ca),pos&255,2);
        c.put(c.g->dataAddress(0x216f8cc),pos>>8,2);
    }
    c.put(c.g->dataAddress(0x216f8ce),pos>=0,2);
    c.put(c.g->dataAddress(0x216f8d0),0,2);
    c.branch(c.r[14]);
}
