#include <jni.h>
#include <android/log.h>
#include "runtime.h"
#include <memory>
#include "sound.h"
#include "songs.h"
#include "video.h"
#include "input.h"
#include "host.h"
#include "editor.h"
#include "songs.folder.h"

static std::unique_ptr<GameData> game;
const GameData& currentGame() { return *game; }
static folder::Scan library,scan;
static std::unique_ptr<SongLibrary> songs;
static JavaVM* vm;
static thread_local JNIEnv* worker;
static bool attached() {
    if(worker)return true;
    if(vm->AttachCurrentThread(&worker,nullptr)!=JNI_OK)return false;
    struct Detach {~Detach() {vm->DetachCurrentThread();}};
    static thread_local Detach detach;
    return true;
}
static jobject activity;
static jclass type;
static bool frozen;

static std::string utf(jstring value) {
    if(worker->ExceptionCheck()) {worker->ExceptionClear();return {};}
    if(!value)return {};
    auto p=worker->GetStringUTFChars(value,nullptr);
    if(!p) {
        worker->ExceptionClear();
        worker->DeleteLocalRef(value);
        return {};
    }
    std::string result=p;
    worker->ReleaseStringUTFChars(value,p);
    worker->DeleteLocalRef(value);
    return result;
}
namespace host {
int get(const char* key,int fallback) {
    auto k=worker->NewStringUTF(key);
    int result=worker->CallIntMethod(activity,worker->GetMethodID(type,"number","(Ljava/lang/String;I)I"),k,fallback);
    worker->DeleteLocalRef(k);
    return result;
}
void set(const char* key,int value) {
    auto k=worker->NewStringUTF(key);
    worker->CallVoidMethod(activity,worker->GetMethodID(type,"setting","(Ljava/lang/String;I)V"),k,value);
    worker->DeleteLocalRef(k);
}
std::string get(const char* key,const char* fallback) {
    auto k=worker->NewStringUTF(key);
    auto value=(jstring)worker->CallObjectMethod(activity,worker->GetMethodID(type,"string","(Ljava/lang/String;)Ljava/lang/String;"),k);
    worker->DeleteLocalRef(k);
    if(!value) {worker->ExceptionClear();return fallback;}
    return utf(value);
}
static void send(const char* op,const std::string& arg={}) {
    auto k=worker->NewStringUTF(op),v=worker->NewStringUTF(arg.c_str());
    worker->CallVoidMethod(activity,worker->GetMethodID(type,"command","(Ljava/lang/String;Ljava/lang/String;)V"),k,v);
    worker->DeleteLocalRef(k);
    worker->DeleteLocalRef(v);
}
void set(const char* key,const std::string& value) {send(key,value);}
static SongChoice pending;
void chooseSong(bool folder,SongChoice done) {
    pending=std::move(done);
    send("songFile",folder?"folder":"audio");
}
void pollSong() {
    if (!pending) return;
    auto path=utf((jstring)worker->CallObjectMethod(activity,worker->GetMethodID(type,"songResult","()Ljava/lang/String;")));
    if (path.empty()) return;
    auto done=std::move(pending);
    pending={};
    if (path!="-") done(std::filesystem::u8path(path));
}
std::filesystem::path staging() {
    auto path=utf((jstring)worker->CallObjectMethod(activity,worker->GetMethodID(type,"songStage","()Ljava/lang/String;")));
    return std::filesystem::u8path(path);
}
void shareSong(const std::filesystem::path& dir) {send("songExport",dir.u8string());}
std::string digest(const std::vector<uint8_t>& data) {
    if(!attached())return {};
    auto b=worker->NewByteArray(data.size());
    if (!b) {worker->ExceptionClear();return {};}
    worker->SetByteArrayRegion(b,0,data.size(),(const jbyte*)data.data());
    auto result=utf((jstring)worker->CallObjectMethod(activity,worker->GetMethodID(type,"songDigest","([B)Ljava/lang/String;"),b));
    worker->DeleteLocalRef(b);
    return result;
}
void cancelDownload() {
    cancelled=true;
    worker->CallVoidMethod(activity,worker->GetMethodID(type,"cancelDownload","()V"));
    if(worker->ExceptionCheck())worker->ExceptionClear();
}
bool download(const std::string& path,size_t limit,std::vector<uint8_t>& out) {
    if(!validPath(path) || cancelled || !attached())return false;
    auto url=worker->NewStringUTF((site+("/"+path)).c_str());
    auto fetch=worker->GetMethodID(type,"fetch","(Ljava/lang/String;I)[B");
    auto bytes=(jbyteArray)worker->CallObjectMethod(activity,fetch,url,jint(limit));
    worker->DeleteLocalRef(url);
    if(worker->ExceptionCheck()) {worker->ExceptionClear();return false;}
    if(!bytes)return false;
    out.resize(worker->GetArrayLength(bytes));
    worker->GetByteArrayRegion(bytes,0,out.size(),(jbyte*)out.data());
    worker->DeleteLocalRef(bytes);
    return !cancelled;
}
void restart() {send("restart");}
void exitApp() {send("exit");}
void pickFolder() {send("folder");}
void pickFile(const char* kind) {send("pick",kind);}
void exportFile(const char* kind) {send("export",kind);}
void importFile(const char* kind) {send("import",kind);}
void join(const std::string& address,const std::string& code) {send("join",address+" "+code);}
}


extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Game_input(JNIEnv*, jclass, jint keys, jint touch, jlong time) {
    input(keys,touch,time);
}

extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Game_addFile(JNIEnv* env,jclass,jint fd,jstring name,jboolean saved) {
    worker=env;
#ifdef BRICK_US_ONLY
    scan.only='E';
#elif !defined(BRICK_DUAL)
    scan.only='P';
#endif
    auto path=utf(name);
    if(!path.empty())scan.add(folder::mapFd(fd,path),saved?folder::Scan::Saved:folder::Scan::Folder);
}
extern "C" JNIEXPORT jstring JNICALL Java_app_brickstage_Game_prepare(JNIEnv* env,jobject self,jstring dir,jboolean selected) {
    worker=env;
    if(!dir) {scan={};return nullptr;}
    auto path=utf(dir);
    if(path.empty()) {scan={};return env->NewStringUTF("Cannot open game storage.");}
    auto storage=std::filesystem::u8path(path)/"Imports";
    auto valid=[&](const folder::File& f) {
        if(env->ExceptionCheck())return false;
        auto method=env->GetMethodID(env->GetObjectClass(self),"validate","(Ljava/nio/ByteBuffer;Ljava/lang/String;)Z");
        if(!method)return false;
        auto buffer=env->NewDirectByteBuffer(const_cast<u8*>(f.data()),f.size());
        if(!buffer)return false;
        auto name=env->NewStringUTF(f.name.c_str());
        return name && env->CallBooleanMethod(self,method,buffer,name);
    };
    if(!selected && !scan.unpackGame(storage,valid)) {
        auto error=scan.error.empty()?"Choose a folder containing LEGO Rock Band DS (.nds).":scan.error;
        scan={};
        if(env->ExceptionCheck())return nullptr;
        return env->NewStringUTF(error.c_str());
    }
    scan.prepare(storage,selected);
    if(!selected)library=std::move(scan);
    scan={};
    return nullptr;
}
extern "C" JNIEXPORT jobject JNICALL Java_app_brickstage_Game_file(JNIEnv* env,jclass,jint id) {
    auto& f=id==0?library.lego:id==1?library.rb3:library.pack;
    return f?env->NewDirectByteBuffer(const_cast<u8*>(f.data()),f.size()):nullptr;
}

extern "C" JNIEXPORT jboolean JNICALL Java_app_brickstage_Game_start(JNIEnv* env, jobject self,
        jbyteArray save,jboolean rockBand3,jbyteArray legacy,jstring home) {
    auto image=library.lego.data();
    if(!rockBand3)library.rb3={};
    const int length=save?env->GetArrayLength(save):0;
    if (!image || (save && length!=GameData::cartridgeSaveBytes && length!=GameData::expandedSaveBytes))
        return false;
#ifdef BRICK_US_ONLY
    if (image[15]!='E') return false;
#elif !defined(BRICK_DUAL)
    if (image[15]=='E') return false;
#endif
    u8 bytes[GameData::expandedSaveBytes];
    if (save) env->GetByteArrayRegion(save,0,length,reinterpret_cast<jbyte*>(bytes));
    if (save && !GameData::validSave(bytes))return false;
    game=std::make_unique<GameData>();
    if (!game->restoreSongProgress(bytes,length)) return false;
    auto songPack=library.pack.data();
    // Opening edited charts verifies saved scores through the Java digest callback.
    worker=env;
    env->GetJavaVM(&vm);
    activity=env->NewGlobalRef(self);
    type=(jclass)env->NewGlobalRef(env->GetObjectClass(self));
    auto dir=std::filesystem::u8path(utf(home));
    if(dir.empty())return false;
    custom::init(dir);
    host::pending={};
    custom::originals.clear();
    const bool imported=rockBand3 || songPack;
    if (imported || !custom::list().empty()) {
        songs=std::make_unique<SongLibrary>();
        if ((rockBand3 && !library.rb3) || !library.open(*songs)) return false;
        game->unpluggedArt=library.art.data();
        if (songs->count()) game->songs=songs.get();
    }
    game->init(image,save ? bytes : nullptr);
    if (imported && !game->songProgressSaved && legacy &&
        env->GetArrayLength(legacy)==GameData::cartridgeSaveBytes) {
        env->GetByteArrayRegion(legacy,0,GameData::cartridgeSaveBytes,reinterpret_cast<jbyte*>(bytes));
        if (game->restoreLegacySongProgress(bytes) && save) game->dirty=true;
    }
    frozen=false;
    if (game->songs) game->songs->restoreCustom(*game);
    menu::init(*game);
    awards::load(dir/(game->usa?"BLRE.awards":"BLRP.awards"));
    timing::frame(*game);
    return video::init();
}

