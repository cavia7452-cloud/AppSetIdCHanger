#include <jni.h>
#include <android/log.h>
#include <sys/system_properties.h>
#include <sys/types.h>
#include <sys/sysmacros.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "zygisk.hpp"
#include "logging.h"
#include "java_hooks.h"

using zygisk::Api;
using zygisk::AppSpecializeArgs;
using zygisk::Option;
using zygisk::ServerSpecializeArgs;

// ============================ process-global state ============================


// ============================ targeting helpers ============================

static std::string read_module_file(int dirfd, const char *name) {
    if (dirfd < 0) return "";
    int fd = openat(dirfd, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "";
    std::string out;
    char buf[4096];
    ssize_t r;
    while ((r = read(fd, buf, sizeof(buf))) > 0) out.append(buf, r);
    close(fd);
    return out;
}

static std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// targets.txt: one package per line. A line of "*" enables all apps.
static bool is_target_package(const std::string &targets, const char *pkg) {
    if (!pkg) return false;
    std::istringstream in(targets);
    std::string line;
    while (std::getline(in, line)) {
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t == "*" || t == pkg) return true;
    }
    return false;
}

// ============================ Zygisk module ============================

class SpooferModule : public zygisk::ModuleBase {
public:
    void onLoad(Api *api, JNIEnv *env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(AppSpecializeArgs *args) override {
        is_target_ = false;
        if (!args || !args->nice_name) {
            api_->setOption(Option::DLCLOSE_MODULE_LIBRARY);
            return;
        }
        const char *pkg = env_->GetStringUTFChars(args->nice_name, nullptr);
        int dirfd = api_->getModuleDir();
        std::string targets = read_module_file(dirfd, "targets.txt");
        if (is_target_package(targets, pkg)) {
            is_target_ = true;
            LOGI("spoofing App Set ID for %s", pkg ? pkg : "?");
            // Pre-open the abi-matched LSPlant lib + read the callback DEX while
            // we still have the (privileged) module-dir fd; used in post.
#if defined(__x86_64__)
            lsplant_fd_ = openat(dirfd, "liblsplant_x86_64.so", O_RDONLY);
#elif defined(__aarch64__)
            lsplant_fd_ = openat(dirfd, "liblsplant_arm64.so", O_RDONLY);
#endif
            // Zygote closes non-exempt fds during specialization; keep this one
            // alive so android_dlopen_ext can load it in postAppSpecialize.
            if (lsplant_fd_ >= 0) api_->exemptFd(lsplant_fd_);
            dex_ = read_module_file(dirfd, "spoof.dex");
        }
        if (pkg) env_->ReleaseStringUTFChars(args->nice_name, pkg);
        if (dirfd >= 0) close(dirfd);
        if (!is_target_) api_->setOption(Option::DLCLOSE_MODULE_LIBRARY);
    }

    void postAppSpecialize(const AppSpecializeArgs *) override {
        if (!is_target_) return;
        // Only the Play Services App Set ID is spoofed (LSPlant Java hook).
        // Nothing else (props, Build.*, telephony, ANDROID_ID, DRM, UA) is touched.
        if (lsplant_fd_ >= 0 && !dex_.empty()) {
            java_hooks::install(env_, lsplant_fd_, std::move(dex_), nullptr);
        }
        LOGI("hooks installed");
    }

    void preServerSpecialize(ServerSpecializeArgs *) override {
        api_->setOption(Option::DLCLOSE_MODULE_LIBRARY);
    }

private:
    Api *api_ = nullptr;
    JNIEnv *env_ = nullptr;
    bool is_target_ = false;
    int lsplant_fd_ = -1;
    std::string dex_;
};

REGISTER_ZYGISK_MODULE(SpooferModule)
