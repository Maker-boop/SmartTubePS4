#ifndef SMARTTUBE_BOOT_LOG_H
#define SMARTTUBE_BOOT_LOG_H
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>

/* Small crash-diagnostic log. Each record is flushed immediately so a
   fatal PS4 process exit still leaves the last completed stage on disk. */
static inline void smarttube_boot_log(const char *format, ...) {
    FILE *file;
    va_list args;
    if (!format) return;
    (void)mkdir("/data/SmartTubePS4", 0700);
    file = fopen("/data/SmartTubePS4/boot.log", "ab");
    if (!file) return;
    va_start(args, format);
    (void)vfprintf(file, format, args);
    va_end(args);
    (void)fputc('\n', file);
    (void)fflush(file);
    (void)fclose(file);
}
#endif
