#include <jni.h>
#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <utility>

#include "zygisk.hpp"
#include "logging.h"
#include "java_hooks.h"

using zygisk::Api;
using zygisk::AppSpecializeArgs;
using zygisk::Option;
using zygisk::ServerSpecializeArgs;

#define MODDIR "/data/adb/modules/easyspoof_zygisk"

#ifndef __NR_memfd_create
#if defined(__aarch64__)
#define __NR_memfd_create 279
#elif defined(__x86_64__)
#define __NR_memfd_create 319
#endif
#endif

// ============================ small I/O helpers ============================

static bool read_full(int fd, void *buf, size_t n) {
    auto *p = static_cast<char *>(buf);
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) return false;
        p += r; n -= (size_t) r;
    }
    return true;
}

static bool write_full(int fd, const void *buf, size_t n) {
    auto *p = static_cast<const char *>(buf);
    while (n) {
        ssize_t r = send(fd, p, n, MSG_NOSIGNAL);
        if (r <= 0) return false;
        p += r; n -= (size_t) r;
    }
    return true;
}

static std::string slurp(const std::string &path) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "";
    std::string out;
    char buf[8192];
    ssize_t r;
    while ((r = read(fd, buf, sizeof(buf))) > 0) out.append(buf, (size_t) r);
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
static bool is_target_package(const std::string &targets, const std::string &pkg) {
    if (pkg.empty()) return false;
    std::istringstream in(targets);
    std::string line;
    while (std::getline(in, line)) {
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t == "*" || t == pkg) return true;
    }
    return false;
}

// ============================ status reporting (client side) ============================

static int g_status_fd = -1;          // socket to the root companion (kept open, exempted)
static std::string g_status_path;     // <app data dir>/easyspoof_status.txt (set in post)
static std::string g_pending;         // lines produced before the data dir is known

static void append_file(const std::string &path, const char *data, size_t n) {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    (void) !write(fd, data, n);
    close(fd);
}

void es_report(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > (int) sizeof(buf) - 2) n = (int) sizeof(buf) - 2;
    buf[n++] = '\n';
    if (g_status_fd >= 0) write_full(g_status_fd, buf, (size_t) n);
    if (!g_status_path.empty()) append_file(g_status_path, buf, (size_t) n);
    else if (g_pending.size() < 8192) g_pending.append(buf, (size_t) n);
}

// ============================ root companion ============================
// Runs as root in Zygisk's companion process, so it can read the module dir regardless of
// SELinux restrictions on the (zygote / app) process.
// Request : u32 pkglen, pkg bytes, u8 abi (0=arm64, 1=x86_64)
// Response: u8 is_target; if target: u32 dexlen, dex, u32 liblen, lsplant lib
// Afterwards the client may stream text lines, appended to status.log until it closes.

