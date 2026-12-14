// Phase 2 host build: Android's log API on a Linux host, written to stderr.
#pragma once
#include <stdarg.h>
#include <stdio.h>

typedef enum android_LogPriority {
  ANDROID_LOG_UNKNOWN = 0, ANDROID_LOG_DEFAULT, ANDROID_LOG_VERBOSE, ANDROID_LOG_DEBUG,
  ANDROID_LOG_INFO, ANDROID_LOG_WARN, ANDROID_LOG_ERROR, ANDROID_LOG_FATAL, ANDROID_LOG_SILENT
} android_LogPriority;

static inline const char* dai_host_log_level(int priority) {
  static const char* const kNames = "?dVDIWEFS";
  static char name[2];
  name[0] = (priority >= 0 && priority <= 8) ? kNames[priority] : '?';
  return name;
}

static inline int __android_log_write(int priority, const char* tag, const char* text) {
  return fprintf(stderr, "%s/%s: %s\n", dai_host_log_level(priority), tag ? tag : "", text ? text : "");
}

static inline int __android_log_vprint(int priority, const char* tag, const char* format, va_list args) {
  char text[4096];
  vsnprintf(text, sizeof(text), format, args);
  return __android_log_write(priority, tag, text);
}

__attribute__((format(printf, 3, 4)))
static inline int __android_log_print(int priority, const char* tag, const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int written = __android_log_vprint(priority, tag, format, args);
  va_end(args);
  return written;
}
