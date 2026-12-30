#include "chart.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
using namespace chart;

static unsigned get(const Bytes& b,int at) {
    unsigned v;
    memcpy(&v,&b.at(at),4);
    return v;
}
static int link(const Bytes& b,int at) {
    unsigned x=get(b,at);
    return at+16*int16_t(x)+((x>>16)&15);
}
int main(int argc,char** argv) {
    assert(argc==3);
    Song song;
    song.id="123456789abcdef0";
    song.artist="Band";
    song.title="Title";
    song.length=600000;
    song.source="Demo";
    song.beats={{0,true},{500,false}};
    for (int d=0;d<4;d++) song.tracks[d].push_back({0,1,0});
    auto text=write(song);
    assert(!text.empty());
    Song tmp;
    for (auto license:licenses) {
        Song local=song;
        local.license=license;
        local.source="-";
        auto draft=writeDraft(local);
        assert(readDraft(draft,tmp) && tmp.source=="-");
        assert(read(draft,tmp)==(local.license=="own"));
        assert(!write(local).empty()==(local.license=="own"));
    }
    namespace fs=std::filesystem;
    auto folder=fs::path(__FILE__).parent_path()/"site"/"fixtures"/"charts";
    for (bool ok:{true,false}) {
        int count=0;
        for (auto& f:fs::directory_iterator(folder/(ok?"ok":"bad"))) {
            if (f.path().extension()!=".brickchart") continue;
            std::ifstream in(f.path(),std::ios::binary);
            std::string data((std::istreambuf_iterator<char>(in)),{});
            assert(!data.empty());
            if (read(data,tmp)!=ok) {fprintf(stderr,"%s\n",f.path().string().c_str());return 1;}
            ++count;
        }
        assert(count);
        printf("%d shared %s fixtures\n",count,ok?"ok":"bad");
    }
    Song a=song,b,diff;
    a.base="abc12345";
    a.tracks[0]={{0,1,0},{0,0,10},{5,2,0},{10,1,0},{30,4,0}};
    b=a;
    b.tracks[0]={{0,1,0},{4,2,0},{30,4,0}};
    assert(changes(a,b,diff));
    assert(write(diff).find("-note drums 0 1 2\n-phrase drums 0 0 0\n+note drums 0 4 2 0")!=std::string::npos);
    assert(apply(a,diff,tmp) && tmp.tracks==b.tracks);
    diff.source="-";
    assert(write(diff).empty() && apply(a,diff,tmp) && tmp.source==a.source);
    diff.tracks[0][0].duration=4;
    assert(!apply(a,diff,tmp));
    b=song;
    b.tracks[0].clear();
    Resources incomplete;
    assert(!encode(b,incomplete) && write(b).empty() && readDraft(writeDraft(b),tmp));
    b.tracks[4].push_back({0,2,0});
    for (int d=1;d<4;d++) b.tracks[d+4].push_back({0,1,0});
    chooseStart(b);
    assert(b.start==1 && missing(b).empty());
    for (auto bad:{"\n","extra\n","beat -1 0\n","beat 1 2\n","beat 1 1\nbeat 1 1\n",
            "beat 0 0\r\n","beat 600001 0\n","beat 1\n","beat 0 0","beat 1a 0\n",
            "note drums 1 2 3\n","note drum 0 1 1 0\n","note drums 4 1 1 0\n","note drums 0 1 16 0\n",
            "note drums 0 1 0 0\n","note drums 0 1 1 -2\n","note drums 1 1 1 600000\n",
            "+note drums 0 1 2 0\n","note drums 0 1 2 0\nbeat 3 1\n","phrase drums 1 4 4\n",
            "phrase bass 2 3 1\n","phrase vocals 1 2 600001\n","phrase bass 0 1 2 3\n",
            "phrase bass 1 3 4\nphrase drums 1 5 6\n","beat 99999999999999999 0\n",
            "note guitar 1 2 4 0\nnote guitar 1 1 2 0\n","note bass 1 1 1 0\nnote bass 1 1 2 0\n"})
        assert(!read(text+bad,tmp));
    for (std::string bad:{"","\xc0\x80","\xed\xa0\x80","\xf4\x90\x80\x80","\x1f"}) {
        auto t=text;
        t.replace(t.find("Title"),5,bad);
        assert(!read(t,tmp));
    }
    assert(!read(std::string(maxText+1,'x'),tmp));
    Song bounds=song;
    bounds.beats.clear();
    bounds.tracks[0].clear();
    for (int i=0;i<4000;i++) {
        bounds.tracks[0].push_back({i,1,0});
        bounds.beats.push_back({i,i%4==0});
    }
    for (int i=0;i<500;i++) bounds.tracks[15].push_back({2*i,0,2*i+1});
    assert(read(write(bounds),tmp));
    assert(!read(write(bounds)+"phrase vocals 3 1000 1001\n",tmp));
    bounds.beats.push_back({4000,false});
    assert(write(bounds).empty());
    bounds.beats.pop_back();
    bounds.tracks[0].push_back({4000,1,0});
    assert(write(bounds).empty());
    bounds=song;
    bounds.title=std::string(61,'a')+"\xf0\x9f\x8e\xb8";
    assert(read(write(bounds),tmp) && utf8(utf16(bounds.title))==bounds.title);
    bounds.title+='a';
    assert(write(bounds).empty());
    for (int j=1;j<=2;j++) {
        std::ifstream f(argv[j],std::ios::binary|std::ios::ate);
        Bytes data(f.tellg());
        f.seekg(0);
        assert(f.read((char*)data.data(),data.size()));
        int glob=0x174e00;
        for (int i=0;i<(j==1?25:47);i++) {
            Resources original,rebuilt;
            for (int k=0;k<6;k++) {
                int at,n;
                if (j==1) {
                    int rec=glob+get(data,glob+714*4)+54520+i*152;
                    int id=get(data,rec+120+2*(k+(k!=0)))&65535;
                    at=glob+get(data,glob+4*id);
                    n=glob+get(data,glob+4*id+4)-at;
                } else {
                    int row=12+i*364+276+(k+5)*8;
                    at=get(data,row); n=get(data,row+4);
                }
                original[k].assign(&data.at(at),&data.at(at+n-1)+1);
            }
            fprintf(stderr,"source %d song %d\n",j,i+1);
            song.base.clear();
            assert(decode(original,song));
            text=write(song);
            assert(read(text,tmp) && write(tmp)==text && encode(tmp,rebuilt));
            Song check;
            check=tmp;
            assert(decode(rebuilt,check) && write(check)==text);
            for (int d=0;d<4;d++) for (int p=0;p<4;p++) {
                auto& b=rebuilt[d];
                int at=link(b,8+4*d)+16*p;
                int n=get(b,at),pos=link(b,at+12);
                auto& src=original[d];
                int old=link(src,8+4*d)+16*p;
                assert(n==int(get(src,old+12)>>20));
                int units=0,measures=0,previous=-1;
                for (int m=0;m<n;m++) {
                    int a=pos+m*12,o=link(src,old+12)+m*12;
                    assert(!memcmp(&b[a],&src[o],j==1?6:8) && b[a+10]==src[o+10] && (b[a+8]&128)==(src[o+8]&128));
                    int start=get(b,a),end=start+get(b,a+4),score=1,bar=0;
                    for (auto beat:tmp.beats) {
                        if (beat.ms<=start) bar+=beat.bar;
                        else if (beat.ms<=end) ++score;
                    }
                    assert(b[a+11]==score);
                    units+=score;
                    if (previous!=bar) ++measures;
                    previous=bar;
                }
                assert(units==int(get(b,at+4)) && measures==int(get(b,at+8)));
                if (j==2) assert(!memcmp(&b[at],&src[old],12));
            }
            song.base=tmp.base="abc12345";
            tmp.tracks[0].erase(tmp.tracks[0].begin());
            Song diff;
            assert(changes(song,tmp,diff) && read(write(diff),check));
            assert(apply(song,check,check) && check.tracks==tmp.tracks);
            original[0].pop_back();
            assert(!decode(original,check));
        }
    }
}
