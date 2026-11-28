#include "config.h"

#include <cstring>
#include <sstream>
#include <vector>

namespace {

// BlueStacks / emulator property prefixes that must be hidden from target apps.
// Mirrors SystemPropertiesHooks.EMULATOR_PROPERTY_PREFIXES.
const char *const kEmulatorPrefixes[] = {
    "bst.", "persist.bst.", "bluestacks.", "persist.bluestacks.",
    "vbox.", "persist.vbox.", "ro.kernel.qemu", "ro.boot.qemu",
    "init.svc.bst", "init.svc.bluestacks",
};

// Partition namespaces used for property expansion (mirrors props.sh).
const char *const kPartitions[] = {
    "product", "system", "system_ext", "vendor",
    "vendor_dlkm", "odm", "bootimage", "system_dlkm",
};

// PROFILE_* (profile.conf) key -> ro.* property key.
// Accepts both legacy and real key names (e.g. PROFILE_FINGERPRINT and
// PROFILE_BUILD_FINGERPRINT, PROFILE_VERSION_SDK and PROFILE_BUILD_VERSION_SDK).
struct KV { const char *k; const char *v; };
const KV kProfileKeyMap[] = {
    {"PROFILE_BRAND", "ro.product.brand"},
    {"PROFILE_MANUFACTURER", "ro.product.manufacturer"},
    {"PROFILE_MODEL", "ro.product.model"},
    {"PROFILE_NAME", "ro.product.name"},
    {"PROFILE_PRODUCT", "ro.product.name"},
    {"PROFILE_DEVICE", "ro.product.device"},
    {"PROFILE_BOARD", "ro.product.board"},
    {"PROFILE_HARDWARE", "ro.hardware"},
    {"PROFILE_PLATFORM", "ro.board.platform"},
    // build — accept both legacy (PROFILE_FINGERPRINT) and real (PROFILE_BUILD_FINGERPRINT)
    {"PROFILE_FINGERPRINT", "ro.build.fingerprint"},
    {"PROFILE_BUILD_FINGERPRINT", "ro.build.fingerprint"},
    {"PROFILE_BUILD_ID", "ro.build.id"},
    {"PROFILE_BUILD_DISPLAY", "ro.build.display.id"},
    {"PROFILE_BUILD_INCREMENTAL", "ro.build.version.incremental"},
    {"PROFILE_BUILD_TYPE", "ro.build.type"},
    {"PROFILE_BUILD_TAGS", "ro.build.tags"},
    {"PROFILE_BUILD_DESCRIPTION", "ro.build.description"},
    {"PROFILE_BUILD_PRODUCT", "ro.build.product"},
    {"PROFILE_BUILD_DEVICE", "ro.build.device"},
    {"PROFILE_BUILD_FLAVOR", "ro.build.flavor"},
    {"PROFILE_BUILD_CHARACTERISTICS", "ro.build.characteristics"},
    // version — accept both shapes
    {"PROFILE_VERSION_RELEASE", "ro.build.version.release"},
    {"PROFILE_BUILD_VERSION_RELEASE", "ro.build.version.release"},
    {"PROFILE_VERSION_SDK", "ro.build.version.sdk"},
    {"PROFILE_BUILD_VERSION_SDK", "ro.build.version.sdk"},
    {"PROFILE_VERSION_CODENAME", "ro.build.version.codename"},
    {"PROFILE_SECURITY_PATCH", "ro.build.version.security_patch"},
    {"PROFILE_BUILD_VERSION_SECURITY_PATCH", "ro.build.version.security_patch"},
    // cpu
    {"PROFILE_CPU_ABI", "ro.product.cpu.abi"},
    {"PROFILE_CPU_ABI_LIST", "ro.product.cpu.abilist"},
    {"PROFILE_CPU_ABI_LIST_64", "ro.product.cpu.abilist64"},
    {"PROFILE_CPU_ABI_LIST_32", "ro.product.cpu.abilist32"},
    {"PROFILE_LCD_DENSITY", "ro.sf.lcd_density"},
    {"PROFILE_FIRST_API_LEVEL", "ro.product.first_api_level"},
    // gl / hardware specs
    {"PROFILE_GL_RENDERER", "gl.renderer"},
    {"PROFILE_GL_VENDOR", "gl.vendor"},
    {"PROFILE_GL_VERSION", "gl.version"},
    {"PROFILE_CPU_CORES", "hardware.cpu_cores"},
    {"PROFILE_RAM_GB", "hardware.ram_gb"},
    // boot / serial
    {"PROFILE_BOOTLOADER", "ro.bootloader"},
    {"PROFILE_BOOT_HARDWARE", "ro.boot.hardware"},
    {"PROFILE_SERIAL", "SERIAL_NUMBER"},
};

std::string strip(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    s = s.substr(a, b - a + 1);
    if (s.size() >= 2 &&
        ((s.front() == '"' && s.back() == '"') ||
         (s.front() == '\'' && s.back() == '\''))) {
        s = s.substr(1, s.size() - 2);
    }
    return s;
}

bool starts_with(const char *s, const char *prefix) {
    return std::strncmp(s, prefix, std::strlen(prefix)) == 0;
}

}  // namespace

