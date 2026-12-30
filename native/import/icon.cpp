#include "internal.h"
#include <zlib.h>

namespace importer {
Bytes icon(const Bytes& png) {
    constexpr auto bad="An Unplugged disc icon is damaged.";
    auto be=[&](size_t at){ return __builtin_bswap32(get(png,at)); };
    check(png.size()>=33 && !memcmp(png.data(),"\x89PNG\r\n\x1a\n",8) &&
          be(8)==13 && be(12)==0x49484452 && be(16)==144 && be(20)==80 &&
          be(24)==0x08020000 && !png[28],bad);
    Bytes compressed;
    for (size_t pos=8;;) {
        u32 n=be(pos), type=be(pos+4);
        check(pos+12+n<=png.size() && crc32(0,png.data()+pos+4,n+4)==be(pos+8+n),bad);
        if (type==0x49454e44) break;
        if (type==0x49444154) compressed.insert(compressed.end(),png.begin()+pos+8,png.begin()+pos+8+n);
        pos+=12+n;
    }
    constexpr int stride=433;
    Bytes pixels(80*stride);
    uLongf size=pixels.size();
    check(uncompress(pixels.data(),&size,compressed.data(),compressed.size())==Z_OK && size==pixels.size(),bad);
    for (int y=0;y<80;y++) {
        auto line=pixels.data()+stride*y;
        check(*line<=4,bad);
        for (int x=1;x<stride;x++) {
            int a=x>3?line[x-3]:0, b=y?line[x-stride]:0, c=y && x>3?line[x-stride-3]:0;
            int da=abs(b-c), db=abs(a-c), dc=abs(a+b-2*c);
            int paeth=da<=db && da<=dc?a:db<=dc?b:c;
            int pred[]={0,a,b,(a+b)/2,paeth};
            line[x]+=pred[*line];
        }
    }
    // Match Pillow's separable Lanczos-3 pass with 22-bit fixed-point weights.
    struct Kernel { int first,last,weight[6]; } kernels[64];
    auto sinc=[](double x) { x*=3.141592653589793; return x?sin(x)/x:1.; };
    for (int i=0;i<64;i++) {
        auto& k=kernels[i];
        double center=(i+.5)*50/64, weights[6], sum=0;
        k.first=std::max(0,int(center-2.5));
        k.last=std::min(50,int(center+3.5));
        for (int j=k.first;j<k.last;j++) {
            double d=j+.5-center;
            sum+=weights[j-k.first]=sinc(d)*sinc(d/3);
        }
        for (int j=0;j<k.last-k.first;j++) k.weight[j]=int(round(weights[j]*(1<<22)/sum));
    }
    auto sample=[&](int index,const uint8_t* src,int step) {
        auto& k=kernels[index];
        int sum=1<<21;
        for (int j=k.first;j<k.last;j++) sum+=k.weight[j-k.first]*src[step*j];
        return std::clamp(sum>>22,0,255);
    };
    Bytes rows(50*192), result;
    for (int y=0;y<50;y++) for (int x=0;x<64;x++) for (int c=0;c<3;c++)
        rows[y*192+3*x+c]=sample(x,pixels.data()+stride*(9+y)+10+c,3);
    for (int y=0;y<64;y++) for (int x=0;x<64;x++) {
        int rgb=0;
        for (int c=0;c<3;c++) rgb|=(sample(y,rows.data()+3*x+c,192)>>3)<<(5*c);
        result.push_back(uint8_t(rgb));
        result.push_back(uint8_t(rgb>>8));
    }
    return result;
}
}
