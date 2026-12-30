#include "sound.h"
#include "host.h"
#include "runtime.h"
#ifdef __ANDROID__
#include <aaudio/AAudio.h>
#include <android/log.h>
#elif defined(BRICK_WINDOWS)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>


namespace sound {
unsigned monoBlocks, stereoBlocks;
struct Stereo { s16 l, r; };
static constexpr u32 capacity = 8192;
static Stereo ring[capacity];
static std::atomic<u32> head, tail, shortages, missing, priming, callbacks;
static_assert(std::atomic<u32>::is_always_lock_free);
static u32 overflow;
static int peakL,peakR;
static std::string route;
std::string endpoint() {return route;}
#ifndef __ANDROID__
int deviceId() {return 0;}
#endif
#if defined(__ANDROID__) || defined(BRICK_WINDOWS)
static std::atomic<bool> disconnected;
static u32 burst, target, lastFaults, stable;
static bool started;

// Runs on the audio thread. Never wait here.
static void feed(Stereo* out,u32 frames) {
    const u32 read = tail.load(std::memory_order_relaxed);
    u32 n = std::min(frames,head.load(std::memory_order_acquire)-read);
    for (u32 i=0; i<n; ++i) out[i] = ring[(read+i) % capacity];
    tail.store(read+n,std::memory_order_release);
    u32 count = callbacks++;
    if (n < frames) {
        std::fill(out+n,out+frames,Stereo{});
        if (count<2) priming += frames-n;
        else {
            ++shortages;
            missing += frames-n;
        }
    }
}

// Only reset the consumer statistics here. A route change or pause must not
// discard unplayed PCM whose channel cursors have already advanced.
static void restartStatistics() {
    shortages = missing = priming = callbacks = 0;
    disconnected = started = false;
    peakL = peakR = lastFaults = stable = 0;
}

#ifdef __ANDROID__
static AAudioStream* stream;
int deviceId() {return stream?AAudioStream_getDeviceId(stream):0;}
int latencyMs() {
    int64_t position,ns;
    if(!started || !stream || disconnected ||
       AAudioStream_getTimestamp(stream,CLOCK_MONOTONIC,&position,&ns)!=AAUDIO_OK)return -1;
    timespec now;
    clock_gettime(CLOCK_MONOTONIC,&now);
    const auto elapsed=now.tv_sec*1000000000LL+now.tv_nsec-ns;
    const auto frames=AAudioStream_getFramesWritten(stream)-position+(head.load()-tail.load());
    return int((frames-elapsed*48/1000000)/48);
}

static aaudio_data_callback_result_t play(AAudioStream*, void*, void* dest, int32_t frames) {
    feed(static_cast<Stereo*>(dest),frames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static bool startOutput() { return AAudioStream_requestStart(stream)==AAUDIO_OK; }
static int xruns() { return AAudioStream_getXRunCount(stream); }

void close() {
    if (stream) {
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
        stream = nullptr;
    }
}

bool open() {
    close();
    restartStatistics();
    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return false;
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_EXCLUSIVE);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSampleRate(builder,48000);
    AAudioStreamBuilder_setChannelCount(builder,2);
    AAudioStreamBuilder_setDataCallback(builder,play,nullptr);
    AAudioStreamBuilder_setErrorCallback(builder,[](AAudioStream*,void*,aaudio_result_t){ disconnected=true; },nullptr);
    auto result = AAudioStreamBuilder_openStream(builder,&stream);
    if (result != AAUDIO_OK) {
        AAudioStreamBuilder_setSharingMode(builder,AAUDIO_SHARING_MODE_SHARED);
        result = AAudioStreamBuilder_openStream(builder,&stream);
    }
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK) return false;
    burst = AAudioStream_getFramesPerBurst(stream);
    if (burst == 0 || burst > 2048 || AAudioStream_getSampleRate(stream)!=48000 ||
        AAudioStream_getChannelCount(stream)!=2 || AAudioStream_getFormat(stream)!=AAUDIO_FORMAT_PCM_I16) {
        close(); return false;
    }
    target = std::max(384u,burst*2);
    int size = AAudioStream_setBufferSizeInFrames(stream,burst*2);
    if (size<0) size=AAudioStream_getBufferSizeInFrames(stream);
    __android_log_print(4,"BrickStage","AAudio 48k burst %u buffer %d exclusive %d retained %u",burst,size,
                        AAudioStream_getSharingMode(stream)==AAUDIO_SHARING_MODE_EXCLUSIVE,head.load()-tail.load());
    return true;
}

#else
static IMMDeviceEnumerator* devices;
static IAudioClient* client;
static IAudioRenderClient* output;
static IAudioClock* presentation;
static UINT64 frequency;
static std::atomic<u64> submitted;
int latencyMs() {
    UINT64 position,when;
    if(!started || !presentation || !frequency || disconnected ||
       FAILED(presentation->GetPosition(&position,&when)))return -1;
    auto frames=submitted.load()+(head.load()-tail.load());
    return int(double(frames)/48.-double(position)*1000./frequency);
}
static HANDLE wake;
static u32 bufferFrames;
static std::thread player;
static std::atomic<bool> playing;
static DWORD renderFlags;

static bool startOutput() { return SUCCEEDED(client->Start()); }
static int xruns() { return 0; }

void close() {
    playing=false;
    if (wake) SetEvent(wake);
    if (player.joinable()) player.join();
    if (client) client->Stop();
    if (presentation) presentation->Release();
    presentation=nullptr;
    if (output) output->Release();
    if (client) client->Release();
    if (devices) devices->Release();
    devices=nullptr;
    if (wake) CloseHandle(wake);
    output=nullptr; client=nullptr; wake=nullptr;
}

static bool push(u32 frames) {
    BYTE* out;
    if (!frames) return true;
    if (FAILED(output->GetBuffer(frames,&out))) return false;
    feed(reinterpret_cast<Stereo*>(out),frames);
    if(FAILED(output->ReleaseBuffer(frames,renderFlags)))return false;
    submitted+=frames;
    return true;
}

static std::string endpointId(IMMDevice* device) {
    LPWSTR id=nullptr;
    if(FAILED(device->GetId(&id)))return {};
    int length=WideCharToMultiByte(CP_UTF8,0,id,-1,nullptr,0,nullptr,nullptr);
    std::string name(length,0);
    if(length) {
        WideCharToMultiByte(CP_UTF8,0,id,-1,name.data(),length,nullptr,nullptr);
        name.pop_back();
    }
    CoTaskMemFree(id);
    return name;
}

bool outputChanged() {
    static ULONGLONG next;
    auto now=GetTickCount64();
    if(now<next)return false;
    next=now+1000;
    IMMDevice* device=nullptr;
    if(!devices || FAILED(devices->GetDefaultAudioEndpoint(eRender,eConsole,&device)))return false;
    auto id=endpointId(device);
    device->Release();
    return !id.empty() && id!=route;
}

// ponytail: shared mode with the engine's usual 10 ms period. IAudioClient3 can go lower if notes feel late.
bool open() {
    close();
    restartStatistics();
    IMMDevice* device=nullptr;
    WAVEFORMATEX format{WAVE_FORMAT_PCM,2,48000,48000*sizeof(Stereo),sizeof(Stereo),16,0};
    REFERENCE_TIME period=0;
    const bool ready=
        SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))) &&
        SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender,eConsole,&device)) &&
        SUCCEEDED(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(&client))) &&
        SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,0,0,&format,nullptr)) &&
        SUCCEEDED(client->GetDevicePeriod(&period,nullptr)) &&
        SUCCEEDED(client->GetBufferSize(&bufferFrames)) &&
        SUCCEEDED(client->GetService(IID_PPV_ARGS(&output))) &&
        (wake=CreateEventW(nullptr,false,false,nullptr)) && SUCCEEDED(client->SetEventHandle(wake));
    if(ready)route=endpointId(device);
    if (device) device->Release();
    if (!ready) { close(); return false; }
    submitted=frequency=0;
    if(SUCCEEDED(client->GetService(IID_PPV_ARGS(&presentation))))presentation->GetFrequency(&frequency);
    burst=period*48/10000;
    target=std::max(384u,burst*2);
    wchar_t silent[2]{};
    renderFlags=GetEnvironmentVariableW(L"BRICK_TEST_SILENT",silent,2)==1 && silent[0]=='1'
        ? AUDCLNT_BUFFERFLAGS_SILENT : 0;
    INFO("WASAPI 48k period %u buffer %u retained %u%s",burst,bufferFrames,head.load()-tail.load(),renderFlags?" silent":"");
    playing=true;
    player=std::thread([] {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);
        // Windows signals this once per period after Start.
        while (WaitForSingleObject(wake,INFINITE)==WAIT_OBJECT_0 && playing) {
            u32 queued;
            if (FAILED(client->GetCurrentPadding(&queued)) || !push(bufferFrames-queued)) {
                disconnected=true;
                return;
            }
        }
    });
    return true;
}
#endif

