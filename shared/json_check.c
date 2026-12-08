#include "json_check.h"
#include <string.h>

/*
 * Bảng byte dẫn UTF-8 (RFC 3629):
 *
 *   Byte dẫn   Số byte   Dạng nhị phân
 *   00..7F     1         0xxxxxxx                              (ASCII)
 *   C2..DF     2         110xxxxx 10xxxxxx
 *   E0..EF     3         1110xxxx 10xxxxxx 10xxxxxx
 *   F0..F4     4         11110xxx 10xxxxxx 10xxxxxx 10xxxxxx
 *
 * 80..BF chỉ được làm byte nối; C0, C1 và F5..FF không bao giờ hợp lệ.
 */
enum {
    UTF8_FIRST_MULTIBYTE = 0x80,
    UTF8_TWO_BYTE_MIN_LEAD = 0xC2,
    UTF8_TWO_BYTE_MAX_LEAD = 0xDF,
    UTF8_THREE_BYTE_MIN_LEAD = 0xE0,
    UTF8_THREE_BYTE_MAX_LEAD = 0xEF,
    UTF8_FOUR_BYTE_MIN_LEAD = 0xF0,
    UTF8_FOUR_BYTE_MAX_LEAD = 0xF4,
    /* Byte nối có dạng 10xxxxxx: hai bit cao là 10. */
    UTF8_CONTINUATION_MASK = 0xC0,
    UTF8_CONTINUATION_PREFIX = 0x80,
    /* Ngưỡng byte thứ hai loại overlong, surrogate (U+D800..DFFF) và > U+10FFFF. */
    UTF8_OVERLONG_THREE_LEAD = 0xE0,
    UTF8_THREE_BYTE_MIN_SECOND = 0xA0,
    UTF8_SURROGATE_LEAD = 0xED,
    UTF8_SURROGATE_MIN_SECOND = 0xA0,
    UTF8_OVERLONG_FOUR_LEAD = 0xF0,
    UTF8_FOUR_BYTE_MIN_SECOND = 0x90,
    UTF8_MAX_LEAD_MAX_SECOND = 0x8F,
    /* Byte nhỏ hơn 0x20 là ký tự điều khiển, JSON cấm xuất hiện thô trong chuỗi. */
    FIRST_PRINTABLE_BYTE = 0x20
};

/* Chuỗi escape "\u0000" (bỏ dấu '\' đã đọc) mà json-c vẫn chấp nhận. */
static const char NUL_ESCAPE[] = "u0000";
#define NUL_ESCAPE_LENGTH (sizeof(NUL_ESCAPE) - 1)

/* Số byte của ký tự theo byte dẫn, hoặc 0 khi byte dẫn không hợp lệ. */
static size_t utf8LengthFromLead(uint8_t lead) {
    if (lead < UTF8_FIRST_MULTIBYTE) return 1;
    if (lead >= UTF8_TWO_BYTE_MIN_LEAD && lead <= UTF8_TWO_BYTE_MAX_LEAD) return 2;
    if (lead >= UTF8_THREE_BYTE_MIN_LEAD && lead <= UTF8_THREE_BYTE_MAX_LEAD) return 3;
    if (lead >= UTF8_FOUR_BYTE_MIN_LEAD && lead <= UTF8_FOUR_BYTE_MAX_LEAD) return 4;
    return 0;
}

size_t utf8CharLength(const uint8_t *text, size_t available) {
    if (!text || available == 0) return 0;
    uint8_t lead = text[0];
    size_t length = utf8LengthFromLead(lead);
    if (length == 0 || length > available) return 0;

    for (size_t i = 1; i < length; i++) {
        if ((text[i] & UTF8_CONTINUATION_MASK) != UTF8_CONTINUATION_PREFIX) return 0;
    }
    if (length == 1) return 1;

    /* Byte thứ hai quyết định ký tự có bị mã hóa thừa byte hay nằm ngoài dải. */
    uint8_t second = text[1];
    if (lead == UTF8_OVERLONG_THREE_LEAD && second < UTF8_THREE_BYTE_MIN_SECOND) return 0;
    if (lead == UTF8_SURROGATE_LEAD && second >= UTF8_SURROGATE_MIN_SECOND) return 0;
    if (lead == UTF8_OVERLONG_FOUR_LEAD && second < UTF8_FOUR_BYTE_MIN_SECOND) return 0;
    if (lead == UTF8_FOUR_BYTE_MAX_LEAD && second > UTF8_MAX_LEAD_MAX_SECOND) return 0;
    return length;
}

