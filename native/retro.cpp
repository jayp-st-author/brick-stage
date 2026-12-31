#include "runtime.h"
#include "awards.h"
#include "menu.h"
#include <rc_client.h>
#include <rc_api_runtime.h>
#include <rc_consoles.h>
#include <rc_hash.h>
#include <deque>
#include <string>

namespace {
// All client calls, including HTTP completions, run on the game's serial worker.
enum Screen { Check, Busy, Login, Retry, Active };
struct Request {
    u64 id;
    std::string body;
    rc_client_server_callback_t finish;
    void* data;
    bool sent=false;
};
static u64 nextId;
static std::deque<Request> requests;
static std::deque<std::string> notices;
static rc_client_t* client;
static const GameData* memory;
static char hash[33];
static Screen screen;
static std::string message;
static bool changed,saveToken,forgetToken;
static bool suspended,extraPlaying;
constexpr char version[]="0.7.0";

static u32 ram(u32 address) {
    return address-0x2000000<=sizeof memory->ram-4?fetch<u32>(memory->ram+(address&0x3fffff)):0;
}

static bool imported() {
    const auto& g=*memory;
    if(!g.songs)return false;
    auto extra=[&](u32 id){
        if(!id || id==~0u)return false;
        for(unsigned i=0;i<g.songs->count();++i)if(g.songs->songHash(i)==id)return true;
        return false;
    };
    // Wireless can drop the music pointer before the result scene is dismissed.
    const u32 music=ram(g.dataAddress(0x2174d68));
    if(music)extraPlaying=extra(ram(music+44));
    else if(!ram(g.dataAddress(0x2174d90)))extraPlaying=false;
    if(extraPlaying || extra(g.result.id))return true;
    const u32 settings=ram(g.dataAddress(0x216f8ac));
    if(extra(ram(settings+4)))return true;
    // The first Quickplay ID remains set during subsequent songs in a gig.
    const u32 tour=settings+0x630;
    unsigned length=g.tourLabel?g.tourLength:ram(tour-4);
    for(unsigned i=0;i<std::min(length,3u);++i)
        if(extra(ram(tour+20+4*i)))return true;
    return false;
}

// Translate the two permanent heap expansions in the client's view only. Keep
// values and pointers in the same address space, including indirect reads.
static u32 cartridgeWord(u32 address) {
    const auto& g=*memory;
    unsigned progress=(address-g.dataAddress(0x2295594))/4;
    if(progress<g.excluded.before.size())return g.excluded.original(progress,ram(address));
    // Don't interpret ARM instructions or packed graphics as heap pointers.
    if(!g.songs || address<0x2160000 || (address>=0x2180000 && address<g.dataAddress(0x2295370)) ||
       address>=0x2380000)return ram(address);
    const u32 files=g.dataAddress(0x2295bf4), fileBytes=4*(SongLibrary::originalFiles+1);
    const u32 grown=ram(files);
    if(grown!=4*g.songs->offsetCount() || grown<=fileBytes)return ram(address);
    const u32 shift=grown-fileBytes;
    const u32 records=g.usa?0x22d2038:0x22d2234, headers=records-0x5d0;
    const u32 end=records+0x19f10;
    const u32 live=records+shift;
    const u32 size=ram(live-12);
    const u32 added=size>=0x19f10+136*g.songs->count() && size<0x20000?size-0x19f10:0;
    if(address==files-12)return fileBytes;
    if(address-files<fileBytes)return fetch<u32>(g.image+fetch<u32>(g.image+fetch<u32>(g.image+0x48))+address-files);
    u32 at=address;
    if(at>=files+fileBytes)at+=shift;
    if(added) {
        const u32 songs=g.songs->count();
        const u32 songBytes=128*songs, keys=136*songs, artists=(added-keys)/20;
        const u32 artistTable=records+0x32dc;
        if(address==records-12)return 0x19f10;
        if(address==headers || address==headers+8)return (ram(at)&65535)|(33u<<16);
        if(address==headers+160 || address==headers+168)return (ram(at)&65535)|(24u<<16);
        if(address>=artistTable+24*12)at+=12*artists;
        if(address>=artistTable+24*20)at+=8*artists;
        if(address>=records+33*128)at+=songBytes;
        if(address>=records+33*136)at+=8*songs;
        // The two sorted key indexes include new entries interleaved with original ones.
        if(address-(records+33*128)<33*8 || address-artistTable<24*20) {
            auto glob=g.image+fetch<u32>(g.image+fetch<u32>(g.image+0x48));
            return fetch<u32>(glob+fetch<u32>(glob+4*2009)+(address-records));
        }
    }
    u32 value=ram(at);
    if(at==g.totalAddress && value==g.displayTotal)return g.originalTotal;
    if(!(value&3) && value>=files+grown && value<0x2380000) {
        value-=shift;
        if(value>=end+added)value-=added;
        else if(value>=records+33*128 && added) {
            const u32 keys=g.songs->count()*136,artists=(added-keys)/20;
            if(value>=records+0x32dc+24*20+added)value-=added;
            else if(value>=records+0x32dc+24*12+keys+12*artists)value-=keys+12*artists;
            else if(value>=records+33*136+keys)value-=keys;
            else if(value>=records+33*128+128*g.songs->count())value-=128*g.songs->count();
        }
    }
    return value;
}

static void show(Screen state,const std::string& text) {
    screen=state;
    message=text;
    changed=true;
}

static uint32_t readMemory(uint32_t addr,uint8_t* out,uint32_t size,rc_client_t*) {
    if (addr<sizeof memory->ram && size<=sizeof memory->ram-addr) {
        for(u32 i=0;i<size;) {
            u32 offset=(addr+i)&3;
            auto word=cartridgeWord(0x2000000+((addr+i)&~3u));
            u32 bytes=std::min(4-offset,size-i);
            memcpy(out+i,reinterpret_cast<u8*>(&word)+offset,bytes);
            i+=bytes;
        }
    }
    else if (addr>=0x1000000 && addr-0x1000000<sizeof memory->local &&
             size<=sizeof memory->local-(addr-0x1000000))
        memcpy(out,memory->local+(addr-0x1000000),size);
    else return 0;
    return size;
}

static void submit(const rc_api_request_t* req,rc_client_server_callback_t done,void* data,rc_client_t*) {
    if (!req->post_data || !req->url || strcmp(req->url,"https://retroachievements.org/dorequest.php")!=0) {
        const rc_api_server_response_t error{"",0,RC_API_SERVER_RESPONSE_CLIENT_ERROR};
        done(&error,data);
        return;
    }
    requests.push_back({++nextId,req->post_data,done,data});
    // idle() can send a scheduled presence ping even with frame evaluation stopped.
    auto& body=requests.back().body;
    if((memory->songs || memory->retroPaused) && body.compare(0,7,"r=ping&")==0) {
        auto m=body.find("&m=");
        if(m!=std::string::npos)body.erase(m,body.find('&',m+1)-m);
    }
}

static void respond(u64 id,int status,const char* body,size_t length) {
    if(requests.empty() || requests.front().id!=id)return;
    auto pending=std::move(requests.front());
    requests.pop_front();
    rc_api_server_response_t response{body,length,status};
    pending.finish(&response,pending.data);
}

static void event(const rc_client_event_t* e,rc_client_t*) {
    switch(e->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
        notices.emplace_back(std::string("Unlocked · ")+e->achievement->title+
            " ("+std::to_string(e->achievement->points)+" points)");
        break;
    case RC_CLIENT_EVENT_GAME_COMPLETED: notices.emplace_back("All achievements earned"); break;
    case RC_CLIENT_EVENT_DISCONNECTED: notices.emplace_back("Offline · keep the game open until achievements sync"); break;
    case RC_CLIENT_EVENT_RECONNECTED: notices.emplace_back("Achievement sync restored"); break;
    case RC_CLIENT_EVENT_SERVER_ERROR: notices.emplace_back("RetroAchievements could not sync an update"); break;
    default:break;
    }
}

static void unsupported() {
    show(Check,"This cartridge is not linked to a RetroAchievements set. You can keep playing offline.");
}

static void resolved(const rc_api_server_response_t* response,void*) {
    rc_api_resolve_hash_response_t info{};
    int result=rc_api_process_resolve_hash_server_response(&info,response);
    if(result==RC_NOT_FOUND || (result==RC_OK && info.response.succeeded && !info.game_id))
        unsupported();
    else if(result!=RC_OK || !info.response.succeeded)
        show(Check,"Could not check this cartridge. Check your connection and try again.");
    else
        show(Login,"Cartridge recognized. Sign in to load your achievements.");
    rc_api_destroy_resolve_hash_response(&info);
}

static bool rejected(int result) {
    return result==RC_EXPIRED_TOKEN || result==RC_INVALID_CREDENTIALS || result==RC_ACCESS_DENIED;
}

static void loaded(int result,const char*,rc_client_t*,void*) {
    const auto* game=rc_client_get_game_info(client);
    if(result==RC_NO_GAME_LOADED || result==RC_NOT_FOUND || (result==RC_OK && (!game || !game->id)))
        unsupported();
    else if(rejected(result)) {
        rc_client_logout(client);
        forgetToken=true;
        show(Login,"Session rejected. Sign in again.");
    } else if(result!=RC_OK)
        show(Retry,"Could not load achievements. Check your connection and retry.");
    else if(game->console_id!=RC_CONSOLE_NINTENDO_DS) {
        rc_client_unload_game(client);
        show(Check,"The set does not match this DS cartridge.");
    } else {
        rc_client_user_game_summary_t s{};
        rc_client_get_user_game_summary(client,&s);
        show(Active,s.num_core_achievements?game->title:"No achievements published for this cartridge.");
        notices.emplace_back("RetroAchievements · "+std::to_string(s.num_unlocked_achievements)+
            " / "+std::to_string(s.num_core_achievements)+" earned");
    }
}

static void loadSet() {
    show(Busy,"Loading achievements…");
    rc_client_begin_load_game(client,hash,loaded,nullptr);
}

static void signedIn(int result,const char*,rc_client_t*,void*) {
    if(result!=RC_OK || !rc_client_get_user_info(client)) {
        forgetToken=rejected(result);
        show(Login,forgetToken?"Sign-in rejected. Check your details and try again.":
                               "Sign-in failed. Check your connection and try again.");
        return;
    }
    saveToken=true;
    loadSet();
}

static void signIn(const char* name,const char* secret,bool token) {
    if(!hash[0] || screen==Busy)return;
    show(Busy,"Signing in…");
    if(token) rc_client_begin_login_with_token(client,name,secret,signedIn,nullptr);
    else rc_client_begin_login_with_password(client,name,secret,signedIn,nullptr);
}

static std::string details(menu::Page* page=nullptr) {
    std::string result=message;
    if(screen!=Active)return result;
    rc_client_user_game_summary_t s{};
    rc_client_get_user_game_summary(client,&s);
    result+="\n"+std::to_string(s.num_unlocked_achievements)+" / "+std::to_string(s.num_core_achievements)+
        " earned   ·   "+std::to_string(s.points_unlocked)+" / "+std::to_string(s.points_core)+" points";
    if(!page)return result;
    auto* list=rc_client_create_achievement_list(client,RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
                                                 RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_PROGRESS);
    if(list) {
        for(unsigned i=0;i<list->num_buckets;i++) {
            const auto& group=list->buckets[i];

            for(unsigned j=0;j<group.num_achievements;j++) {
                const auto& a=*group.achievements[j];
                if(page) {
                    std::string value=a.unlocked?"Earned":a.measured_progress;
                    page->rows.push_back({a.title,std::string(a.description)+" ("+std::to_string(a.points)+" pts)",
                        {},[value]{return value;}});
                }
            }
        }
        rc_client_destroy_achievement_list(list);
    }
    return result;
}

static void release() {
    if(!client)return;
    rc_client_logout(client);
    while(!requests.empty())respond(requests.front().id,RC_API_SERVER_RESPONSE_CLIENT_ERROR,"",0);
    rc_client_destroy(client);
    client=nullptr;
    memory=nullptr;
    notices.clear();
    saveToken=forgetToken=changed=false;
}

static void init(const GameData& g) {
    release();
    hash[0]=0;
    suspended=extraPlaying=false;
    memory=&g;
    client=rc_client_create(readMemory,submit);
    rc_client_set_hardcore_enabled(client,0);
    rc_client_set_event_handler(client,event);
    rc_hash_iterator_t it{};
    rc_hash_initialize_iterator(&it,"cartridge.nds",g.image,268435456);
    if(!rc_hash_generate(hash,RC_CONSOLE_NINTENDO_DS,&it))hash[0]=0;
    rc_hash_destroy_iterator(&it);
    show(Check,"Check this cartridge before signing in.");
    changed=false; // Shown on its page. A launch is not news.
}

static void check() {
    if(!hash[0] || screen==Busy || screen==Active)return;
    if(rc_client_get_user_info(client)) {
        if(screen==Retry) { loadSet(); return; }
        // A negative lookup is cached for this client's lifetime.
        init(*memory);
        forgetToken=true;
    }
    rc_api_resolve_hash_request_t params{};
    rc_api_request_t req{};
    params.game_hash=hash;
    show(Busy,"Checking cartridge support…");
    if(rc_api_init_resolve_hash_request(&req,&params)==RC_OK)
        submit(&req,resolved,nullptr,client);
    else show(Check,"Could not prepare the cartridge check.");
    rc_api_destroy_request(&req);
}

static void evaluate(bool frame) {
    if(screen==Active) {
        bool block=memory->retroPaused || imported();
        if(block!=suspended) {
            rc_client_reset(client);
            suspended=block;
        }
        if(frame && !block) {
            rc_client_do_frame(client);
            return;
        }
    }
    rc_client_idle(client);
}

static std::string userAgent(const char* platform) {
    char clause[96];
    rc_client_get_user_agent_clause(client,clause,sizeof clause);
    return std::string("BrickStage/")+version+" ("+platform+") "+clause;
}

template<class Save,class Post>
static void pump(bool frame,Save save,Post post) {
    evaluate(frame);
    if(changed) {
        changed=false;
        auto user=rc_client_get_user_info(client);
        if(forgetToken)save("","");
        else if(saveToken && user)save(user->username,user->token);
        saveToken=forgetToken=false;
        if(screen!=Active && screen!=Busy)notices.push_back(message);
    }
    if(!notices.empty()) {
        menu::notice(notices.front());
        notices.pop_front();
    }
    if(!requests.empty() && !requests.front().sent)post(requests.front());
}
}

