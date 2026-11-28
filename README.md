> **App Set ID-only variant (v2.3.0):** this build hooks ONLY `AppSetIdInfo.getId()` (Play services App Set ID).
> Props, Build.*, telephony, ANDROID_ID, MediaDrm, WebView UA, GAID and scope are no longer touched.

# EasySpoof (Zygisk)

A **standalone Zygisk module** for per-app **device-identity spoofing** on rooted Android /
Android emulators (BlueStacks, etc.). It makes a chosen app believe it's running on a different
device — default **Google Pixel 7 Pro / Android 15** — instead of the real or emulator hardware.

It runs as native code injected into target apps by Magisk's Zygisk and spoofs at the **libc + ART
level**, so it needs **no LSPosed/Xposed framework**. The module source lives in [`zygisk/`](zygisk/).

> This is a reworked fork of **[Manokit/jorkSpoofer](https://github.com/Manokit/jorkSpoofer)** — its
> LSPosed/Xposed + Magisk spoofer re-implemented as a single standalone **Zygisk** module and cleaned up.

---

## What was reimplemented (vs the original)

The original `Manokit/jorkSpoofer` does its spoofing as an **LSPosed/Xposed** module — Java-API hooks
that require the LSPosed (now Vector) framework, plus an optional Magisk module that `resetprop`s
properties system-wide at boot. This fork keeps the same idea and device profiles but **rewrites the
whole thing in native C++ as one Zygisk module**:

| | Original (Manokit/jorkSpoofer) | This fork |
|---|---|---|
| Delivery | LSPosed/Xposed module (+ optional Magisk boot-prop) | single standalone **Zygisk** module |
| Framework needed | LSPosed / Vector (Xposed) | none — just Magisk + Zygisk |
| Hooking | Java-API hooks via Xposed | native: **Dobby** inline (libc) + **LSPlant** (ART) + JNI |
| Native `__system_property_get` (C/C++ reads) | ❌ not covered (Java only) | ✅ covered (Dobby inline hook of libc) |
| `Build.SUPPORTED_ABIS` (x86 leak) | ❌ left exposed | ✅ spoofed to arm64 |
| Per-app targeting | LSPosed scope UI | `targets.txt` in the module dir |
| Scope | system-wide (Magisk) or per-app (LSPosed) | strictly per-app (only listed packages) |

**Concretely, what was re-implemented:**
- **`ConfigManager.java` → `config.cpp`** — device profiles, the `PROFILE_*`→`ro.*` key map (with the
  legacy/real key-name mismatches fixed), partition-namespace expansion and derived security props.
- **`RandomGenerator.java` → `rng.cpp`** — IMEI/MEID/IMSI/ICCID/phone/ANDROID_ID/serial generators
  (valid Luhn for IMEI/ICCID).
- **All the Xposed hooks** re-done without Xposed: `Build.*` via JNI field writes; system properties
  via **Dobby** inline hooks of libc; telephony / ANDROID_ID / MediaDrm / WebView UA / GAID / App Set
  ID via **LSPlant** ART hooks driven by a small callback DEX loaded at runtime.
- **New native coverage** the Xposed version couldn't reach: native `__system_property_get` /
  `__system_property_read_callback` reads, and `Build.SUPPORTED_ABIS`.
- **Self-contained build** (`ndk-build` + `d8`, no Gradle, vendored prebuilts) and a cleaned-up repo.

---

## What it spoofs

| Surface | How |
|---|---|
| System properties — native `__system_property_get` **and** Java `SystemProperties.get` | **Dobby** inline hook of libc `__system_property_get` / `__system_property_read_callback` |
| `Build.*` fields (MODEL, BRAND, MANUFACTURER, FINGERPRINT, …) incl. `SUPPORTED_ABIS` | direct JNI `SetStaticObjectField` |
| Telephony: `getImei`/`getDeviceId`/`getMeid`/`getSubscriberId`/`getSimSerialNumber`/`getLine1Number` | **LSPlant** Java-method hook → generated IMEI/MEID/IMSI/ICCID/phone |
| `Settings.Secure ANDROID_ID` | LSPlant hook (other settings keys pass through) |
| `MediaDrm` Widevine `deviceUniqueId` | LSPlant hook (other properties pass through) |
| `WebSettings.getDefaultUserAgent` | LSPlant hook → profile UA |
| GAID (`AdvertisingIdClient$Info`) / App Set ID — Play Services classes | LSPlant hook, installed lazily once the app classloader exists |
| BlueStacks/emulator props (`bst.*`, `bluestacks.*`, `vbox.*`, `*.qemu*`) | hidden (returned empty) |

> `Build.VERSION.SDK_INT` / `RELEASE` are deliberately **not** rewritten as Java fields (apps branch
> on them to choose which OS APIs exist; lying crashes them). They're spoofed only at the property
> layer via `ro.build.version.*`.

**Verified live** on a rooted BlueStacks **Android 11** instance: a scoped app reported
`MODEL=Pixel 7 Pro`, `SUPPORTED_ABIS=[arm64-v8a,…]`, a valid spoofed IMEI/ANDROID_ID, the Pixel UA,
and spoofed `SystemProperties.get(...)` values, with logs `native prop inline-hooks (dobby): 2/2`
and `Java hooks installed …`.

### What it does **not** do
- **It does not bypass Google Play Integrity / SafetyNet.** Those are cryptographic attestations
  (BASIC/DEVICE/STRONG) from Google Play Services, not plain device properties — identity spoofing
  alone won't satisfy apps that gate features on Play Integrity. That needs a dedicated Play-Integrity
  module (+ a valid keybox) and is out of scope here.
- 32-bit app processes: native prop/Build spoofing builds for `arm64-v8a` + `x86_64` only, and the
  LSPlant Java hooks are 64-bit only.

---

## Requirements

### Runtime (device)
- **Magisk** (or KernelSU) with **Zygisk** enabled. Where stock Zygisk doesn't inject (common on
  emulators), flash **ReZygisk** / ZygiskNext.
