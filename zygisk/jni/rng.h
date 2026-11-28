#pragma once
#include <string>

// Random device-identifier generators, ported from RandomGenerator.java.
// Values are generated once per process and cached.
namespace rng {
const std::string &imei();        // 15 digits, valid Luhn (Google TAC 35847631)
const std::string &meid();        // 14 hex
const std::string &imsi();        // 310260 + 10 digits
const std::string &iccid();       // 8901260 + 11 digits + Luhn
const std::string &phone();       // +1XXXXXXXXXX
const std::string &serial();      // 11 alnum
const std::string &android_id();  // 16 hex
const std::string &gaid();        // UUID v4 (Google Advertising ID)
const std::string &app_set_id();  // UUID v4, distinct from gaid()
const std::string &media_drm();   // 32 raw bytes (Widevine device unique id)
}  // namespace rng