extern "C" JNIEXPORT jint JNICALL Java_app_brickstage_Game_roomKey(JNIEnv*,jclass) {
    return SongLibrary::roomKey(*game);
}
extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Game_pausePage(JNIEnv*,jclass) {menu::pause();}
extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Game_roomPage(JNIEnv*,jclass) {menu::joinRoom();}
extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Game_notice(JNIEnv* env,jclass,jstring label) {
    worker=env;
    auto text=utf(label);
    if(!text.empty())menu::notice(text);
}

extern "C" JNIEXPORT jobject JNICALL Java_app_brickstage_Game_room(JNIEnv* env,jclass) {
    return env->NewDirectByteBuffer(&game->band,sizeof game->band);
}

static int device;
static void syncRoute() {
    device=sound::deviceId();
    auto route=worker->CallObjectMethod(activity,worker->GetMethodID(type,"output","(I)Ljava/lang/String;"),device);
    menu::syncOutput(utf((jstring)route));
}
extern "C" JNIEXPORT jboolean JNICALL Java_app_brickstage_Game_audio(JNIEnv*,jclass,jboolean start) {
    if (start) {
        if(!sound::open())return false;
        syncRoute();
        return true;
    }
    sound::close();
    return true;
}

extern "C" JNIEXPORT jint JNICALL Java_app_brickstage_Game_frame(JNIEnv*, jclass) {
    if(device!=sound::deviceId())syncRoute();
    frozen=menuFrame(*game);
    return game->failed ? -1 : video::updated | (frozen?4:0);
}

extern "C" JNIEXPORT jboolean JNICALL Java_app_brickstage_Game_pace(JNIEnv*, jclass) {
    if(frozen && !timing::preview()) { timespec delay{0,16666667};nanosleep(&delay,nullptr);return true; }
    if (!sound::pace()) return false;
    static int frameCount;
    if (++frameCount%300 == 0) { sound::report(); video::report(); }
    return true;
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_app_brickstage_Game_changedSave(JNIEnv* env, jclass) {
    // EEPROM writes can span several frames. Only publish a complete cartridge.
    if (!game || !game->dirty || !GameData::validSave(game->save)) return nullptr;
    u8 bytes[GameData::expandedSaveBytes];
    auto length=game->copySave(bytes);
    jbyteArray data = env->NewByteArray(length);
    if (data) {
        env->SetByteArrayRegion(data,0,length,reinterpret_cast<jbyte*>(bytes));
        game->dirty = false;
    }
    return data;
}

extern "C" JNIEXPORT jboolean JNICALL Java_app_brickstage_Game_cancelled(JNIEnv*,jclass) {
    return host::cancelled.load();
}

extern "C" JNIEXPORT void JNICALL Java_app_brickstage_Game_stop(JNIEnv* env, jclass) {
    worker=env;
    while(menu::active())menu::back();
    menu::stopDownload();
    if(activity)env->DeleteGlobalRef(activity);
    if(type)env->DeleteGlobalRef(type);
    activity=nullptr;type=nullptr;
    game.reset();
    video::shutdown();
    songs.reset();
    folder::stop();
    scan={};library={};
}

extern "C" JNIEXPORT jboolean JNICALL Java_app_brickstage_Game_initPanel(JNIEnv*,jclass) {
    return video::initPanel();
}
extern "C" JNIEXPORT jint JNICALL Java_app_brickstage_Game_drawPanel(JNIEnv*,jclass,jint width,jint height,jint mode,jint layout) {
    return video::drawPanel(width,height,mode,layout);
}
extern "C" JNIEXPORT jint JNICALL Java_app_brickstage_Game_touchRow(JNIEnv*,jclass,jint y,jint width,jint height) {
    return video::touchRow(y,width,height);
}