// Pace production against frames actually requested by the device. Never wait inside the callback.
bool pace() {
    if (disconnected) return open();
    const u32 write = head.load();
    if (!started && write-tail.load() >= target) {
        if (!startOutput()) return false;
        started = true;
    }
    u32 faults = shortages.load();
    if (faults != lastFaults) {
        target = std::min(target+burst,std::max(1440u,burst*3));
        lastFaults = faults;
        stable = 0;
    } else if (++stable==600) {
        target=std::max(target-burst,std::max(384u,burst*2));
        stable=0;
    }
    auto deadline = std::chrono::steady_clock::now()+std::chrono::milliseconds(500);
    while (write-tail.load() > target) {
        if (disconnected || std::chrono::steady_clock::now() > deadline) return open();
        std::this_thread::sleep_for(std::chrono::microseconds(350));
    }
    return true;
}

void report() {
    INFO("audio frames %u queued %u target %u prime %u starved %u missing %u overflow %u xruns %d peak %d/%d ADX mono %u stereo %u",
        head.load(),head.load()-tail.load(),target,priming.load(),shortages.load(),missing.load(),overflow,
        xruns(),peakL,peakR,monoBlocks,stereoBlocks);
    peakL = peakR = 0;
}


#else
int latencyMs() {return -1;}
bool drain() {
    bool signal=peakL && peakR;
    peakL=peakR=0;
    tail=head.load();
    return signal && !overflow;
}
#endif
static constexpr u32 clockHz=33513982;
static u64 fraction;
struct Voice {
    u32 phase;
    int pos,previous,current,index,loopIndex,loopValue;
    unsigned noise;
    bool active;
};
static Voice voices[16];
static bool preview,discard,muted;
// The cartridge's mixer cursors belong to its GameData. The callback and queue stay live.
struct Snapshot {
    Voice channels[16];
    u64 phase;
    unsigned mono,stereo;
    void save() {
        std::copy_n(voices,16,channels);
        phase=fraction; mono=monoBlocks; stereo=stereoBlocks;
    }
    void restore() const {
        std::copy_n(channels,16,voices);
        fraction=phase; monoBlocks=mono; stereoBlocks=stereo;
    }
};
static Snapshot original,loop;
void beginPreview() {
    original.save();
    preview=discard=true;
}
void checkpoint() {loop.save();}
void rewindPreview(bool mute) {
    loop.restore();
    discard=false;
    muted=mute;
}
void endPreview() {
    original.restore();
    preview=discard=muted=false;
}

