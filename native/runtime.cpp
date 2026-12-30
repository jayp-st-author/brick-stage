#include "runtime.h"
#include <cmath>

namespace {
constexpr u8 songSaveTag[GameData::saveTagBytes]={'B','R','I','C','K','R','B',3};
}

bool GameData::restoreSongProgress(const u8* bytes,unsigned length) {
    if (!length || length==cartridgeSaveBytes) return true;
    if (length!=expandedSaveBytes || memcmp(bytes+cartridgeSaveBytes,songSaveTag,sizeof songSaveTag))
        return false;
    const auto* extra=bytes+cartridgeSaveBytes+saveTagBytes;
    memcpy(songProgress.data(),extra,rb3ScoreBytes);
    memcpy(history.data(),extra+rb3ScoreBytes,sizeof history);
    memcpy(songProgress.data()+SongLibrary::addedSongs,extra+rb3ScoreBytes+sizeof history,unpluggedScoreBytes);
    songProgressSaved=true;
    return true;
}

bool GameData::restoreLegacySongProgress(const u8* bytes) {
    if (!validSave(bytes))return false;
    // The previous song mode used the 25 original Quickplay slots in cartridge order.
    for (unsigned i=0;i<SongLibrary::addedSongs;++i) {
        u32 packed=fetch<u32>(bytes+0x188+4*i);
        songProgress[i]={(packed>>1)&7,packed>>4,packed&1};
    }
    songProgressSaved=true;
    return true;
}

unsigned GameData::copySave(u8* bytes) const {
    memcpy(bytes,save,sizeof save);
    if (!songProgressSaved) return sizeof save;
    memcpy(bytes+cartridgeSaveBytes,songSaveTag,sizeof songSaveTag);
    auto* extra=bytes+cartridgeSaveBytes+saveTagBytes;
    memcpy(extra,songProgress.data(),rb3ScoreBytes);
    memcpy(extra+rb3ScoreBytes,history.data(),sizeof history);
    memcpy(extra+rb3ScoreBytes+sizeof history,songProgress.data()+SongLibrary::addedSongs,unpluggedScoreBytes);
    return expandedSaveBytes;
}

void GameData::init(const u8* rom,const u8* previous) {
    image=rom;
    usa=rom[15]=='E';
    if(previous) memcpy(save,previous,sizeof save); else memset(save,255,sizeof save);
    for(int i=0;i<2;i++) {
        auto& c=i?aux:main;
        auto& p=ports[i];
        c.g=this; c.sub=i; c.mode=0x1f;
        int h=32+i*16;
        auto word=[&](int off){return fetch<u32>(image+h+off);};
        c.pc=word(4);
        c.r[12]=c.r[14]=c.pc;
        memcpy(ram+(word(8)&0x3fffff),image+word(0),word(12));
        p.data[0x300]=1;
        p.set16(0x304,i?1:0x820f);
        p.set16(0x204,0xe880);
        p.set16(0x184,0x101);
    }
    ports[0].data[0x247]=ports[1].data[0x241]=3;
    ports[1].set16(0x504,0x200);
    main.sys[0x908]=0x27e000a;
    memcpy(ram+0x3ffe00,rom,0x170);
    for(int i:{0x3ff800,0x3ffc00}) {
        store<u32>(ram+i,0x00000fc2);
        store<u32>(ram+i+4,0x00000fc2);
        memcpy(ram+i+8,rom+0x15e,2);
        memcpy(ram+i+10,rom+0x6c,2);
    }
    store<u16>(ram+0x3ffc40,1);
    store<u16>(ram+0x3ff850,0x5835);
    auto user=ram+0x3ffc80;
    user[0]=5; user[3]=user[4]=1; user[6]='B'; user[26]=1; user[100]=1;
    store<u16>(user+0x5e,255<<4);
    store<u16>(user+0x60,191<<4);
    user[0x62]=255; user[0x63]=191;
    touch=-1;
    sound::reset();
}

u8* GameData::ptr(bool sub,u32 a) {
    switch(a>>24) {
    case 0:case 1:return fast+(a&32767);
    case 2:
        if(!sub && (a&~16383u)==0x27e0000) return local+(a&16383);
        return ram+(a&0x3fffff);
    case 3:
        if(sub && (a>=0x3800000 || !ports[0].data[0x247])) return work+(a&65535);
        return shared+(a&32767);
    case 5:return palette+(a&2047);
    case 6:{
        auto page=pages[(a>>14)&1023];
        return page?page+(a&16383):nullptr;
    }
    case 7:return objects+(a&2047);
    default:return nullptr;
    }
}
u32 songTime(Task& c,u32 clock,bool judge) {
    return c.get(clock,4)-c.g->audioDelay-(judge?c.g->controlDelay:0);
}

