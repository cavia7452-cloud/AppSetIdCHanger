#include "rng.h"

#include <fcntl.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>

namespace {

uint32_t rnd() {
    uint32_t v = 0;
    static int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0 || read(fd, &v, sizeof(v)) != (ssize_t) sizeof(v)) {
        // Fallback: not cryptographically strong, but identifiers only need to
        // look plausible and be stable per process.
        static uint32_t s = 0x9e3779b9u;
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        v = s;
    }
    return v;
}

int digit() { return (int) (rnd() % 10); }

std::string digits(int n) {
    std::string s;
    s.reserve(n);
    for (int i = 0; i < n; ++i) s += char('0' + digit());
    return s;
}

std::string hex(int n, bool upper) {
    const char *lut = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string s;
    s.reserve(n);
    for (int i = 0; i < n; ++i) s += lut[rnd() & 0xF];
    return s;
}

int luhn_check(const std::string &num) {
    int sum = 0;
    bool alt = true;
    for (int i = (int) num.size() - 1; i >= 0; --i) {
        int d = num[i] - '0';
        if (alt) { d *= 2; if (d > 9) d -= 9; }
        sum += d;
        alt = !alt;
    }
    return (10 - (sum % 10)) % 10;
}

const std::string &cache(std::string &slot, std::string (*gen)()) {
    if (slot.empty()) slot = gen();
    return slot;
}

}  // namespace

namespace rng {

const std::string &imei() {
    static std::string v;
    return cache(v, [] {
        std::string base = std::string("35847631") + digits(6);  // TAC + serial
        return base + char('0' + luhn_check(base));
    });
}

const std::string &meid() {
    static std::string v;
    return cache(v, [] { return hex(14, true); });
}

const std::string &imsi() {
    static std::string v;
    return cache(v, [] { return std::string("310260") + digits(10); });
}

const std::string &iccid() {
    static std::string v;
    return cache(v, [] {
        std::string base = std::string("8901260") + digits(11);
        return base + char('0' + luhn_check(base));
    });
}

const std::string &phone() {
    static std::string v;
    return cache(v, [] {
        char buf[16];
        int area = 200 + (int) (rnd() % 800);
        int exch = 200 + (int) (rnd() % 800);
        int sub = (int) (rnd() % 10000);
        snprintf(buf, sizeof(buf), "+1%03d%03d%04d", area, exch, sub);
        return std::string(buf);
    });
}

const std::string &serial() {
    static std::string v;
    return cache(v, [] {
        static const char *chars = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ";
        std::string s;
        for (int i = 0; i < 11; ++i) s += chars[rnd() % 34];
        return s;
    });
}

const std::string &android_id() {
    static std::string v;
    return cache(v, [] { return hex(16, false); });
}

static std::string make_uuid() {
    std::string h = hex(32, false);
    h[12] = '4';  // version 4
    static const char *var = "89ab";
    h[16] = var[rnd() & 3];
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) +
           "-" + h.substr(20, 12);
}

const std::string &gaid() {
    static std::string v;
    return cache(v, [] { return make_uuid(); });
}

const std::string &app_set_id() {
    static std::string v;
    return cache(v, [] { return make_uuid(); });
}

const std::string &media_drm() {
    static std::string v;
    return cache(v, [] {
        std::string s;
        s.resize(32);
        for (int i = 0; i < 32; ++i) s[i] = (char) (rnd() & 0xFF);
        return s;
    });
}

}  // namespace rng
