# LSPlant headers need C++20 (std::span). Only 64-bit abis ship liblsplant, but
# the module still builds for all four; Java hooks are simply skipped on 32-bit.
APP_ABI := arm64-v8a x86_64
APP_PLATFORM := android-26
# Static STL so the module .so has no external libc++_shared.so dependency.
APP_STL := c++_static
APP_CPPFLAGS := -std=c++20 -fvisibility=hidden
APP_CFLAGS := -O2 -ffunction-sections -fdata-sections -Wall
APP_LDFLAGS := -Wl,--gc-sections