u32 Task::get(u32 addr,int size) {
    int width=std::abs(size);
    u32 aligned=addr&-width;
    u32 v;
    if((addr>>24)==4) v=g->rd(*this,aligned);
    else {
        auto p=g->ptr(sub,aligned);
        if(!p) return 0;
        if(width==4) return ror(fetch<u32>(p),8*(addr&3));
        v=width==2?fetch<u16>(p):*p;
    }
    switch(size) {
    case -1:return s8(v);case -2:return s16(v);
    case 1:return u8(v);case 2:return u16(v);
    default:return v;
    }
}
void Task::put(u32 a,u32 v,int size) {
    a&=-size;
    if((a>>24)==4) {g->wr(*this,a,v,size);return;}
    if(auto p=g->ptr(sub,a)) memcpy(p,&v,size);
}

void GameData::mapVideo() {
    memset(pages,0,sizeof pages);
    u8* oldTextures[32];
    u8* oldColors[8];
    memcpy(oldTextures,textures,sizeof textures);
    memcpy(oldColors,colors,sizeof colors);
    memset(textures,0,sizeof textures);
    memset(colors,0,sizeof colors);
    constexpr int start[]={0,8,16,24,32,36,37,38,40,41};
    for(int i=0;i<9;i++) {
        u8 mode=ports[0].data[0x240+i+(i>=7)];
        if(!(mode&128))continue;
        int n=mode&7,k=(mode>>3)&3;
        int slot=(k&1)+(k&2)*2;
        u8 **dest=nullptr;
        int period=0;
        if(n==0) dest=pages+512+start[i];
        else if(i<=3) {
            if(n==1) {dest=pages+8*k;period=32;}
            if(n==2 && i<=1) {dest=pages+256+8*(k&1);period=16;}
            if(n==3) dest=textures+8*k;
            if(n==4 && i>=2) {dest=pages+(i==2?128:384);period=8;}
        } else if(i<=6) {
            if(n==1 || n==2) {
                dest=pages+(n==1?0:256)+(i==4?0:slot);
                period=n==1?32:16;
            }
            if(n==3) dest=colors+(i==4?0:slot);
        } else if(i==7 && n==1) {dest=pages+128;period=4;}
        else if(i==8 && n==1) {dest=pages+130;period=4;}
        else if(i==8 && n==2) {dest=pages+384;period=1;}
        if(!dest)continue;
        for(int j=0;j<(period?128:1);j+=period?period:1)
            for(int t=start[i];t<start[i+1];t++)dest[j+t-start[i]]=vram+(t<<14);
    }
    if(memcmp(oldTextures,textures,sizeof textures) || memcmp(oldColors,colors,sizeof colors))++writes;
}

void GameData::fifoStatus() {
    for(int i=0;i<2;i++) {
        auto& p=ports[i];
        auto& other=ports[!i];
        u16 status=p.half(0x184)&0xc404;
        status|=other.used==0?1:other.used==16?2:0;
        status|=p.used==0?256:p.used==16?512:0;
        p.set16(0x184,status);
    }
}
u32 GameData::rd(Task& c,u32 a) {
    auto& p=ports[c.sub];
    auto& other=ports[!c.sub];
    if(a==0x4100000) {
        if(p.used && (p.data[0x185]&128)) {
            p.last=p.fifo[p.cursor++&15];
            if(!--p.used && (other.data[0x184]&4)) other.signal(17);
            fifoStatus();
        }
        return p.last;
    }
    if(a==0x4100010) {
        if(!p.remaining)return 0;
        u32 v=p.sector>=0x80000000?0xfc2:songs?songs->read(p.sector):
              p.sector>=0x10000000?0xfc2:fetch<u32>(image+(p.sector&0xffffffc));
        p.sector+=4;
        if(!--p.remaining) {
            p.set(0x1a4,p.read(0x1a4)&~0x80800000u);
            if(p.data[0x1a1]&64)p.signal(19);
        }
        return v;
    }
    if(a>=0x4002000)return 0;
    int off=a&8191;
    if(off>=0x640 && off<0x6a4 && !c.sub)video::matrix(*this);
    if(off>=0x100 && off<0x110 && !(off&3))
        return p.timer[(off-256)/4]|(p.read(off)&0xffff0000);
    if(off==0x130)return ~keys&1023;
    if(off==0x136)return 0x3c|((~keys>>10)&3)|(touch<0?64:0);
    if(off==0x600 && !c.sub && swap && c.pc==audioAddress(0x02132e60)) c.left=0;
    if(off==0x600 && !c.sub) return (p.read(off)&0xc000fffe)|0x06000000|(swap?0x08000000:0);
    return p.read(off&~3)>>((off&3)*8);
}