void reset() {
    for(auto& voice:voices) voice={};
    if(!preview)head=tail=overflow=0;
    monoBlocks=stereoBlocks=0;
    fraction=0;
}

void write(GameData& g,int at,int size) {
    if(at>=0x500 || (at&15)>3 || (at&15)+size<=3) return;
    auto& voice=voices[(at-0x400)/16];
    if(!(g.ports[1].data[at|3]&128)) voice.active=false;
    else if(!voice.active) {
        voice={};
        voice.noise=32767;
        voice.pos=-1;
        voice.active=true;
    }
}

static int sample(GameData& g,int i,u32 flags) {
    auto& v=voices[i];
    auto& p=g.ports[1];
    int port=0x400+i*16;
    u32 format=(flags>>29)&3;
    u32 unit=(65536-p.half(port+8))*48000u;
    u64 phase=u64(v.phase)+clockHz/2;
    while(phase>=unit) {
        phase-=unit;
        v.previous=v.current;
        ++v.pos;
        if(format==3) {
            if(i>=14) {
                v.current=(v.noise&1)?-32767:32767;
                v.noise=(v.noise>>1)^((v.noise&1)?0x6000:0);
            } else v.current=((v.pos&7)<(7-int((flags>>24)&7)))?-32767:32767;
            continue;
        }
        int samples=4>>(format&1);
        if(format==2)samples=8;
        int loop=p.half(port+10)*samples;
        int end=loop+(p.read(port+12)&0x3fffff)*samples;
        if(v.pos>=end) {
            if((flags>>27&3)!=1 || end==loop) {
                p.data[port+3]&=127;
                v.active=false;
                return 0;
            }
            v.pos=loop;
            if(format==2 && loop>=8) {
                v.current=v.loopValue;
                v.index=v.loopIndex;
                continue;
            }
        }
        u32 base=p.read(port+4)&0x3ffffc;
        auto ptr=[&](unsigned off){return g.ram+((base+off)&0x3fffff);};
        if(format==0) v.current=s8(*ptr(v.pos))*256;
        else if(format==1) v.current=fetch<s16>(ptr(v.pos*2));
        else if(!v.pos) {
            v.current=fetch<s16>(ptr(0));
            v.index=std::min(88,*ptr(2)&127);
        } else if(v.pos>=8) {
            constexpr int steps[]={7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,
                45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,
                279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,
                1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,
                5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,
                18500,20350,22385,24623,27086,29794,32767};
            constexpr int adjust[]={-1,-1,-1,-1,2,4,6,8};
            int code=(*ptr(v.pos/2)>>(4*(v.pos&1)))&15;
            int step=steps[v.index];
            int delta=step/8+(code&1?step/4:0)+(code&2?step/2:0)+(code&4?step:0);
            v.current=std::clamp(v.current+(code&8?-delta:delta),-32767,32767);
            v.index=std::clamp(v.index+adjust[code&7],0,88);
            if(v.pos==loop) {v.loopIndex=v.index;v.loopValue=v.current;}
        }
    }
    v.phase=phase;
    return v.previous+s64(v.current-v.previous)*v.phase/unit;
}

