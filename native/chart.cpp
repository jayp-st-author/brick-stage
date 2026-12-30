#include "chart.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <iterator>
#include <string_view>

namespace chart {
using namespace std;
bool hex(const string& s,size_t n) {
    return s.size()==n && s.find_first_not_of("0123456789abcdef")==string::npos;
}

u16string utf16(const string& s) {
    u16string out;
    for (size_t i=0;i<s.size();) {
        unsigned x=uint8_t(s[i++]);
        if (x>=128) {
            if (x<194 || x>244) return {};
            int n=x<224?1:x<240?2:3;
            x&=63>>n;
            for (int j=0;j<n;j++) {
                if (i==s.size() || (s[i]&192)!=128) return {};
                x=x*64+(s[i++]&63);
            }
            if ((n==2 && x<2048) || (n==3 && x<65536) || x>0x10ffff ||
                (x>=0xd800 && x<=0xdfff)) return {};
        }
        if (x<32 || (x>=127 && x<160)) return {};
        if (x>=65536) {
            x-=65536;
            out+=char16_t(0xd800+(x>>10));
            x=0xdc00+(x&1023);
        }
        out+=char16_t(x);
    }
    return out;
}
string utf8(const u16string& s) {
    string out;
    for (size_t i=0;i<s.size();i++) {
        unsigned x=s[i];
        if (x>=0xd800 && x<=0xdfff) {
            if (x>=0xdc00 || ++i>=s.size() || (s[i]&0xfc00)!=0xdc00) return {};
            x=65536+(x-0xd800)*1024+(s[i]&1023);
        }
        if (x<128) out+=char(x);
        else {
            int n=x<2048?1:x<65536?2:3;
            out+=char((256-(64>>(n-1)))|(x>>(6*n)));
            while (n) out+=char(128|((x>>(6*--n))&63));
        }
    }
    return out;
}

bool valid(const Details& s) {
    auto label=[](const string& v) { auto u=utf16(v); return !u.empty() && u.size()<=63; };
    return hex(s.id,16) && (s.base.empty() || (hex(s.base,8) && s.license=="none")) &&
        label(s.title) && label(s.artist) && !utf16(s.charter).empty() && !utf16(s.source).empty() &&
        s.year>=1900 && s.year<=2099 && unsigned(s.genre)<=10 && unsigned(s.tier)<=4 &&
        unsigned(s.start)<4 && s.length>0 && s.length<=600000 &&
        find(begin(licenses),end(licenses),s.license)!=end(licenses);
}

namespace {
int number(string_view s) {
    int x;
    if (s.empty() || s.front()<'0' || s.front()>'9') return -1;
    auto result=from_chars(s.data(),s.data()+s.size(),x);
    return result.ec==errc() && result.ptr==s.data()+s.size()?x:-1;
}
int instrument(string_view s) { return find(begin(names),end(names),s)-begin(names); }

int first(const Song& s,int p,int d) {
    for (auto e:s.tracks[p*4+d]) if (e.lanes) return e.ms;
    return INT32_MAX;
}
bool starts(const Song& s,int p,int d) {
    int ms=first(s,p,d);
    if (ms==INT32_MAX) return false;
    for (int i=0;i<4;i++) if (first(s,i,d)<ms) return false;
    return true;
}
bool shared(const Song& s) {
    if (s.license!="own" && s.source=="-") return false;
    if (s.base.empty()) return missing(s).empty();
    return any_of(s.tracks.begin(),s.tracks.end(),[](auto& v){return !v.empty();});
}
bool check(const Song& s,bool resolved=false) {
    if (!valid(s) || s.beats.size()>4000 || (!resolved && !s.base.empty() && !s.beats.empty())) return false;
    int last=-1;
    for (auto b:s.beats) {
        if (b.ms<=last || b.ms>(resolved?600000:s.length)) return false;
        last=b.ms;
    }
    for (auto& v:s.tracks) {
        if (!is_sorted(v.begin(),v.end())) return false;
        int counts[2]={},ends[2]={-1,-1},drop[2]={-2,-2};
        for (auto e:v) {
            bool phrase=!e.lanes;
            int limit=phrase?500:4000;
            if (e.remove) {
                if (resolved || s.base.empty() || e.lanes!=int(!phrase) || e.ms<=drop[phrase]+1 ||
                    e.duration<e.ms || e.duration>=limit) return false;
                drop[phrase]=e.duration;
                continue;
            }
            if (e.ms<=ends[phrase] || e.ms>s.length || unsigned(e.lanes)>15 || e.duration<0 ||
                (phrase?(e.duration<=e.ms || e.duration>s.length):e.duration>s.length-e.ms) ||
                ++counts[phrase]>limit) return false;
            ends[phrase]=phrase?e.duration-1:e.ms;
        }
    }
    return true;
}
}
void chooseStart(Song& s) {
    int best=-1;
    for (int i=0,p=unsigned(s.start)<4?s.start:0;i<4;i++,p=(p+1)%4) {
        int n=0;
        for (int d=0;d<4;d++) n+=starts(s,p,d);
        if (n>best) {s.start=p;best=n;}
    }
}
string missing(const Song& s) {
    if (s.beats.size()<2) return "Add at least two beats.";
    if (unsigned(s.start)>=4) return "Choose a starting part.";
    const char* ranks[]={"Easy","Medium","Hard","Expert"};
    for (int d=0;d<4;d++) if (!starts(s,s.start,d))
        return string("Make ")+names[s.start]+" play first on "+ranks[d]+".";
    return {};
}
bool readDraft(const string& input,Song& out) {
    if (input.size()>maxText || input.empty() || input.back()!='\n') return false;
    string_view rest=input;
    auto line=[&]() {
        size_t i=rest.find('\n');
        auto row=rest.substr(0,i);
        rest.remove_prefix(i+1);
        return row;
    };
    auto field=[&](string_view key) {
        auto row=line();
        return row.substr(0,key.size())==key?row.substr(key.size()):string_view{};
    };
    if (line()!="BRICKCHART 1") return false;
    Song s;
    s.id=field("id ");
    if (rest.substr(0,5)=="base ") {
        s.base=field("base ");
        if (!hex(s.base,8)) return false;
    }
    s.title=field("title ");
    s.artist=field("artist ");
    s.charter=field("charter ");
    s.year=number(field("year "));
    s.genre=number(field("genre "));
    s.tier=number(field("tier "));
    s.start=instrument(field("start "));
    s.length=number(field("length "));
    s.license=field("license ");
    s.source=field("source ");
    if (!valid(s)) return false;
    int previous=-1;
    while (!rest.empty()) {
        auto row=line();
        auto take=[&]() {
            auto i=row.find(' ');
            if (i==row.npos) return string_view{};
            auto token=row.substr(0,i);
            row.remove_prefix(i+1);
            return token;
        };
        auto tag=take();
        if (tag=="beat") {
            int time=number(take()),bar=number(row);
            if (previous!=-1 || unsigned(bar)>1 || s.beats.size()>=4000) return false;
            s.beats.push_back({time,bool(bar)});
            continue;
        }
        bool remove=false;
        if (!s.base.empty()) {
            if (tag.empty() || (tag[0]!='+' && tag[0]!='-')) return false;
            remove=tag[0]=='-';
            tag.remove_prefix(1);
        }
        if (tag!="note" && tag!="phrase") return false;
        int p=instrument(take()),d=number(take()),time=number(take());
        if (p>=4 || unsigned(d)>=4 || p*4+d<previous) return false;
        int lane=tag=="note"?(remove?1:number(take())):0;
        if (tag=="note" && lane<=0) return false;
        auto& v=s.tracks[previous=p*4+d];
        if (v.size()>=9000) return false;
        Event e{time,lane,number(row),remove};
        if (!v.empty() && (v.back().group()>e.group() ||
            (v.back().group()==e.group() && v.back().ms>time))) return false;
        v.push_back(e);
    }
    for (auto& v:s.tracks) sort(v.begin(),v.end());
    if (!check(s)) return false;
    out=std::move(s);
    return true;
}
bool read(const string& input,Song& out) {
    Song s;
    if (!readDraft(input,s) || !shared(s)) return false;
    out=std::move(s);
    return true;
}
string write(const Song& s) {return shared(s)?writeDraft(s):string{};}
string writeDraft(const Song& s) {
    if (!check(s)) return {};
    string t="BRICKCHART 1\nid "+s.id+"\n";
    if (!s.base.empty()) t+="base "+s.base+"\n";
    t+="title "+s.title+"\nartist "+s.artist+"\ncharter "+s.charter+"\nyear "+to_string(s.year)+
        "\ngenre "+to_string(s.genre)+"\ntier "+to_string(s.tier)+"\nstart "+names[s.start]+
        "\nlength "+to_string(s.length)+"\nlicense "+s.license+"\nsource "+s.source+"\n";
    for (auto b:s.beats) t+="beat "+to_string(b.ms)+(b.bar?" 1\n":" 0\n");
    for (int i=0;i<16;i++) for (auto e:s.tracks[i]) {
        if (!s.base.empty()) t+=e.remove?'-':'+';
        t+=e.lanes?"note ":"phrase ";
        t+=names[i/4]+string(" ")+to_string(i%4)+" "+to_string(e.ms)+" ";
        if (e.lanes && !e.remove) t+=to_string(e.lanes)+" ";
        t+=to_string(e.duration)+"\n";
    }
    return t.size()<=maxText?t:string{};
}

bool changes(const Song& a,const Song& b,Song& out) {
    if (!check(b,true) || !hex(a.base,8) || a.length!=b.length || a.base!=b.base || a.beats.size()!=b.beats.size()) return false;
    for (size_t i=0;i<a.beats.size();i++)
        if (a.beats[i].ms!=b.beats[i].ms || a.beats[i].bar!=b.beats[i].bar) return false;
    Song patch;
    static_cast<Details&>(patch)=b;
    for (int i=0;i<16;i++) {
        auto& x=a.tracks[i]; auto& y=b.tracks[i]; auto& v=patch.tracks[i];
        int index[2]={},last[2]={-1,-1};
        for (auto e:x) {
            int type=!e.lanes,n=index[type]++;
            if (binary_search(y.begin(),y.end(),e)) continue;
            int& prev=last[type];
            if (prev>=0 && v[prev].duration+1==n) v[prev].duration=n;
            else {
                prev=int(v.size());
                v.push_back({n,int(!type),n,true});
            }
        }
        set_difference(y.begin(),y.end(),x.begin(),x.end(),back_inserter(v));
        sort(v.begin(),v.end());
    }
    if (!check(patch)) return false;
    out=std::move(patch);
    return true;
}
bool apply(const Song& a,const Song& patch,Song& out) {
    if (a.base.empty() || a.base!=patch.base || a.length!=patch.length || !check(patch)) return false;
    Song b=patch;
    if (b.source=="-") b.source=a.source;
    b.beats=a.beats;
    for (int i=0;i<16;i++) {
        auto& x=a.tracks[i]; auto& y=b.tracks[i];
        vector<bool> drop[2];
        for (auto e:x) drop[!e.lanes].push_back(false);
        y.clear();
        for (auto e:patch.tracks[i]) {
            if (!e.remove) {
                if (binary_search(x.begin(),x.end(),e)) return false;
                y.push_back(e);
                continue;
            }
            auto& mask=drop[!e.lanes];
            if (size_t(e.duration)>=mask.size()) return false;
            fill(mask.begin()+e.ms,mask.begin()+e.duration+1,true);
        }
        int index[2]={};
        for (auto e:x) if (!drop[!e.lanes][index[!e.lanes]++]) y.push_back(e);
        sort(y.begin(),y.end());
    }
    if (!check(b,true)) return false;
    out=std::move(b);
    return true;
}

namespace {
uint32_t word(const Bytes& b,int pos) {
    uint32_t x;
    memcpy(&x,b.data()+pos,4);
    return x;
}
bool table(const Bytes& b,int pos,int stride,int& offset,int& count) {
    if (pos<8 || pos+4>int(b.size())-4) return false;
    unsigned x=word(b,pos);
    offset=pos+int16_t(x)*16+int((x>>16)&15);
    count=x>>20;
    return offset>=8 && offset+count*stride<=int(b.size())-4;
}
void put(Bytes& b,unsigned x) {
    for (int i=0;i<4;i++) b.push_back(x>>(8*i));
}
void set(Bytes& b,int pos,unsigned x) { memcpy(b.data()+pos,&x,4); }
unsigned link(int at,int to,int n) {
    int delta=to-at;
    return uint16_t(delta>>4)|((delta&15)<<16)|(unsigned(n)<<20);
}
void finish(Bytes& b,unsigned tag) {
    set(b,0,tag);
    set(b,4,b.size()-8);
    put(b,tag);
}
}
bool decode(const Resources& files,Song& out) {
    Song s;
    static_cast<Details&>(s)=out;
    for (int i=0;i<6;i++) {
        auto& b=files[i];
        unsigned tag=i<4?0xdc06f989:i==4?0x23b27427:0x728aedbd;
        if (b.size()<20 || b.size()>maxText || word(b,0)!=tag ||
            word(b,4)!=b.size()-12 || word(b,b.size()-4)!=tag) return false;
    }
    auto& timing=files[4];
    int offset,count;
    if (!table(files[5],8,12,offset,count)) return false;
    if (!s.length && count==5 && word(files[5],offset+56)==1) {
        auto last=word(files[5],offset+48);
        if (last>599976) return false;
        s.length=int(last)+24;
    }
    if (!table(timing,8,8,offset,count) ||
        (offset!=16 && offset!=20) || count>4000 || timing[offset-4]>=4) return false;
    bool rb3=offset==16;
    if (s.id.empty() && s.source=="-") s.source=rb3?"Rock Band 3":"Rock Band Unplugged";
    s.start=timing[offset-4]^1;
    for (int i=0;i<count;i++) {
        int ms=word(timing,offset+8*i),bar=word(timing,offset+8*i+4);
        if (unsigned(ms)>600000 || (i && ms<=s.beats.back().ms) || unsigned(bar)>1) return false;
        s.beats.push_back({ms,bool(bar)});
    }
    for (int d=0;d<4;d++) {
        auto& b=files[d];
        int anchor,n;
        if (!table(b,8+d*4,64,anchor,n) || n!=1) return false;
        for (int p=0;p<4;p++) {
            if (!table(b,anchor+16*p+12,12,offset,count) || count>4000) return false;
            auto& v=s.tracks[4*p+d];
            int begin=-1,last=-1,phrases=0;
            for (int i=0;i<count;i++) {
                int at=offset+i*12,ms=word(b,at),hold=word(b,at+4),lane=b[at+10],style=b[at+8];
                if (rb3) hold&=65535;
                if (ms<=last || ms>600000 || unsigned(hold)>600000-ms || !lane || lane>15 ||
                    (style && style!=128 && style!=132)) return false;
                last=ms;
                v.push_back({ms,lane,hold});
                if (style && begin<0) begin=ms;
                if (style && (style==132 || i+1==count || !b[at+20])) {
                    if (++phrases>500) return false;
                    v.push_back({begin,0,max(begin+1,ms)});
                    begin=-1;
                }
            }
            sort(v.begin(),v.end());
        }
    }
    if (!s.length && !s.beats.empty()) s.length=s.beats.back().ms;
    chooseStart(s);
    out=std::move(s);
    return true;
}

bool encode(const Song& s,Resources& out) {
    if (s.length<1 || s.length>600000 || !missing(s).empty() || s.beats.size()>4000) return false;
    Resources result;
    auto& t=result[4];
    vector<int> beats,bars;
    for (auto b:s.beats) {
        if (unsigned(b.ms)>600000 || (!beats.empty() && b.ms<=beats.back())) return false;
        beats.push_back(b.ms);
        if (b.bar) bars.push_back(b.ms);
    }
    t.resize(8);
    put(t,link(8,20,beats.size()));
    put(t,link(12,20+8*beats.size(),1));
    put(t,s.start^1);
    for (auto b:s.beats) { put(t,b.ms); put(t,b.bar); }
    Bytes leaves;
    int start=t.size()+66;
    for (int mask=1;mask<16;mask++) if (mask&(mask-1)) {
        put(t,link(t.size(),start+leaves.size(),__builtin_popcount(mask)));
        t.push_back(mask);
        t.push_back(0);
        for (int bit=1;bit<=8;bit*=2) if (mask&bit) {
            put(leaves,0);
            leaves.push_back(bit);
            leaves.push_back(0);
        }
    }
    t.insert(t.end(),leaves.begin(),leaves.end());
    while (t.size()%4) t.push_back(0);
    finish(t,0x23b27427);
    auto& events=result[5];
    events.resize(8);
    put(events,link(8,16,5));
    put(events,0);
    int lead[]={s.length,400,400,180,24},action[]={7,0,3,2,1};
    for (int i=0;i<5;i++) {
        put(events,max(0,s.length-lead[i]));
        put(events,0);
        put(events,action[i]);
    }
    finish(events,0x728aedbd);
    for (int d=0;d<4;d++) {
        auto& b=result[d];
        b.resize(24);
        struct Record { int at,count,score,measures; } records[5]={};
        for (int p=0;p<5;p++) {
            auto& track=s.tracks[4*(p==4?2:p)+d];
            auto& r=records[p];
            r.at=b.size();
            vector<Event> phrases;
            int last=-1,bar=-1;
            for (auto e:track) {
                if (e.remove || unsigned(e.ms)>600000 || unsigned(e.lanes)>15 || e.duration<0) return false;
                if (!e.lanes) {
                    if (e.duration<=e.ms || e.duration>600000 || phrases.size()>=500 ||
                        (!phrases.empty() && phrases.back().duration>e.ms)) return false;
                    phrases.push_back(e);
                    continue;
                }
                if (e.ms<=last || e.duration>600000-e.ms || ++r.count>4000) return false;
                last=e.ms;
                int units=1+int(upper_bound(beats.begin(),beats.end(),e.ms+e.duration)-
                                upper_bound(beats.begin(),beats.end(),e.ms));
                if (units>255) return false;
                r.score+=units;
                int measure=upper_bound(bars.begin(),bars.end(),e.ms)-bars.begin();
                if (measure!=bar) ++r.measures;
                bar=measure;
                put(b,e.ms); put(b,e.duration); put(b,unsigned(units)<<24|e.lanes<<16);
            }
            int at=r.at;
            for (auto e:phrases) {
                while (at<int(b.size()) && int(word(b,at))<e.ms) at+=12;
                while (at<int(b.size()) && int(word(b,at))<=e.duration) {
                    b[at+8]=at+12==int(b.size()) || int(word(b,at+12))>e.duration?132:128;
                    at+=12;
                }
            }
        }
        int anchor=b.size();
        for (int i:{4,0,1,2,3}) {
            auto r=records[i];
            put(b,r.count); put(b,r.score); put(b,r.measures);
            put(b,link(b.size(),r.at,r.count));
        }
        put(b,link(b.size(),anchor,1));
        set(b,8+4*d,link(8+4*d,anchor+16,1));
        finish(b,0xdc06f989);
    }
    out=std::move(result);
    return true;
}
}
