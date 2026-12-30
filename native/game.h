#pragma once
#include <cstdint>

using u8=uint8_t; using u16=uint16_t; using u32=uint32_t; using u64=uint64_t;
using s8=int8_t; using s16=int16_t; using s32=int32_t; using s64=int64_t;
constexpr u32 ror(u32 x,unsigned n) { return (x>>(n&31))|(x<<((-n)&31)); }
constexpr u64 join(u32 lo,u32 hi) { return (u64(hi)<<32)|lo; }
inline int clz32(u32 v) { return v ? __builtin_clz(v) : 32; }

struct GameData;
struct Task {
    u32 r[16],pc;
    int left;
    bool n,z,carry,v,thumb,sub,halted;
    u32 mode,sp[32],lr[32],psr[32],sys[4096];
    GameData *g;
    u32 nz(u32 x) { n=x>>31; z=!x; return x; }
    void nz64(u64 x) { n=x>>63; z=!x; }
    u32 plus(u32 a,u32 b,bool add) {
        u64 x=u64(a)+b+add;
        carry=x>>32;
        v=(~(a^b)&(a^u32(x)))>>31;
        return nz(x);
    }
    u32 rrx(u32 b,bool set) {
        u32 x=(u32(carry)<<31)|(b>>1);
        if(set) carry=b&1;
        return x;
    }
    u32 shift(u32 x,int kind,u8 amount,bool set);
    u32 sat(s64 x);
    u32 status() const;
    u32 saved() const { return psr[mode&31]; }
    void setStatus(u32 x,u32 mask,bool saved);
    void control(int key,u32 value);
    void restore(u32 value);
    void branch(u32 value) { thumb=value&1; pc=value&(thumb?~1u:~3u); }
    u32 get(u32 addr,int size);
    void put(u32 addr,u32 value,int size);
    void multi(int base,u32 mask,bool load,bool before,bool up,bool update,bool user);
    void bios(unsigned call);
    void fail(u32 at);
};
void nextBlock(Task&);
void adx(Task&,bool);
void sendWords(Task&);
unsigned readPad();

