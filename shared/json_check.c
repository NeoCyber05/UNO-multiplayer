#include "json_check.h"
#include <errno.h>
#include <iconv.h>
#include <string.h>

enum {
    /* Trong UTF-32 mỗi ký tự chiếm đúng 4 byte, nên số ký tự = số byte ra / 4. */
    UTF32_BYTES_PER_CHAR = 4,
    /* Kích thước buffer đầu ra cho mỗi lượt iconv (64 ký tự UTF-32). */
    ICONV_CHUNK_SIZE = 256,
    /* Byte nhỏ hơn 0x20 là ký tự điều khiển, JSON cấm xuất hiện thô trong chuỗi. */
    FIRST_PRINTABLE_BYTE = 0x20
};

/* Chuỗi escape "\u0000" (bỏ dấu '\' đã đọc) mà json-c vẫn chấp nhận. */
static const char NUL_ESCAPE[] = "u0000";
#define NUL_ESCAPE_LENGTH (sizeof(NUL_ESCAPE) - 1)

/*
 * Ý tưởng: nhờ iconv (thư viện C chuẩn, POSIX) đổi chuỗi từ UTF-8 sang UTF-32.
 * iconv từ chối mọi dãy byte không phải UTF-8 đúng chuẩn (byte lạ, ký tự bị cắt,
 * mã hóa thừa byte, surrogate, vượt U+10FFFF), nên đổi được trọn nghĩa là hợp lệ.
 */
bool utf8Validate(const uint8_t *text, size_t length, size_t *outCharCount) {
    if (outCharCount) *outCharCount = 0;
    if (!text && length > 0) return false;

    // Bước 1. Mở bộ chuyển đổi "UTF-8 -> UTF-32" (LE: không chèn BOM vào đầu ra).
    iconv_t converter = iconv_open("UTF-32LE", "UTF-8");
    if (converter == (iconv_t)-1) return false;

    // Bước 2. Đổi từng đợt vào một buffer nhỏ; chỉ cần đếm, không giữ kết quả.
    char *input = (char *)text; /* iconv nhận char**, nhưng không ghi vào input */
    size_t inputLeft = length;
    size_t charCount = 0;
    bool valid = true;
    while (inputLeft > 0) {
        char output[ICONV_CHUNK_SIZE];
        char *outputPos = output;
        size_t outputLeft = sizeof output;
        size_t result = iconv(converter, &input, &inputLeft, &outputPos, &outputLeft);
        charCount += (sizeof output - outputLeft) / UTF32_BYTES_PER_CHAR;
        if (result == (size_t)-1 && errno != E2BIG) {
            /* EILSEQ: dãy byte sai; EINVAL: ký tự bị cắt ở cuối chuỗi. */
            valid = false;
            break;
        }
        /* E2BIG chỉ báo buffer đầu ra đã đầy: vòng sau đổi tiếp phần còn lại. */
    }

    // Bước 3. Đóng bộ chuyển đổi và báo kết quả.
    iconv_close(converter);
    if (valid && outCharCount) *outCharCount = charCount;
    return valid;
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
    /* json-c để lọt một số UTF-8 sai, nên kiểm tra cả thân bằng iconv trước. */
    if (!utf8Validate(body, length, NULL)) return false;

    /* Byte của ký tự nhiều byte luôn >= 0x80, không trùng ký tự ASCII nào được
     * xét dưới đây, nên vòng quét chỉ cần lo các quy tắc của JSON. */
    JsonScan scan = {false, false, 0};
    for (size_t i = 0; i < length; i++) {
        bool accepted = scan.quoted ? scanQuotedByte(&scan, body, i, length)
                                    : scanPlainByte(&scan, body, &i, length);
        if (!accepted) return false;
    }
    return true;
}