static void companion_handler(int client) {
    uint32_t plen = 0;
    if (!read_full(client, &plen, 4) || plen == 0 || plen > 512) { close(client); return; }
    std::string pkg(plen, '\0');
    uint8_t abi = 0;
    if (!read_full(client, &pkg[0], plen) || !read_full(client, &abi, 1)) { close(client); return; }

    std::string logpath = MODDIR "/status.log";
    struct stat st{};
    if (stat(logpath.c_str(), &st) == 0 && st.st_size > 65536) unlink(logpath.c_str());
    int lfd = open(logpath.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    auto logline = [&](const std::string &l) {
        if (lfd >= 0) { std::string s = l + "\n"; (void) !write(lfd, s.data(), s.size()); }
    };

    std::string targets = slurp(MODDIR "/targets.txt");
    bool target = is_target_package(targets, pkg);
    logline("[companion] pkg=" + pkg + " target=" + (target ? "1" : "0") +
            " targets.txt=" + std::to_string(targets.size()) + "B");

    uint8_t t = target ? 1 : 0;
    write_full(client, &t, 1);
    if (target) {
        std::string dex = slurp(MODDIR "/spoof.dex");
        std::string lib = slurp(abi == 1 ? MODDIR "/liblsplant_x86_64.so" : MODDIR "/liblsplant_arm64.so");
        logline("[companion] spoof.dex=" + std::to_string(dex.size()) + "B lsplant=" +
                std::to_string(lib.size()) + "B");
        uint32_t dl = (uint32_t) dex.size(), ll = (uint32_t) lib.size();
        write_full(client, &dl, 4); write_full(client, dex.data(), dex.size());
        write_full(client, &ll, 4); write_full(client, lib.data(), lib.size());
        // stream of status lines from the app process
        char buf[1024];
        ssize_t r;
        while ((r = read(client, buf, sizeof(buf))) > 0 && lfd >= 0) {
            std::string s = "[" + pkg + "] ";
            s.append(buf, (size_t) r);
            (void) !write(lfd, s.data(), s.size());
        }
    }
    if (lfd >= 0) close(lfd);
    close(client);
}

REGISTER_ZYGISK_COMPANION(companion_handler)

// ============================ Zygisk module ============================

static int make_memfd(const std::string &bytes) {
    int fd = (int) syscall(__NR_memfd_create, "liblsplant.so", 1 /*MFD_CLOEXEC*/);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < bytes.size()) {
        ssize_t w = write(fd, bytes.data() + off, bytes.size() - off);
        if (w <= 0) { close(fd); return -1; }
        off += (size_t) w;
    }
    lseek(fd, 0, SEEK_SET);
    return fd;
}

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
        const char *p = env_->GetStringUTFChars(args->nice_name, nullptr);
        std::string pkg = p ? p : "";
        if (p) env_->ReleaseStringUTFChars(args->nice_name, p);

        int sock = api_->connectCompanion();
        if (sock >= 0) {
#if defined(__x86_64__)
            uint8_t abi = 1;
#else
            uint8_t abi = 0;
#endif
            uint32_t plen = (uint32_t) pkg.size();
            uint8_t t = 0;
            if (write_full(sock, &plen, 4) && write_full(sock, pkg.data(), pkg.size()) &&
                write_full(sock, &abi, 1) && read_full(sock, &t, 1) && t) {
                uint32_t dl = 0, ll = 0;
                if (read_full(sock, &dl, 4) && dl < (8u << 20)) {
                    dex_.resize(dl);
                    if (dl && !read_full(sock, &dex_[0], dl)) dex_.clear();
                }
                if (read_full(sock, &ll, 4) && ll < (16u << 20)) {
                    lib_.resize(ll);
                    if (ll && !read_full(sock, &lib_[0], ll)) lib_.clear();
                }
                is_target_ = true;
                // keep the socket for status lines
                if (api_->exemptFd(sock)) g_status_fd = sock;
            }
            if (g_status_fd < 0) close(sock);
        }

        if (!is_target_) {
            // Fallback (no companion): read directly through the module dir fd.
            int dirfd = api_->getModuleDir();
            if (dirfd >= 0) {
                auto rd = [&](const char *name) {
                    int fd = openat(dirfd, name, O_RDONLY | O_CLOEXEC);
                    std::string out;
                    if (fd >= 0) {
                        char buf[8192]; ssize_t r;
                        while ((r = read(fd, buf, sizeof(buf))) > 0) out.append(buf, (size_t) r);
                        close(fd);
                    }
                    return out;
                };
                if (is_target_package(rd("targets.txt"), pkg)) {
                    is_target_ = true;
#if defined(__x86_64__)
                    lib_ = rd("liblsplant_x86_64.so");
#else
                    lib_ = rd("liblsplant_arm64.so");
#endif
                    dex_ = rd("spoof.dex");
                }
                close(dirfd);
            }
        }

        if (is_target_) {
            LOGI("spoofing App Set ID for %s (dex=%zuB lib=%zuB)", pkg.c_str(), dex_.size(), lib_.size());
        } else {
            api_->setOption(Option::DLCLOSE_MODULE_LIBRARY);
        }
    }

    void postAppSpecialize(const AppSpecializeArgs *args) override {
        if (!is_target_) return;
        // Status file inside the app's own data dir (always writable by the app):
        //   adb shell su -c "cat /data/data/<pkg>/easyspoof_status.txt"
        std::string dd;
        if (args && args->app_data_dir) {
            const char *d = env_->GetStringUTFChars(args->app_data_dir, nullptr);
            if (d) { dd = d; env_->ReleaseStringUTFChars(args->app_data_dir, d); }
        }
        if (!dd.empty()) {
            g_status_path = dd + "/easyspoof_status.txt";
            unlink(g_status_path.c_str());
            append_file(g_status_path, g_pending.data(), g_pending.size());
            g_pending.clear();
        }
        es_report("post: begin uid=%d datadir=%s", (int) getuid(), dd.c_str());
        if (lib_.empty() || dex_.empty()) {
            LOGE("missing liblsplant/spoof.dex data");
            return;
        }
        int mfd = make_memfd(lib_);
        es_report("post: memfd=%d", mfd);
        // Fallback copy of the library in the app's data dir (used if memfd load is blocked).
        std::string libpath;
        if (!dd.empty()) {
            libpath = dd + "/easyspoof_lsplant.so";
            int fd = open(libpath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0700);
            if (fd >= 0) { (void) !write(fd, lib_.data(), lib_.size()); close(fd); }
            else { es_report("post: cannot write %s errno=%d", libpath.c_str(), errno); libpath.clear(); }
        }
        bool ok = java_hooks::install(env_, mfd, libpath.empty() ? nullptr : libpath.c_str(),
                                      std::move(dex_), nullptr);
        if (mfd >= 0) close(mfd);
        if (!libpath.empty()) unlink(libpath.c_str());
        LOGI("App Set ID hook install: %s", ok ? "OK" : "FAILED");
    }

    void preServerSpecialize(ServerSpecializeArgs *) override {
        api_->setOption(Option::DLCLOSE_MODULE_LIBRARY);
    }

private:
    Api *api_ = nullptr;
    JNIEnv *env_ = nullptr;
    bool is_target_ = false;
    std::string dex_, lib_;
};

REGISTER_ZYGISK_MODULE(SpooferModule)