void GameData::transfer(Task& c,int when) {
    auto& p=ports[c.sub];
    for(int i=0;i<4;i++) {
        int at=0xb0+i*12;
        u32 cfg=p.read(at+8);
        int trigger=(cfg>>(c.sub?28:27))&(c.sub?3:7);
        if(!(cfg>>31) || trigger!=when) continue;
        int size=cfg&(1<<26)?4:2;
        u32 src=p.read(at),dst=p.read(at+4);
        u32 count=cfg&(c.sub?(i==3?65535:16383):0x1fffff);
        auto delta=[&](int mode){return mode==1?-size:mode==2?0:size;};
        bool repeat=(cfg&(1<<25)) && when;
        if(!repeat)p.set(at+8,cfg&0x7fffffff);
        for(u32 j=0;j<count;j++) {
            c.put(dst,c.get(src,size),size);
            src+=delta(cfg>>23&3);
            dst+=delta(cfg>>21&3);
        }
        if(repeat) {
            p.set(at,src);
            if((cfg>>21&3)!=3)p.set(at+4,dst);
        }
        if(cfg&(1<<30))p.signal(8+i);
    }
}


// Only the 512-byte BLRP save device is present. Commands wrap within a 16-byte page.
static u8 backup(GameData& g,u8 byte) {
    auto& p=g.ports[1];
    u8 result=255;
    if(!g.backupIndex++) {
        g.backupCmd=byte;
        if(byte==6) g.backupStatus|=2;
        if(byte==4) g.backupStatus&=~2;
    } else if(g.backupCmd==5) result=0xf0|g.backupStatus;
    else if(g.backupIndex==2) g.backupPos=byte+((g.backupCmd&8)<<5);
    else if((g.backupCmd&7)==3) result=g.save[g.backupPos++&511];
    else if((g.backupCmd&7)==2 && (g.backupStatus&2)) {
        g.save[g.backupPos]=byte;
        g.backupPos=(g.backupPos&~15u)|((g.backupPos+1)&15);
        g.dirty=true;
    }
    if(!(p.data[0x1a0]&64)) {
        if((g.backupCmd&7)==2) g.backupStatus&=~2;
        g.backupIndex=0;
    }
    return result;
}
static u8 serial(GameData& g,u8 byte) {
    auto& p=g.ports[1];
    auto ctrl=p.half(0x1c0);
    u8 result=0;
    switch(ctrl>>8&3) {
    case 0: result=0x0d;break;
    case 1:
        if(!g.spiCount) {g.spiCommand=byte;g.spiAddress=0;}
        else if(g.spiCount<4)g.spiAddress=(g.spiAddress<<8)|byte;
        else if(g.spiCommand==3) {
            u32 a=g.spiAddress++&0x3ffff;
            if(a>=0x3fe00 && (a&255)<0x70) result=g.ram[0x3ffc80+(a&255)];
            if(a==0x20) result=0xc0;
            if(a==0x21) result=0x7f;
        }
        break;
    case 2:
        result=g.penData>>8;
        g.penData=(g.penData<<8)&65535;
        if(byte&128) {
            int ch=byte>>4&7;
            int v=ch==1?(g.touch<0?4095:(g.touch>>8)*16):ch==5?(g.touch<0?0:(g.touch&255)*16):0;
            g.penData=v<<3;
        }
    }
    g.spiCount=(ctrl&0x800)?g.spiCount+1:0;
    if(ctrl&0x4000)p.signal(23);
    return result;
}