- Android **8.1+**. For Zygisk injection on **BlueStacks**, the instance's kernel must allow `ptrace`
  of init — **Android 11/13 work; Android 9 (Pie64) does not** (its kernel blocks `ptrace(pid 1)`,
  so ptrace-based Zygisk can't attach).

### Build (host)
- **Android NDK r26+** (the native module builds with `ndk-build` — no Gradle)
- **JDK 17** + **Android SDK** (platform-34, build-tools-34) — for the callback DEX (`d8`)
- Windows PowerShell (`build.ps1`); the C++/Java itself is portable
- **Vendored prebuilts (already in the repo):**
  - LSPlant — `zygisk/module/liblsplant_*.so` (loaded at runtime via `android_dlopen_ext`)
  - Dobby — `zygisk/jni/third_party/dobby/libs/**/libdobby.a` (static, linked in)
  - Zygisk API header — `zygisk/jni/zygisk.hpp`

---

## Build

```powershell
$env:ANDROID_NDK_HOME = "C:\path\to\ndk\26.x"   # if not at the default location
./zygisk/build.ps1
# -> zygisk/dist/EasySpoof-Zygisk-v2.x.x.zip
```

`build.ps1` runs `ndk-build` (both ABIs), compiles the callback DEX with `d8`, and zips a flashable
module. The `.so` is built with `APP_STL := c++_static`, so it has no `libc++_shared.so` dependency
and loads cleanly when Zygisk `dlopen`s it. The build is self-contained (no external dirs needed).

## Install & use

1. In Magisk, enable **Zygisk** (or flash **ReZygisk**) and reboot.
2. Flash `zygisk/dist/EasySpoof-Zygisk-*.zip` as a Magisk module, reboot.
3. **Choose target apps** — `/data/adb/modules/easyspoof_zygisk/targets.txt`, one package per line
   (`*` = all apps; use with care). Force-stop + relaunch a target app to apply.
4. **Choose the spoofed device** — `/data/adb/modules/easyspoof_zygisk/profile.conf`
   (`PROFILE_*` keys; defaults to Pixel 7 Pro). Plain `ro.*`/`gsm.*`/… lines also pass through.

Verify: `adb logcat | grep EasySpoof-Zygisk` → expect `spoofing <pkg>`,
`native prop inline-hooks (dobby): 2/2`, `Java hooks installed …`.
(`adb getprop` will **not** reflect spoofing — Zygisk only injects apps, not the shell.)

---

## How it works

```
Magisk + Zygisk
   └─ libeasyspoof.so  (zygisk/jni/)
        preAppSpecialize   read targets.txt + profile.conf from the module dir; if the package is a
                           target: build Config, exempt+open the liblsplant fd, read spoof.dex
        postAppSpecialize  spoof Build.* (JNI) → Dobby inline-hook libc prop fns →
                           load liblsplant via android_dlopen_ext → LSPlant-hook
                           telephony / ANDROID_ID / MediaDrm / WebView / (lazy) GAID+AppSetId
```

- `module.cpp` — Zygisk entry, targeting, Build.* JNI spoof, Dobby native prop hooks.
- `config.cpp` — device profile: embedded Pixel 7 Pro defaults + `profile.conf` overlay + namespace
  expansion + derived security props.
- `rng.cpp` — valid random identifier generators (IMEI/ICCID with Luhn, etc.).
- `java_hooks.cpp` — loads LSPlant, the callback DEX, and installs the Java-method hooks.
- `elf_img.cpp` — libart symbol resolver for LSPlant (reads `.dynsym` + `.symtab`).
- `module/java/` — `Hooker` / `Spoof` callback classes, compiled to `spoof.dex` at build time.

## Repo layout

```
zygisk/
  jni/         native source + third_party/ (Dobby, LSPlant header, zygisk.hpp)
  module/      packaged files: module.prop, customize.sh, targets.txt, profile.conf,
               META-INF installer, java/ (callback classes), liblsplant_*.so
  build.ps1    ndk-build + d8 + zip
  dist/        built flashable zip (git-ignored)
```

## Credits / License

- Fork of **[Manokit/jorkSpoofer](https://github.com/Manokit/jorkSpoofer)** — the LSPosed/Xposed +
  Magisk device spoofer this project re-implements as a standalone Zygisk module. The device-profile
  / spoofing logic (`config.cpp`, `rng.cpp`) is ported from it.
- `Manokit/jorkSpoofer` is itself forked from
  [DeviceSpoofLab-Hooks](https://github.com/yubunus/DeviceSpoofLab-Hooks) by yubunus.
- Built on [LSPlant](https://github.com/LSPosed/LSPlant) (ART method hooking) and
  [Dobby](https://github.com/jmpews/Dobby) (inline hooking); Zygisk API by [Magisk](https://github.com/topjohnwu/Magisk).

See [LICENSE](LICENSE).