void Config::put_if_absent(const char *k, const std::string &v) {
    props_.emplace(k, v);
}

const char *Config::get(const char *key) const {
    auto it = props_.find(key);
    return it == props_.end() ? nullptr : it->second.c_str();
}

bool Config::spoof_value(const char *name, std::string &out) const {
    if (name == nullptr) return false;
    for (const char *p : kEmulatorPrefixes) {
        if (starts_with(name, p)) { out.clear(); return true; }  // hide
    }
    auto it = props_.find(name);
    if (it != props_.end()) { out = it->second; return true; }
    return false;
}

void Config::load(const std::string &raw_profile) {
    load_defaults();
    if (!raw_profile.empty()) overlay_profile(raw_profile);
    expand_namespaces();
    generate_derived();
}

void Config::overlay_profile(const std::string &raw) {
    std::istringstream in(raw);
    std::string line;
    while (std::getline(in, line)) {
        std::string t = strip(line);
        if (t.empty() || t[0] == '#') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string key = strip(t.substr(0, eq));
        std::string val = strip(t.substr(eq + 1));

        // PROFILE_* keys get translated; ro.*/persist.*/gsm.*/... pass through.
        const char *ro = nullptr;
        for (const auto &m : kProfileKeyMap) {
            if (key == m.k) { ro = m.v; break; }
        }
        if (ro) {
            props_[ro] = val;
        } else if (starts_with(key.c_str(), "ro.") || starts_with(key.c_str(), "persist.") ||
                   starts_with(key.c_str(), "gsm.") || starts_with(key.c_str(), "dalvik.") ||
                   starts_with(key.c_str(), "sys.") || starts_with(key.c_str(), "webview.") ||
                   starts_with(key.c_str(), "screen.") || starts_with(key.c_str(), "gl.") ||
                   starts_with(key.c_str(), "hardware.")) {
            props_[key] = val;
        }
    }
}

void Config::expand_namespaces() {
    // ro.product.<part>.<prop> from ro.product.<prop>
    const char *productProps[] = {"brand", "manufacturer", "model", "name", "device"};
    for (const char *prop : productProps) {
        auto it = props_.find(std::string("ro.product.") + prop);
        if (it == props_.end()) continue;
        for (const char *part : kPartitions) {
            put_if_absent((std::string("ro.product.") + part + "." + prop).c_str(), it->second);
        }
    }
    // fingerprint across partitions
    auto fp = props_.find("ro.build.fingerprint");
    if (fp != props_.end()) {
        for (const char *part : kPartitions) {
            put_if_absent((std::string("ro.") + part + ".build.fingerprint").c_str(), fp->second);
        }
        put_if_absent("ro.product.build.fingerprint", fp->second);
    }
    // version.release across partitions
    auto rel = props_.find("ro.build.version.release");
    if (rel != props_.end()) {
        const char *parts[] = {"vendor", "vendor_dlkm", "odm", "bootimage", "system_dlkm"};
        for (const char *part : parts) {
            put_if_absent((std::string("ro.") + part + ".build.version.release").c_str(), rel->second);
            put_if_absent((std::string("ro.") + part + ".build.version.release_or_codename").c_str(), rel->second);
        }
        put_if_absent("ro.build.version.release_or_codename", rel->second);
    }
    auto sdk = props_.find("ro.build.version.sdk");
    if (sdk != props_.end()) put_if_absent("ro.product.build.version.sdk", sdk->second);
    auto inc = props_.find("ro.build.version.incremental");
    if (inc != props_.end()) put_if_absent("ro.product.build.version.incremental", inc->second);
    auto bt = props_.find("ro.build.type");
    if (bt != props_.end()) put_if_absent("ro.product.build.type", bt->second);
    auto tg = props_.find("ro.build.tags");
    if (tg != props_.end()) put_if_absent("ro.product.build.tags", tg->second);
    auto bid = props_.find("ro.build.id");
    if (bid != props_.end()) put_if_absent("ro.product.build.id", bid->second);
}

void Config::generate_derived() {
    // Security defaults (make it look unrooted / non-emulator).
    put_if_absent("ro.debuggable", "0");
    put_if_absent("ro.secure", "1");
    put_if_absent("ro.adb.secure", "1");
    put_if_absent("ro.build.selinux", "0");
    put_if_absent("ro.boot.verifiedbootstate", "green");
    put_if_absent("ro.boot.flash.locked", "1");
    put_if_absent("ro.boot.vbmeta.device_state", "locked");
    put_if_absent("ro.boot.warranty_bit", "0");
    put_if_absent("sys.oem_unlock_allowed", "0");
    put_if_absent("ro.boot.veritymode", "enforcing");
    put_if_absent("ro.crypto.state", "encrypted");
    put_if_absent("ro.kernel.qemu", "0");
    put_if_absent("ro.boot.qemu", "0");
    // ADB hiding
    put_if_absent("persist.sys.usb.config", "mtp");
    put_if_absent("sys.usb.config", "mtp");
    put_if_absent("sys.usb.state", "mtp");
    put_if_absent("service.adb.root", "0");
    put_if_absent("init.svc.adbd", "stopped");
}