void GameData::wr(Task& c,u32 a,u32 value,int size) {
    if(a>=0x4002000)return;
    auto& p=ports[c.sub];
    auto& other=ports[!c.sub];
    int off=a&8191,base=off&~3;
    if(off==0x214 || off==0x216) {
        u32 mask=(size==4?value:u16(value))<<((off&2)*8);
        p.set(0x214,p.read(0x214)&~mask);
        return;
    }
    u32 prev=p.read(base);
    memcpy(p.data+off,&value,size);
    u32 val=p.read(base);
    if(base==0x180) {
        p.set16(0x180,(prev&15)|(val&0x4f00));
        other.data[0x180]=(val>>8)&15;
        if((val&0x2000) && (other.data[0x181]&64))other.signal(16);
    } else if(base==0x184) {
        if(val&8) other.cursor=other.used=0;
        p.set16(0x184,val&0x8404);
        fifoStatus();
        if((val&4)&&!(prev&4)&&!other.used)p.signal(17);
        if((val&1024)&&!(prev&1024)&&p.used)p.signal(18);
    } else if(base==0x188) {
        if(other.used<16 && (p.data[0x185]&128)) {
            other.fifo[(other.cursor+other.used)&15]=value;
            if(!other.used++ && (other.data[0x185]&4))other.signal(18);
            fifoStatus();
        }
    } else if(base==0x1a4 && val>>31) {
        ++requests;
        p.sector=p.data[0x1a8]==0xb7?__builtin_bswap32(p.read(0x1a9)):0x80000000;
        int code=(val>>24)&7;
        p.remaining=code==7?1:code?64<<code:0;
        p.set(base,p.remaining?val|0x800000:val&0x7fffffff);
        if(p.remaining) transfer(c,c.sub?2:5);
    } else if(off==0x1a2) p.data[off]=backup(*this,value);
    else if(off==0x1c2 && c.sub)p.data[off]=serial(*this,value);
    else if(off==0x301 && c.sub) {c.halted=true;c.left=0;}
    else if(base>=0xb8 && base<=0xdc && (base-0xb8)%12==0 && val>>31) {
        transfer(c,0);if(!c.sub)transfer(c,7);
    } else if(base>=0x100 && base<0x110) {
        if((val&0x800000) && !(prev&0x800000)) {
            p.timer[(base-256)/4]=u16(val);
            p.ticks[(base-256)/4]=0;
        }
    } else if(!c.sub && base>=0x240 && base<=0x248) {
        other.data[0x241]=p.data[0x247];mapVideo();
    } else if(base==0x204 && !c.sub)other.set16(base,val);
    else if(!c.sub && base>=0x280 && base<=0x29c) {
        int mode=p.data[0x280]&3;
        s64 x=mode?fetch<s64>(p.data+0x290):s32(p.read(0x290));
        s64 y=mode==2?fetch<s64>(p.data+0x298):s32(p.read(0x298));
        s64 q=!y?(x<0?1:-1):(x==INT64_MIN && y==-1)?x:x/y;
        store<s64>(p.data+0x2a0,q);
        store<u64>(p.data+0x2a8,u64(x)-u64(q)*y);
        p.set16(0x280,mode|(!y?16384:0));
    } else if(!c.sub && base>=0x2b0 && base<=0x2bc) {
        u64 x=(p.data[0x2b0]&1)?fetch<u64>(p.data+0x2b8):p.read(0x2b8);
        u64 root=std::sqrt(double(x));
        if(root>=0x100000000ull || root*root>x)--root;
        p.set(0x2b4,root);
    } else if(c.sub && base>=0x400 && base<=0x504) sound::write(*this,off,size);
    else if(!c.sub && base>=0x400 && base<0x600)video::command(*this,base,val);
    else if(!c.sub && base==0x600)p.set(base,(prev&0xff02)|(val&0xc0000000));
    else if(base==4)p.set(base,(prev&0xffff0007)|(val&0xffb8));
}


