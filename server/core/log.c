#define _POSIX_C_SOURCE 200809L
#include "log.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>

static bool gLogEnabled = false;

void logEnable(void) {
    gLogEnabled = true;
}

void logLine(const char *tag, const char *format, ...) {
    if (!gLogEnabled) return;
    time_t now = time(NULL);
    struct tm local;
    char clock[16] = "";
    if (localtime_r(&now, &local)) strftime(clock, sizeof clock, "%H:%M:%S", &local);
    printf("%s [%-5s] ", clock, tag);
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    putchar('\n');
    /* Hiện ngay từng dòng, kể cả khi đầu ra được chuyển vào file hoặc pipe. */
    fflush(stdout);
}
