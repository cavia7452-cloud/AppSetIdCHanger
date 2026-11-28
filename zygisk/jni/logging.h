#pragma once
#include <android/log.h>

#define LOG_TAG "EasySpoof-Zygisk"

// Defined in module.cpp: also forwards the line to the root companion, which appends it to
// /data/adb/modules/easyspoof_zygisk/status.log (works even when logcat shows nothing).
void es_report(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGI(...) do { __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__); es_report(__VA_ARGS__); } while (0)
#define LOGW(...) do { __android_log_print(ANDROID_LOG_WARN,  LOG_TAG, __VA_ARGS__); es_report(__VA_ARGS__); } while (0)
#define LOGE(...) do { __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__); es_report("ERROR: " __VA_ARGS__); } while (0)
