#include "internal.h"
#include "../../third_party/at3/at3_decoders.h"

namespace importer {
namespace {
using PCM = std::vector<int16_t>;
constexpr double pi=3.141592653589793;
constexpr int previewRate=32728;

// Kaiser-windowed sinc, 32 zero crossings at 97% of the output Nyquist rate.
struct Filter {
    int taps;
    std::vector<float> table;
    Filter(int in,int out,int phases) {
        double cutoff=.97*out/in, norm=0;
        taps=(int(ceil(32/cutoff))+1)&~1;
        for (int p=0;p<=phases;p++) {
            double weights[66];
            check(taps<=66);
            for (int i=0;i<taps;i++) {
                double t=i-taps/2+1-double(p)/phases;
                double x=pi*t*cutoff, w=2*t/taps;
                double b=20.25*std::max(0.,1-w*w), sum=1, term=1;
                for (int k=1;k<=24;k++) sum+=term*=b/(k*k);
                weights[i]=sum*(x?sin(x)/x:1);
                if (!p) norm+=weights[i];
            }
            for (int i=0;i<taps;i++) table.push_back(float(weights[i]/norm));
        }
    }
};

int16_t clipped(long v) { return int16_t(std::clamp(v,-32768L,32767L)); }

constexpr auto bad="The ATRAC file is damaged or has the wrong format.";
constexpr auto tooLong="The song exceeds the supported duration.";
struct Audio {
    size_t fmt,data;
    int samples,count;
};

Audio inspect(const Bytes& b,bool preview) {
    check(b.size()>=52 && get(b,0)==0x46464952 && get(b,4)==b.size()-8 && get(b,8)==0x45564157,bad);
    size_t fmt=0, data=0;
    u32 length=0;
    for (size_t pos=12;pos<b.size();) {
        u32 id=get(b,pos), size=get(b,pos+4);
        pos+=8;
        check(size<=b.size()-pos,bad);
        if (id==0x20746d66) {
            check(!fmt && size==(preview?52:32),bad);
            fmt=pos;
        } else if (id==0x61746164) {
            check(!data,bad);
            data=pos;
            length=size;
        }
        pos+=size+(size&1);
    }
    int block=preview?2048:192, frame=preview?2048:1024;
    check(fmt && data && length && !(length%block) && length<=3600000 &&
          get(b,fmt)==(preview?0x2fffe:0x10270) && get(b,fmt+4)==44100 &&
          get<uint16_t>(b,fmt+12)==block && (preview || !get<uint16_t>(b,fmt+24)),bad);
    int output=preview?previewRate:rate;
    int samples=length/block*frame;
    int count=int((u64(samples)*output+44099)/44100);
    check(count<=11000000,tooLong);
    return {fmt,data,samples,preview?std::min(count,16*output):count};
}

PCM decode(Bytes& b,Audio info,bool preview,Progress& progress) {
    auto [fmt,data,samples,count]=info;
    int block=preview?2048:192, frame=preview?2048:1024, channels=preview?2:1;
    std::unique_ptr<ATRAC3Context,decltype(&atrac3_free)> mono(
        preview?nullptr:atrac3_alloc(1,&block,b.data()+fmt+18,14),atrac3_free);
    std::unique_ptr<ATRAC3PContext,decltype(&atrac3p_free)> stereo(
        preview?atrac3p_alloc(2,&block):nullptr,atrac3p_free);
    check(mono || stereo,bad);
    static const Filter stem(44100,rate,1024), clip(44100,previewRate,1024);
    const auto& f=preview?clip:stem;
    int output=preview?previewRate:rate;
    PCM pcm(count*channels);
    float window[2][2048+128]={};
    int n=0;
    for (int at=0;at<samples && n<count;at+=frame) {
        if (!(at%65536)) running(progress);
        float* dest[]={window[0]+64,window[1]+64};
        auto packet=b.data()+data+at/frame*block;
        int size=0;
        int read=preview?atrac3p_decode_frame(stereo.get(),dest,&size,packet,block)
                        :atrac3_decode_frame(mono.get(),dest,&size,packet,block);
        check(read==block && size==frame,bad);
        for (int c=0;c<channels;c++) {
            if (!at) for (int j=1;j<=64;j++) dest[c][-j]=dest[c][j];
            if (at+frame==samples)
                for (int j=0;j<64;j++) dest[c][frame+j]=dest[c][frame-1-j];
        }
        while (n<count) {
            u64 time=u64(n)*44100;
            int start=int(time/output)-at-f.taps/2+1;
            if (start+f.taps>frame && at+frame<samples) break;
            int fraction=int(time%output)*1024;
            auto kernel=f.table.data()+fraction/output*f.taps;
            float alpha=float(fraction%output)/output;
            for (int c=0;c<channels;c++) {
                float a=0,beta=0;
                auto src=dest[c]+start;
                for (int j=0;j<f.taps;j++) {
                    a+=kernel[j]*src[j];
                    beta+=kernel[j+f.taps]*src[j];
                }
                // The standalone ATRAC3 IMDCT has opposite polarity to the reference decoder.
                float v=(a+alpha*(beta-a))*(preview?32768:-32768);
                check(std::isfinite(v),bad);
                pcm[n*channels+c]=clipped(lrintf(std::clamp(v,-32768.f,32767.f)));
            }
            n++;
        }
        for (int c=0;c<channels;c++) memcpy(window[c],window[c]+frame,64*sizeof(float));
    }
    return pcm;
}

int audible(const PCM& pcm) {
    constexpr int width=rate/10;
    std::vector<double> rms;
    double threshold=12;
    for (size_t i=0;i+width<=pcm.size();i+=width) {
        double energy=0;
        for (int j=0;j<width;j++) energy+=pcm[i+j]*pcm[i+j];
        rms.push_back(sqrt(energy/width));
        threshold=std::max(threshold,rms.back()*.002);
    }
    while (!rms.empty() && rms.back()<=threshold) rms.pop_back();
    return int(rms.size())*width;
}

PCM bass(const PCM& in) {
    static const Filter f(rate,rate/2,1);
    PCM out((in.size()+1)/2);
    int weights[66];
    for (int i=0;i<f.taps;i++) weights[i]=lrintf(f.table[i]*32768);
    for (int i=0;i<int(out.size());i++) {
        int64_t sum=16384;
        for (int j=0;j<f.taps;j++) {
            int pos=abs(i*2+j-f.taps/2+1);
            if (pos>=int(in.size())) pos=int(in.size())*2-pos-1;
            sum+=weights[j]*in[pos];
        }
        out[i]=clipped(long(sum>>15));
    }
    return out;
}

} // namespace

Bytes adx(const PCM& pcm,int hz,int channels) {
    check((channels==1 || channels==2) && hz>=8000 && hz<=65535 &&
          pcm.size()<=64000000 && !(pcm.size()%channels),"The audio format is invalid.");
    int samples=(int(pcm.size())/channels+31)&~31;
    Bytes out(40+samples/32*18*channels+18);
    auto be=[&](int at,int value) { out[at]=uint8_t(value>>8); out[at+1]=uint8_t(value); };
    be(0,0x8000); be(2,36); be(4,0x312); be(6,1024+channels);
    be(10,hz); be(12,samples>>16); be(14,samples); be(16,500); out[18]=4;
    memcpy(out.data()+34,"(c)CRI",6);
    double a=sqrt(2.)-cos(1000*pi/hz), b=sqrt(2.)-1;
    double pole=(a-sqrt(a*a-b*b))/b;
    int c1=lrintf(8192*pole), c2=lrintf(-4096*pole*pole);
    struct History { int last=0, older=0; } state[2];
    int at=40;
    for (int i=0;i<samples;i+=32) for (int ch=0;ch<channels;ch++,at+=18) {
        // Estimate the range on the original samples, then predict from reconstructed samples.
        int high=0, low=0;
        for (int pass=0;pass<2;pass++) {
            int scale=std::max({1,high/7,-low/8});
            if (pass) be(at,scale);
            History h=state[ch];
            for (int j=0;j<32;j++) {
                size_t index=(i+j)*channels+ch;
                int s=index<pcm.size()?pcm[index]:0;
                int64_t predictor=int64_t(c1)*h.last+int64_t(c2)*h.older;
                int delta=s+int(-predictor>>12);
                if (!pass) {
                    low=std::min(low,delta);
                    high=std::max(high,delta);
                } else {
                    int code=std::clamp((delta+(delta<0?-scale:scale)/2)/scale,-8,7);
                    out[at+2+j/2]|=(code&15)<<(j%2?0:4);
                    s=int(predictor>>12)+scale*code;
                }
                h={s,h.last};
            }
            if (pass || (!high && !low)) { state[ch]=h; break; }
        }
    }
    be(at,0x8001); be(at+2,14);
    return out;
}

int encode(std::array<Bytes,6>& input,int minimum,Assets& out,Progress& progress) {
    check(minimum<=11000000,tooLong);
    Audio info[6];
    for (int i=0;i<6;i++) {
        info[i]=inspect(input[i],i==5);
        input[i].resize(input[i].size()+64); // Decoder bit readers need zero padding.
    }
    auto part=[&](int i) { return decode(input[i],info[i],i==5,progress); };
    // All tracks must end together. Measure three first, then decode them again as needed.
    int end=minimum;
    for (int i=3;i>0;i--) end=std::max(end,audible(part(i))+rate/2);
    PCM fill=part(4);
    Bytes().swap(input[4]);
    end=std::max(end,audible(fill)+rate/2);
    for (int i=0;i<4;i++) {
        running(progress);
        PCM mixed=part(i);
        Bytes().swap(input[i]);
        if (!i) end=std::max(end,audible(mixed)+rate/2);
        check(end<=11000000,tooLong);
        mixed.resize(end);
        for (int j=0;j<end;j++) {
            int lift=j<int(fill.size())?fill[j]>>2:0;
            mixed[j]=clipped((mixed[j]+lift)*4/5);
        }
        out[i]=i==1?adx(bass(mixed),rate/2,1):adx(mixed,rate,1);
    }
    PCM().swap(fill);
    out[4]=adx(part(5),previewRate,2);
    return end;
}
}