constexpr u32 irqReturn=0xffff0100;
void GameData::run(Task& c,int units) {
    auto& p=ports[c.sub];
    c.left=units;
    while(c.left>0 && !failed) {
        if(c.pc==irqReturn) {
            c.multi(13,0x500f,true,false,true,true,false);
            c.restore(c.r[14]-4);
        }
        if(p.read(0x210)&p.read(0x214)) {
            c.halted=false;
            if((p.data[0x208]&1) && !(c.mode&128)) {
                c.psr[18]=c.status();
                c.setStatus(0x92,0xbf,false);
                c.r[14]=c.pc+4;
                c.multi(13,0x500f,false,true,false,true,false);
                c.r[14]=irqReturn;
                c.pc=c.get(c.sub?0x380fffc:0x27e3ffc,4);
                c.left-=20;
            }
        }
        if(c.halted)break;
        if(c.pc-0x203a000u<0x2600 && wireless())continue;
#ifdef BRICK_DUAL
        extern void nextBlockUS(Task&);
        if(usa)nextBlockUS(c); else
#endif
        nextBlock(c);
        c.left-=2;
    }
}
void GameData::scan(bool sub) {
    Port& p=ports[sub];
    int old=p.half(4),cmp=(old>>8)|((old&128)<<1);
    int bits=(line>=192 && line<262) | ((line==cmp)<<2);
    p.set(4,(line<<16)|(old&~7)|bits);
    if(line==192 && (old&8))p.signal(0);
    if(line==cmp && (old&32))p.signal(2);
    bool chained=false;
    for(int i=0;i<4;i++) {
        int at=0x100+4*i;
        int ctrl=p.data[at+2];
        if(!(ctrl&128)){chained=false;continue;}
        int shift=ctrl&3?4+2*(ctrl&3):0;
        p.ticks[i]+=(ctrl&4)?int(chained):2130;
        p.timer[i]+=p.ticks[i]>>shift;
        p.ticks[i]&=(1<<shift)-1;
        chained=p.timer[i]>=65536;
        if(chained) {
            p.timer[i]=p.half(at)+(p.timer[i]-65536)%(65536-p.half(at));
            if(ctrl&64)p.signal(3+i);
        }
    }
}
void overdrive(Task& c,bool start) {
    if(start)c.g->boosts=0;
    else ++c.g->boosts;
}

void songResult(Task& c) {
    auto& g=*c.g;
    static_assert(sizeof g.result==60);
    const u32 at=c.r[13]+32;
    for(unsigned i=0;i<sizeof g.result;i+=4)
        store(reinterpret_cast<u8*>(&g.result)+i,c.get(at+i,4));
}

void totalDisplay(Task& c) {
    // quickplayTotal returns the combined total in r0 and leaves the cartridge sum in r2.
    auto& g=*c.g;
    g.totalAddress=c.r[4]+0x6c;
    g.displayTotal=std::min(c.r[0],c.get(c.r[4]+0x70,4));
    g.originalTotal=std::min(c.r[2],g.displayTotal);
}

// Store only the last completed mixed setlist per venue. Nothing here awards
// studs or stars. The game settles the gig and writes the cartridge itself.
void GameData::rememberSetlist() {
    const auto* tour=ram+(dataAddress(0x2295a40)&0x3fffff);
    if(fetch<u32>(tour)!=tourLength || fetch<u32>(tour+0x78)!=tourLength)return;
    std::array<u32,3> ids{};
    bool mixed=false,official=false,original=false,own=false;
    for(unsigned i=0;i<tourLength;++i) {
        ids[i]=fetch<u32>(tour+20+4*i);
        unsigned slot=songs->songIndex(ids[i]);
        mixed|=slot<SongLibrary::maxAddedSongs;
        official|=slot<SongLibrary::official;
        original|=ids[i] && slot>=SongLibrary::maxAddedSongs;
        own|=slot>=SongLibrary::official && slot<SongLibrary::maxAddedSongs;
    }
    if(mixed) {
        importedGig=true;
        mixedFinished=official && original;
        if(!own) { // Custom songs never enter the shared .extra file.
            history[(tourLabel-49)/4]=ids;
            songProgressSaved=true;
        }
    }
    tourLabel=0;
}

void GameData::frame() {
    for(line=0;line<263 && !failed;line++) {
        scan(false);scan(true);
        if(line==192) {
            video::display(*this);
            swap=false;
            ports[0].data[0x67]&=127;
            transfer(main,1);transfer(aux,1);
        }
        run(main,2250);
        run(aux,800);
        for(auto& p:ports) {
            p.data[4]|=2;
            if(p.data[4]&16)p.signal(1);
        }
        if(line<192)transfer(main,2);
        run(main,380);
        run(aux,175);
        ticks+=2130;
        sound::mix(*this);
    }
    if(dirty && tourLabel && songs)rememberSetlist();
    ++frames;
}