void Config::load_defaults() {
    // Pixel 7 Pro (cheetah) / Android 15 — ported from ConfigManager.getEmbeddedDefaults().
    static const KV kDefaults[] = {
        {"ro.product.brand", "google"},
        {"ro.product.manufacturer", "Google"},
        {"ro.product.model", "Pixel 7 Pro"},
        {"ro.product.name", "cheetah"},
        {"ro.product.device", "cheetah"},
        {"ro.product.board", "cheetah"},
        {"ro.hardware", "cheetah"},
        {"ro.board.platform", "gs201"},

        {"ro.build.fingerprint", "google/cheetah/cheetah:15/AP4A.241205.013/12621605:user/release-keys"},
        {"ro.build.id", "AP4A.241205.013"},
        {"ro.build.display.id", "AP4A.241205.013"},
        {"ro.build.version.incremental", "12621605"},
        {"ro.build.type", "user"},
        {"ro.build.tags", "release-keys"},
        {"ro.build.description", "cheetah-user 15 AP4A.241205.013 12621605 release-keys"},
        {"ro.build.product", "cheetah"},
        {"ro.build.device", "cheetah"},
        {"ro.build.characteristics", "nosdcard"},
        {"ro.build.flavor", "cheetah-user"},

        {"ro.build.version.release", "15"},
        {"ro.build.version.release_or_codename", "15"},
        {"ro.build.version.sdk", "35"},
        {"ro.build.version.codename", "REL"},
        {"ro.build.version.security_patch", "2024-12-05"},

        {"ro.vendor.build.version.release", "15"},
        {"ro.odm.build.version.release", "15"},

        // Security
        {"ro.debuggable", "0"},
        {"ro.secure", "1"},
        {"ro.adb.secure", "1"},
        {"ro.build.selinux", "0"},
        {"ro.boot.verifiedbootstate", "green"},
        {"ro.boot.flash.locked", "1"},
        {"ro.boot.vbmeta.device_state", "locked"},
        {"ro.boot.warranty_bit", "0"},
        {"sys.oem_unlock_allowed", "0"},
        {"ro.boot.veritymode", "enforcing"},
        {"ro.crypto.state", "encrypted"},
        {"ro.kernel.qemu", "0"},
        {"ro.boot.qemu", "0"},

        // ADB hiding
        {"persist.sys.usb.config", "mtp"},
        {"sys.usb.config", "mtp"},
        {"sys.usb.state", "mtp"},
        {"service.adb.root", "0"},
        {"init.svc.adbd", "stopped"},

        // Hardware / CPU (closes the x86 abilist leak)
        {"ro.boot.hardware", "cheetah"},
        {"ro.boot.hardware.vulkan", "mali"},
        {"ro.boot.mode", "normal"},
        {"ro.product.cpu.abi", "arm64-v8a"},
        {"ro.product.cpu.abilist", "arm64-v8a,armeabi-v7a,armeabi"},
        {"ro.product.cpu.abilist64", "arm64-v8a"},
        {"ro.product.cpu.abilist32", "armeabi-v7a,armeabi"},
        {"ro.arch", "arm64"},
        {"ro.sf.lcd_density", "512"},
        {"ro.treble.enabled", "true"},
        {"ro.product.first_api_level", "33"},

        {"ro.hardware.vulkan", "mali"},
        {"ro.hardware.gralloc", "gs201"},
        {"ro.hardware.egl", "mali"},
        {"ro.soc.model", "gs201"},
        {"ro.soc.manufacturer", "Google"},

        {"dalvik.vm.heapsize", "576m"},

        // GL
        {"gl.renderer", "Mali-G710 MC10"},
        {"gl.vendor", "ARM"},

        // Hardware specs
        {"hardware.cpu_cores", "8"},
        {"hardware.ram_gb", "12"},

        // Carrier / GSM
        {"gsm.operator.alpha", "T-Mobile"},
        {"gsm.operator.numeric", "310260"},
        {"gsm.sim.operator.alpha", "T-Mobile"},
        {"gsm.sim.operator.numeric", "310260"},
        {"gsm.sim.operator.iso-country", "us"},
        {"persist.sys.timezone", "America/Los_Angeles"},

        {"webview.user_agent",
         "Mozilla/5.0 (Linux; Android 15; Pixel 7 Pro) AppleWebKit/537.36 "
         "(KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"},
    };
    props_.reserve(256);
    for (const auto &kv : kDefaults) props_[kv.k] = kv.v;
}
