#pragma once
#include <jni.h>
#include <string>

class Config;

namespace java_hooks {
// Installs LSPlant-based Java-method hooks for telephony identifiers, ANDROID_ID,
// MediaDrm device id, WebView UA, and (lazily, via the app classloader) the
// Play Services GAID / App Set ID. Called from postAppSpecialize.
//   lsplant_fd : fd to the abi-matched liblsplant.so (opened in preAppSpecialize
//                from the module dir; loaded here via android_dlopen_ext)
//   dex        : bytes of spoof.dex (the Hooker/Spoof callback classes)
//   cfg        : resolved prop config (for webview.user_agent)
// Returns true if LSPlant initialised and hooks were installed.
bool install(JNIEnv *env, int lsplant_fd, const char *lsplant_path, std::string dex, const Config *cfg);
}  // namespace java_hooks
