#define _POSIX_C_SOURCE 200809L
#include "util.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/random.h>
#include <time.h>

enum {
    MS_PER_SECOND = 1000,
    NS_PER_MS = 1000000,
    RANDOM_HEX_MAX_BYTES = 64
};

static bool gLogEnabled = false;

uint64_t appNowMs(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (uint64_t)now.tv_sec * MS_PER_SECOND + (uint64_t)(now.tv_nsec / NS_PER_MS);
}

void appRandomBytes(void *buffer, size_t length) {
    /* Không dùng rand(): biết giờ khởi động server là đoán được cả dãy số, kể cả token.
     * Với tối đa 256 byte, getrandom() luôn trả đủ trong một lần gọi. */
    if (getrandom(buffer, length, 0) != (ssize_t)length) {
        perror("getrandom");
        abort();
    }
}

void appRandomHex(char *out, size_t byteCount) {
    unsigned char bytes[RANDOM_HEX_MAX_BYTES];
    if (byteCount > sizeof bytes) byteCount = sizeof bytes;
    appRandomBytes(bytes, byteCount);
    /* Mỗi byte thành hai ký tự hex. */
    for (size_t i = 0; i < byteCount; i++) sprintf(out + 2 * i, "%02x", bytes[i]);
    out[2 * byteCount] = '\0';
}

json_object *jsonUserId(UserId user) {
    char idText[sizeof "18446744073709551615"];
    snprintf(idText, sizeof idText, "%" PRIu64, (uint64_t)user);
    return json_object_new_string(idText);
}

const char *jsonStringField(json_object *payload, const char *key) {
    json_object *value = NULL;
    if (!payload || !json_object_object_get_ex(payload, key, &value) ||
        !json_object_is_type(value, json_type_string)) {
        return NULL;
    }
    return json_object_get_string(value);
}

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