namespace retro {
void populate(menu::Page& page) {
    if(!client || !hash[0])return;
    auto refresh=[] {menu::back();menu::retroPage();};
    if(screen==Active) {
        auto summary=details(&page);
        page.rows.insert(page.rows.begin(),{"Casual mode",summary,refresh});
    } else if(screen==Busy)page.rows.push_back({"Refresh",message,refresh});
    else if(screen==Login) {
        page.rows.push_back({"Sign in","Share play status and unlocks with RetroAchievements. Only the session token is saved, encrypted.",[]{
            credentials([](const std::string& name,const std::string& password){
                if(screen==Login)signIn(name.c_str(),password.c_str(),false);
            });
        }});
    } else page.rows.push_back({screen==Retry?"Retry":"Check support",
        message+" This sends the cartridge hash.",[refresh]{check();refresh();}});
    if(screen!=Busy && rc_client_get_user_info(client)) {
        page.rows.push_back({"Sign out","Remove this device's saved login.",[refresh]{
            menu::confirm("Sign out of RetroAchievements?",[refresh]{
                init(*memory);
                forgetToken=changed=true;
                refresh();
            });
        }});
    }
}
}

#ifdef __ANDROID__
#include <jni.h>
const GameData& currentGame();

static jbyteArray utf8(JNIEnv* env,const std::string& s) {
    auto data=env->NewByteArray(s.size());
    if(data)env->SetByteArrayRegion(data,0,s.size(),reinterpret_cast<const jbyte*>(s.data()));
    return data;
}

