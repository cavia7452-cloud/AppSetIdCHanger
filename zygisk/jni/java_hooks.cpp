#include "java_hooks.h"

#include <android/dlext.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "dobby.h"
#include "lsplant.hpp"
#include "elf_img.h"
#include "rng.h"
#include "config.h"
#include "logging.h"

namespace {

// Identifier ids shared with Spoof.value().
enum {
    ID_IMEI = 1, ID_MEID, ID_IMSI, ID_ICCID, ID_PHONE, ID_ANDROID_ID, ID_SERIAL,
    ID_GAID, ID_APPSETID, ID_APPSETID_SCOPE, ID_MEDIADRM, ID_WEBVIEW_UA, ID_CAPTURE_CL,
};

using init_t = bool (*)(JNIEnv *, const lsplant::InitInfo &);
using hook_t = jobject (*)(JNIEnv *, jobject, jobject, jobject);

init_t lsplant_init = nullptr;
hook_t lsplant_hook = nullptr;
ElfImg *g_art = nullptr;
jobject g_loader = nullptr;       // global ref to InMemoryDexClassLoader
std::string g_dex;                // kept alive for NewDirectByteBuffer
const Config *g_cfg = nullptr;
jclass g_hookerCls = nullptr;     // global ref, for deferred (Play Services) hooks
jmethodID g_hookFn = nullptr;

void hook_play_services(JNIEnv *env, jobject classLoader);
void do_hook(JNIEnv *env, jclass hookerCls, jmethodID hookFn, jclass targetCls,
             const char *method, const std::vector<jclass> &params, int id);

#define _page 4096u
#define _adown(x) ((x) & ~(uintptr_t)(_page - 1))
void *InlineHooker(void *target, void *hooker) {
    mprotect((void *) _adown((uintptr_t) target), _page * 2, PROT_READ | PROT_WRITE | PROT_EXEC);
    void *origin = nullptr;
    if (DobbyHook(target, hooker, &origin) == RS_SUCCESS) return origin;
    return nullptr;
}
bool InlineUnhooker(void *func) { return DobbyDestroy(func) == RT_SUCCESS; }

// Invoke a backed-up Method reflectively (passthrough to the original).
jobject invoke_backup(JNIEnv *env, jobject backup, jobject receiver, jobjectArray params) {
    jclass mcls = env->FindClass("java/lang/reflect/Method");
    jmethodID invoke = env->GetMethodID(
        mcls, "invoke", "(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;");
    return env->CallObjectMethod(backup, invoke, receiver, params);
}

// ---- native methods bound to the DEX classes via RegisterNatives ----

jobject doHook(JNIEnv *env, jobject thiz, jobject target, jobject callback) {
    return lsplant_hook ? lsplant_hook(env, target, thiz, callback) : nullptr;
}

jobject spoofValue(JNIEnv *env, jclass, jint id, jobject backup, jobjectArray args) {
    const std::string *s = nullptr;
    switch (id) {
        case ID_IMEI: s = &rng::imei(); break;
        case ID_MEID: s = &rng::meid(); break;
        case ID_IMSI: s = &rng::imsi(); break;
        case ID_ICCID: s = &rng::iccid(); break;
        case ID_PHONE: s = &rng::phone(); break;
        case ID_SERIAL: s = &rng::serial(); break;
        case ID_GAID: s = &rng::gaid(); break;
        case ID_APPSETID: s = &rng::app_set_id(); break;

        case ID_WEBVIEW_UA: {
            const char *ua = g_cfg ? g_cfg->get("webview.user_agent") : nullptr;
            return ua ? env->NewStringUTF(ua) : invoke_backup(env, backup, nullptr, args);
        }
        case ID_APPSETID_SCOPE: {
            jclass I = env->FindClass("java/lang/Integer");
            jmethodID vo = env->GetStaticMethodID(I, "valueOf", "(I)Ljava/lang/Integer;");
            return env->CallStaticObjectMethod(I, vo, 1);  // APP scope
        }
        case ID_ANDROID_ID: {
            // Settings.Secure.getString(resolver, name): spoof only "android_id".
            jstring name = args ? (jstring) env->GetObjectArrayElement(args, 1) : nullptr;
            bool is_aid = false;
            if (name) {
                const char *n = env->GetStringUTFChars(name, nullptr);
                is_aid = n && strcmp(n, "android_id") == 0;
                if (n) env->ReleaseStringUTFChars(name, n);
            }
            if (is_aid) return env->NewStringUTF(rng::android_id().c_str());
            return invoke_backup(env, backup, nullptr, args);  // static -> null receiver
        }
        case ID_MEDIADRM: {
            // getPropertyByteArray(String): instance. args[0]=this, args[1]=name.
            jstring name = args ? (jstring) env->GetObjectArrayElement(args, 1) : nullptr;
            bool is_dev = false;
            if (name) {
                const char *n = env->GetStringUTFChars(name, nullptr);
                is_dev = n && strcmp(n, "deviceUniqueId") == 0;
                if (n) env->ReleaseStringUTFChars(name, n);
            }
            if (is_dev) {
                const std::string &b = rng::media_drm();
                jbyteArray arr = env->NewByteArray((jsize) b.size());
                env->SetByteArrayRegion(arr, 0, (jsize) b.size(), (const jbyte *) b.data());
                return arr;
            }
            jobject thiz = env->GetObjectArrayElement(args, 0);
            jobjectArray p = env->NewObjectArray(1, env->FindClass("java/lang/Object"), nullptr);
            env->SetObjectArrayElement(p, 0, name);
            return invoke_backup(env, backup, thiz, p);
        }
        case ID_CAPTURE_CL: {
            // LoadedApk.getClassLoader(): instance, no params. Return the real
            // classloader and, once, use it to hook Play Services classes.
            jobject thiz = args ? env->GetObjectArrayElement(args, 0) : nullptr;
            jobjectArray empty = env->NewObjectArray(0, env->FindClass("java/lang/Object"), nullptr);
            jobject cl = invoke_backup(env, backup, thiz, empty);
            static bool done = false;
            if (!done && cl) { done = true; hook_play_services(env, cl); }
            return cl;
        }
    }
    return s ? env->NewStringUTF(s->c_str()) : nullptr;
}

// ---- reflection helpers ----

jclass load_app_class(JNIEnv *env, const char *dot_name) {
    jclass cl = env->GetObjectClass(g_loader);
    jmethodID load = env->GetMethodID(cl, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring n = env->NewStringUTF(dot_name);
    auto c = (jclass) env->CallObjectMethod(g_loader, load, n);
    env->DeleteLocalRef(n);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return nullptr; }
    return c;
}

jclass int_type(JNIEnv *env) {
    jclass integer = env->FindClass("java/lang/Integer");
    jfieldID t = env->GetStaticFieldID(integer, "TYPE", "Ljava/lang/Class;");
    return (jclass) env->GetStaticObjectField(integer, t);
}

void do_hook(JNIEnv *env, jclass hookerCls, jmethodID hookFn, jclass targetCls,
             const char *method, const std::vector<jclass> &params, int id) {
    if (!targetCls) return;
    jclass classCls = env->FindClass("java/lang/Class");
    jmethodID gdm = env->GetMethodID(
        classCls, "getDeclaredMethod",
        "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;");
    jobjectArray arr = env->NewObjectArray((jsize) params.size(), classCls, nullptr);
    for (size_t i = 0; i < params.size(); ++i) env->SetObjectArrayElement(arr, (jsize) i, params[i]);
    jstring n = env->NewStringUTF(method);
    jobject m = env->CallObjectMethod((jobject) targetCls, gdm, n, arr);
    env->DeleteLocalRef(n);
    env->DeleteLocalRef(arr);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return; }  // method not present
    if (!m) return;
    env->CallStaticObjectMethod(hookerCls, hookFn, m, id);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(m);
}

