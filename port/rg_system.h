/* The few retro-go functions the imported engine still uses */
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#define RG_LOG_PRINTF 0
void doom_panic(const char *message) __attribute__((noreturn));
#define RG_PANIC(message) doom_panic(message)
void rg_system_vlog(int level, const char *tag, const char *format, va_list args);
static inline bool rg_extension_match(const char *path, const char *extension) { return false; }
static inline bool rg_storage_unzip_file(const char *path, const char *entry, void **data, size_t *size, int flags) {
  return false;
}