extern "C" JNIEXPORT jstring JNICALL Java_app_brickstage_Retro_init(JNIEnv* env,jobject) {
    init(currentGame());
    return env->NewStringUTF(hash);
}
extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Retro_release(JNIEnv*,jobject) {
    release();
}
extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Retro_warning(JNIEnv*,jobject) {
    if(client)notices.emplace_back("RetroAchievements session could not be saved or restored.");
}
extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Retro_login(JNIEnv* env,jobject,jstring name,
        jbyteArray bytes,jboolean token) {
    const char* username=env->GetStringUTFChars(name,nullptr);
    if(!username)return;
    int length=env->GetArrayLength(bytes);
    std::string secret(length,'\0');
    env->GetByteArrayRegion(bytes,0,length,reinterpret_cast<jbyte*>(secret.data()));
    signIn(username,secret.c_str(),token);
    env->ReleaseStringUTFChars(name,username);
}

extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Retro_reply(JNIEnv* env,jobject,jlong id,
        jint status,jbyteArray bytes) {
    int len=env->GetArrayLength(bytes);
    std::string body(len,'\0');
    if(len)env->GetByteArrayRegion(bytes,0,len,reinterpret_cast<jbyte*>(body.data()));
    respond(id,status,body.c_str(),body.size());
}

extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Retro_step(JNIEnv* env,jobject self,jboolean frame) {
    if(!client)return;
    pump(frame,[&](const char* name,const char* token){
        auto cls=env->GetObjectClass(self);
        auto method=env->GetMethodID(cls,"session","(Ljava/lang/String;Ljava/lang/String;)V");
        env->CallVoidMethod(self,method,env->NewStringUTF(name),env->NewStringUTF(token));
    },[&](Request& req){
        if(env->ExceptionCheck())return;
        auto cls=env->GetObjectClass(self);
        req.sent=true;
        env->CallVoidMethod(self,env->GetMethodID(cls,"post","(J[BLjava/lang/String;)V"),
            jlong(req.id),utf8(env,req.body),env->NewStringUTF(userAgent("Android").c_str()));
        std::fill(req.body.begin(),req.body.end(),0);
    });
}
#endif

#ifdef BRICK_WINDOWS
#include "saves.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <condition_variable>
#include <future>

namespace retro {
namespace {
struct Response {u64 id;int status;std::string body;};
std::future<Response> pending;
std::filesystem::path tokenPath;

struct Handle {
    HINTERNET h;
    ~Handle(){if(h)WinHttpCloseHandle(h);}
};
// One worker, one request. Only the worker closes it, between asynchronous calls.
std::mutex lock;
std::condition_variable wake;
bool stopping;
DWORD completion,received;
void CALLBACK completed(HINTERNET,DWORD_PTR,DWORD status,void*,DWORD size) {
    std::lock_guard guard(lock);
    completion=status;
    received=size;
    wake.notify_one();
}
struct Transfer {
    HINTERNET request;
    bool wait(DWORD status,DWORD* bytes=nullptr) {
        std::unique_lock guard(lock);
        wake.wait(guard,[]{return stopping || completion;});
        if(bytes)*bytes=received;
        bool ok=!stopping && completion==status;
        completion=0;
        return ok;
    }
    ~Transfer() {
        WinHttpCloseHandle(request);
        std::unique_lock guard(lock);
        wake.wait(guard,[]{return completion==WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING;});
        completion=0;
    }
};
#ifdef RETRO_TEST
static INTERNET_PORT port;
#endif
Response post(u64 id,std::string body,std::string agent) {
    struct Wipe {
        std::string& value;
        ~Wipe(){SecureZeroMemory(value.data(),value.size());}
    } wipe{body};
    Response error{id,-2,{}};
    std::wstring name(agent.begin(),agent.end());
    Handle session{WinHttpOpen(name.c_str(),WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,WINHTTP_FLAG_ASYNC)};
    if(!session.h || !WinHttpSetTimeouts(session.h,8000,8000,12000,12000))return error;
#ifdef RETRO_TEST
    Handle site{WinHttpConnect(session.h,L"127.0.0.1",port,0)};
    constexpr DWORD flags=0;
#else
    Handle site{WinHttpConnect(session.h,L"retroachievements.org",INTERNET_DEFAULT_HTTPS_PORT,0)};
    constexpr DWORD flags=WINHTTP_FLAG_SECURE;
#endif
    if(!site.h)return error;
    Handle req{WinHttpOpenRequest(site.h,L"POST",L"/dorequest.php",nullptr,nullptr,nullptr,flags)};
    DWORD disable=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES;
    if(!req.h || !WinHttpSetOption(req.h,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof disable))return error;
    char buffer[8192];
    if(WinHttpSetStatusCallback(req.h,completed,WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS |
            WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING,0)==WINHTTP_INVALID_STATUS_CALLBACK)return error;
    Transfer transfer{req.h};
    req.h=nullptr;
    auto request=transfer.request;
    auto headers=L"Content-Type: application/x-www-form-urlencoded";
    if(!WinHttpSendRequest(request,headers,-1,body.data(),body.size(),body.size(),1) ||
       !transfer.wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE) ||
       !WinHttpReceiveResponse(request,nullptr) || !transfer.wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE))return error;
    DWORD code=0,length=sizeof code;
    if(!WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                            nullptr,&code,&length,nullptr) || (code>=300 && code<400))return error;
    Response reply{id,int(code),{}};
    for(;;) {
        DWORD read=0;
        if(!WinHttpReadData(request,buffer,sizeof buffer,nullptr) ||
           !transfer.wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE,&read))return error;
        if(!read)return reply;
        if(reply.body.size()+read>4*1024*1024)return error;
        reply.body.append(buffer,read);
    }
}