// Lazily hook Play Services GAID / App Set ID once the app classloader exists.
void hook_play_services(JNIEnv *env, jobject classLoader) {
    jclass clCls = env->GetObjectClass(classLoader);
    jmethodID loadClass = env->GetMethodID(clCls, "loadClass",
                                           "(Ljava/lang/String;)Ljava/lang/Class;");
    auto load = [&](const char *name) -> jclass {
        jstring s = env->NewStringUTF(name);
        auto c = (jclass) env->CallObjectMethod(classLoader, loadClass, s);
        env->DeleteLocalRef(s);
        if (env->ExceptionCheck()) { env->ExceptionClear(); return nullptr; }
        return c;
    };
    jclass appset = load("com.google.android.gms.appset.AppSetIdInfo");
    if (appset) {
        do_hook(env, g_hookerCls, g_hookFn, appset, "getId", {}, ID_APPSETID);
    }
    LOGI("play-services hooks: appset=%d", appset != nullptr);
}

}  // namespace

namespace java_hooks {

bool install(JNIEnv *env, int lsplant_fd, const char *lsplant_path, std::string dex, const Config *cfg) {
    g_cfg = cfg;

    // 1. Load liblsplant.so: first from the memfd, then from a file in the app data dir.
    void *h = nullptr;
    if (lsplant_fd >= 0) {
        android_dlextinfo info{};
        info.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
        info.library_fd = lsplant_fd;
        h = android_dlopen_ext("liblsplant.so", RTLD_NOW | RTLD_LOCAL, &info);
        if (!h) LOGW("dlopen(lsplant via memfd) failed: %s", dlerror());
    }
    if (!h && lsplant_path) {
        h = dlopen(lsplant_path, RTLD_NOW | RTLD_LOCAL);
        if (!h) LOGW("dlopen(lsplant via file) failed: %s", dlerror());
    }
    if (!h) { LOGE("could not load liblsplant"); return false; }
    LOGI("liblsplant loaded");
    lsplant_init = (init_t) dlsym(h, "_ZN7lsplant2v24InitEP7_JNIEnvRKNS0_8InitInfoE");
    lsplant_hook = (hook_t) dlsym(h, "_ZN7lsplant2v24HookEP7_JNIEnvP8_jobjectS4_S4_");
    if (!lsplant_init || !lsplant_hook) { LOGE("dlsym lsplant symbols failed"); return false; }

    // 2. Initialise LSPlant (Dobby inline hooks + ELF symbol resolver).
    g_art = new ElfImg("libart.so");
    if (!g_art->valid()) { LOGE("ElfImg(libart.so) invalid"); return false; }
    lsplant::InitInfo ii{
        .inline_hooker = InlineHooker,
        .inline_unhooker = InlineUnhooker,
        .art_symbol_resolver = [](std::string_view s) -> void * { return g_art->getSymbAddress(s); },
    };
    if (!lsplant_init(env, ii)) { LOGE("lsplant::Init failed"); return false; }
    LOGI("lsplant initialised");

    // 3. Load the callback DEX in memory.
    g_dex = std::move(dex);
    jobject bb = env->NewDirectByteBuffer((void *) g_dex.data(), (jlong) g_dex.size());
    jclass imdcl = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    jmethodID ctor = env->GetMethodID(imdcl, "<init>",
                                      "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    jclass clCls = env->FindClass("java/lang/ClassLoader");
    jmethodID getSys = env->GetStaticMethodID(clCls, "getSystemClassLoader",
                                              "()Ljava/lang/ClassLoader;");
    jobject sys = env->CallStaticObjectMethod(clCls, getSys);
    jobject loader = env->NewObject(imdcl, ctor, bb, sys);
    if (env->ExceptionCheck()) { env->ExceptionClear(); LOGE("InMemoryDexClassLoader failed"); return false; }
    g_loader = env->NewGlobalRef(loader);

    jclass hookerCls = load_app_class(env, "com.easyspoof.spoof.Hooker");
    jclass spoofCls = load_app_class(env, "com.easyspoof.spoof.Spoof");
    if (!hookerCls || !spoofCls) { LOGE("loading DEX classes failed"); return false; }

    // 4. Bind native callbacks (our .so was dlopen'd by Zygisk, not via
    //    System.loadLibrary, so name-based JNI lookup won't find it).
    JNINativeMethod hm[] = {
        {"doHook", "(Ljava/lang/reflect/Member;Ljava/lang/reflect/Method;)Ljava/lang/reflect/Method;",
         (void *) doHook}};
    JNINativeMethod sm[] = {
        {"value", "(ILjava/lang/reflect/Method;[Ljava/lang/Object;)Ljava/lang/Object;",
         (void *) spoofValue}};
    env->RegisterNatives(hookerCls, hm, 1);
    env->RegisterNatives(spoofCls, sm, 1);
    if (env->ExceptionCheck()) { env->ExceptionClear(); LOGE("RegisterNatives failed"); return false; }

    jmethodID hookFn = env->GetStaticMethodID(
        hookerCls, "hook", "(Ljava/lang/reflect/Member;I)Lcom/easyspoof/spoof/Hooker;");
    g_hookerCls = (jclass) env->NewGlobalRef(hookerCls);
    g_hookFn = hookFn;
    LOGI("dex loaded, natives bound");

    // 5. Capture the app classloader to lazily hook Play Services GAID / App Set ID.
    jclass loadedApk = env->FindClass("android/app/LoadedApk");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (loadedApk) do_hook(env, hookerCls, hookFn, loadedApk, "getClassLoader", {}, ID_CAPTURE_CL);

    LOGI("Java hooks installed (App Set ID only, Play Services lazy)");
    return true;
}

}  // namespace java_hooks