static bool isDigit(uint8_t byte) {
    return byte >= '0' && byte <= '9';
}

/* Bỏ qua dãy chữ số liên tiếp bắt đầu tại index, trả về vị trí sau chữ số cuối. */
static size_t skipDigits(const uint8_t *text, size_t index, size_t length) {
    while (index < length && isDigit(text[index])) index++;
    return index;
}

/**
 * @brief Đo độ dài một số JSON nằm ở đầu @p text.
 *
 * json-c vẫn nhận số có chữ số 0 ở đầu hoặc phần thập phân rỗng ngay cả ở chế
 * độ strict, nên số được kiểm tra theo ngữ pháp JSON tại đây trước.
 *
 * @param[in] text Dãy byte bắt đầu bằng '-' hoặc một chữ số.
 * @param[in] length Số byte còn lại tính từ @p text.
 * @return Độ dài của số, hoặc 0 khi đó không phải số JSON hợp lệ.
 */
static size_t numberLength(const uint8_t *text, size_t length) {
    size_t i = text[0] == '-';
    if (i == length || !isDigit(text[i])) return 0;
    if (text[i++] == '0') {
        if (i < length && isDigit(text[i])) return 0;
    } else {
        i = skipDigits(text, i, length);
    }
    if (i < length && text[i] == '.') {
        if (++i == length || !isDigit(text[i])) return 0;
        i = skipDigits(text, i, length);
    }
    if (i < length && (text[i] == 'e' || text[i] == 'E')) {
        i++;
        if (i < length && (text[i] == '+' || text[i] == '-')) i++;
        if (i == length || !isDigit(text[i])) return 0;
        i = skipDigits(text, i, length);
    }
    return i;
}

/* Trạng thái khi quét thân JSON: đang trong chuỗi, vừa gặp '\' và độ sâu lồng. */
typedef struct {
    bool quoted;
    bool escaped;
    int depth;
} JsonScan;

/**
 * @brief Xử lý một byte nằm bên trong chuỗi JSON.
 * @return false khi gặp ký tự điều khiển thô hoặc escape "\u0000".
 */
static bool scanQuotedByte(JsonScan *scan, const uint8_t *body, size_t index, size_t length) {
    uint8_t byte = body[index];
    if (byte < FIRST_PRINTABLE_BYTE) return false;
    if (scan->escaped) {
        if (length - index >= NUL_ESCAPE_LENGTH &&
            memcmp(body + index, NUL_ESCAPE, NUL_ESCAPE_LENGTH) == 0) {
            return false;
        }
        scan->escaped = false;
    } else if (byte == '\\') {
        scan->escaped = true;
    } else if (byte == '"') {
        scan->quoted = false;
    }
    return true;
}

/**
 * @brief Xử lý một byte nằm ngoài chuỗi JSON.
 * @param[in,out] index Vị trí byte; được đẩy tới cuối số khi gặp một số.
 * @return false khi lồng quá sâu, số sai ngữ pháp, hoặc gặp NaN/Infinity/NUL.
 */
static bool scanPlainByte(JsonScan *scan, const uint8_t *body, size_t *index, size_t length) {
    uint8_t byte = body[*index];
    if (byte == '"') {
        scan->quoted = true;
    } else if (byte == '{' || byte == '[') {
        if (++scan->depth > JSON_MAX_DEPTH) return false;
    } else if (byte == '}' || byte == ']') {
        scan->depth--;
    } else if (byte == '-' || isDigit(byte)) {
        size_t width = numberLength(body + *index, length - *index);
        if (!width) return false;
        *index += width - 1;
    } else if (byte == 0 || byte == 'N' || byte == 'I') {
        /* json-c nhận NaN và Infinity kể cả khi bật JSON_TOKENER_STRICT. */
        return false;
    }
    return true;
}

bool jsonBodyIsStrict(const uint8_t *body, size_t length) {
    JsonScan scan = {false, false, 0};
    for (size_t i = 0; i < length; i++) {
        uint8_t byte = body[i];
        bool accepted = scan.quoted ? scanQuotedByte(&scan, body, i, length)
                                    : scanPlainByte(&scan, body, &i, length);
        if (!accepted) return false;
        if (byte < UTF8_FIRST_MULTIBYTE) continue;

        /* Ký tự nhiều byte: kiểm tra trọn ký tự rồi nhảy qua các byte nối. */
        size_t width = utf8CharLength(body + i, length - i);
        if (width == 0) return false;
        i += width - 1;
    }
    return true;
}