void remember(const char* name,const char* token) {
    try {
        if(!*token) {
            std::filesystem::remove(tokenPath);
            return;
        }
        std::string value=std::string(hash)+"\n"+name+"\n"+token;
        DATA_BLOB plain{DWORD(value.size()),reinterpret_cast<BYTE*>(value.data())},sealed{};
        bool ok=CryptProtectData(&plain,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&sealed);
        SecureZeroMemory(value.data(),value.size());
        if(ok) {
            SaveFiles::Bytes bytes(sealed.pbData,sealed.pbData+sealed.cbData);
            LocalFree(sealed.pbData);
            SaveFiles::replace(tokenPath,bytes);
            return;
        }
    } catch(const std::exception&) {}
    notices.emplace_back(*token?"Session only. Could not save login.":"Could not remove saved login.");
}
}

void start(const GameData& game,const std::filesystem::path& token) {
    tokenPath=token;
    init(game);
    std::error_code ec;
    if(!std::filesystem::exists(token,ec))return;
    try {
        auto bytes=SaveFiles::read(token);
        DATA_BLOB sealed{DWORD(bytes.size()),bytes.data()},plain{};
        if(CryptUnprotectData(&sealed,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain)) {
            std::string value(reinterpret_cast<char*>(plain.pbData),plain.cbData);
            SecureZeroMemory(plain.pbData,plain.cbData);
            LocalFree(plain.pbData);
            auto pos=value.find('\n',33);
            if(value.compare(0,33,std::string(hash)+"\n")==0 && pos!=std::string::npos)
                signIn(value.substr(33,pos-33).c_str(),value.c_str()+pos+1,true);
            SecureZeroMemory(value.data(),value.size());
            return;
        }
    } catch(const std::exception&) {}
    notices.emplace_back("Could not read saved session. Sign in again.");
}

void step(bool frame) {
    if(!client)return;
    if(pending.valid() && pending.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        auto r=pending.get();
        respond(r.id,r.status,r.body.data(),r.body.size());
    }
    pump(frame,remember,[](Request& req) {
        if(pending.valid())return;
        pending=std::async(std::launch::async,post,req.id,std::move(req.body),userAgent("Windows"));
        req.sent=true;
    });
}

void stop() {
    if(pending.valid()) {
        {
            std::lock_guard guard(lock);
            stopping=true;
            wake.notify_one();
        }
        pending.get();
        stopping=false;
    }
    release();
}
}
#endif