void mix(GameData& g) {
    auto& p=g.ports[1];
    auto full=[](int x){return x==127?128:x;};
    int master=(p.half(0x500)&32768)?full(p.data[0x500]&127):0;
    fraction+=2130ull*48000;
    u32 write=head.load(std::memory_order_relaxed);
    u32 limit=tail.load(std::memory_order_acquire)+capacity;
    while(fraction>=clockHz) {
        fraction-=clockHz;
        s64 l=0,r=0;
        for(int i=0;i<16;i++) if(voices[i].active) {
            u32 flags=p.read(0x400+i*16);
            int pan=full(flags>>16&127);
            constexpr int gains[]={16,8,4,1};
            s64 level=s64(sample(g,i,flags))*full(flags&127)*gains[(flags>>8)&3];
            l+=level*(128-pan);r+=level*pan;
        }
        auto out=[&](s64 v)->s16 {return std::clamp<s64>(v*master>>25,-32768,32767);};
        if(discard)continue;
        if(write==limit){++overflow;continue;}
        auto value=muted?Stereo{}:Stereo{out(l),out(r)};
        peakL=std::max(peakL,std::abs(int(value.l)));
        peakR=std::max(peakR,std::abs(int(value.r)));
        ring[write++%capacity]=value;
    }
    head.store(write,std::memory_order_release);
}
}


int host::samples(const int16_t* data,int frames) {
    using namespace sound;
    auto at=head.load(std::memory_order_relaxed);
    int n=std::min(frames,int(capacity-(at-tail.load(std::memory_order_acquire))));
    for (int i=0;i<n;i++) ring[(at+i)%capacity]={data[i],data[i]};
    head.store(at+n,std::memory_order_release);
    return n;
}
