#include "shared/json_check.h"
#include "shared/protocol.h"
#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Thân JSON chuẩn của frame HELLO mà frameEncode sinh ra cho envelope id 1. */
static const char HELLO_JSON[] = "{\"v\":1,\"id\":1,\"type\":\"HELLO\",\"payload\":{}}";

/* Đếm số frame mà frameFeed đã giao cho callback. */
typedef struct {
    int frames;
} FrameCounter;

/* Callback kiểm tra frame nhận được đúng là HELLO rồi tăng bộ đếm. */
static Status countHello(const Envelope *envelope, void *context) {
    FrameCounter *counter = context;
    assert(envelope->v == 1 && envelope->id == 1 && strcmp(envelope->type, "HELLO") == 0);
    assert(json_object_is_type(envelope->payload, json_type_object));
    counter->frames++;
    return OK;
}

/* Callback chỉ đếm, không kiểm nội dung. */
static Status countAny(const Envelope *envelope, void *context) {
    FrameCounter *counter = context;
    (void)envelope;
    counter->frames++;
    return OK;
}

/* Gửi tiền tố độ dài (tự dựng bằng htonl) rồi tới thân JSON vào một reader mới. */
static Status feedBody(const char *body, size_t length, FrameCallback onFrame, void *context) {
    FrameReader reader = {0};
    uint32_t networkLength = htonl((uint32_t)length);
    Status status = frameFeed(&reader, (const uint8_t *)&networkLength, sizeof networkLength,
                              onFrame, context);
    if (status != OK) return status;
    return frameFeed(&reader, (const uint8_t *)body, length, onFrame, context);
}

/* Giải mã một thân JSON; callback chạy đúng một lần khi và chỉ khi kết quả là OK. */
static Status parse(const char *body, size_t length) {
    FrameCounter counter = {0};
    Status status = feedBody(body, length, countAny, &counter);
    assert(counter.frames == (status == OK ? 1 : 0));
    return status;
}

/* Tiền tố độ dài này có bị frameFeed từ chối ngay không? */
static bool rejectLength(uint32_t length) {
    FrameReader reader = {0};
    FrameCounter counter = {0};
    uint32_t networkLength = htonl(length);
    return frameFeed(&reader, (const uint8_t *)&networkLength, sizeof networkLength, countHello,
                     &counter) == BAD_REQUEST;
}

static void testFragmentedAndCoalesced(void) {
    Envelope hello = {1, 1, "HELLO", json_object_new_object()};
    uint8_t twoFrames[256];
    size_t frameLength = 0;
    assert(frameEncode(&hello, twoFrames, sizeof twoFrames / 2, &frameLength) == OK);
    json_object_put(hello.payload);
    assert(frameLength == 4 + strlen(HELLO_JSON));         /* 4 byte tiền tố + thân JSON */
    assert(twoFrames[3] == frameLength - 4);               /* byte thấp của độ dài */

    FrameReader reader;
    frameReaderReset(&reader);
    FrameCounter counter = {0};
    /* TCP cắt nhỏ: mỗi lần chỉ đến 1 byte. */
    for (size_t i = 0; i < frameLength; i++) {
        assert(frameFeed(&reader, twoFrames + i, 1, countHello, &counter) == OK);
    }
    assert(counter.frames == 1);

    /* TCP dính gói: hai frame đến trong một lần recv. */
    memcpy(twoFrames + frameLength, twoFrames, frameLength);
    assert(frameFeed(&reader, twoFrames, 2 * frameLength, countHello, &counter) == OK);
    assert(counter.frames == 3);
}

static void testLengthPrefixIsNetworkOrder(void) {
    Envelope hello = {1, 1, "HELLO", json_object_new_object()};
    uint8_t frame[256];
    size_t frameLength = 0;
    assert(frameEncode(&hello, frame, sizeof frame, &frameLength) == OK);
    json_object_put(hello.payload);
    uint32_t networkLength;
    memcpy(&networkLength, frame, sizeof networkLength);
    assert(ntohl(networkLength) == strlen(HELLO_JSON));
    assert(frame[0] == 0 && frame[1] == 0 && frame[2] == 0); /* byte cao đứng trước */
}

/*
 * Dựng envelope HELLO có payload {"x": [[...[0]...]]} lồng đúng @p depth mức,
 * tính cả object ngoài cùng và object payload. withLeaf = false bỏ số 0 ở giữa,
 * để mảng trong cùng rỗng.
 */
static void buildNestedJson(char *out, int depth, bool withLeaf) {
    strcpy(out, "{\"v\":1,\"id\":1,\"type\":\"HELLO\",\"payload\":{\"x\":");
    for (int level = 2; level < depth; level++) strcat(out, "[");
    if (withLeaf) strcat(out, "0");
    for (int level = 2; level < depth; level++) strcat(out, "]");
    strcat(out, "}}");
}

static void testFrameLimits(void) {
    assert(rejectLength(0));
    assert(rejectLength(FRAME_MAX_JSON + 1));

    /* Thân dài đúng FRAME_MAX_JSON byte (khoảng trắng đứng trước HELLO) vẫn hợp lệ. */
    char json[FRAME_MAX_JSON];
    memset(json, ' ', sizeof json);
    memcpy(json + sizeof json - strlen(HELLO_JSON), HELLO_JSON, strlen(HELLO_JSON));
    assert(parse(json, sizeof json) == OK);

    /* Lồng 16 mức được nhận, 17 mức bị từ chối, có hay không có phần tử lá. */
    buildNestedJson(json, JSON_MAX_DEPTH, true);
    assert(parse(json, strlen(json)) == OK);
    buildNestedJson(json, JSON_MAX_DEPTH, false);
    assert(parse(json, strlen(json)) == OK);
    buildNestedJson(json, JSON_MAX_DEPTH + 1, true);
    assert(parse(json, strlen(json)) == BAD_REQUEST);
    buildNestedJson(json, JSON_MAX_DEPTH + 1, false);
    assert(parse(json, strlen(json)) == BAD_REQUEST);
}

static void testInvalidJson(void) {
    const char *invalid[] = {
        /* Sai cấu trúc hoặc sai trường của envelope. */
        "{\"v\":1,\"id\":1,\"type\":\"HELLO\",\"payload\":{}}x",
        "{\"v\":1,\"id\":1,\"type\":\"HELLO\",\"payload\":{}}{}",
        "null", "[]", "{}",
        "{\"v\":2,\"id\":1,\"type\":\"A\",\"payload\":{}}",
        "{\"v\":1,\"id\":2147483648,\"type\":\"A\",\"payload\":{}}",
        "{\"v\":1,\"id\":-1,\"type\":\"A\",\"payload\":{}}",
        "{\"v\":1,\"id\":\"1\",\"type\":\"A\",\"payload\":{}}",
        "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":[]}",
        /* NUL (dạng escape) và ký tự điều khiển thô trong chuỗi. */
        "{\"v\":1,\"id\":1,\"type\":\"A\\u0000B\",\"payload\":{}}",
        "{\"v\\u0000x\":1,\"id\":1,\"type\":\"A\",\"payload\":{}}",
        "{\"v\":1,\"id\":1,\"type\":\"A\nB\",\"payload\":{}}",
        /* Số sai ngữ pháp JSON hoặc không phải số hữu hạn. */
        "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":{\"n\":NaN}}",
        "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":{\"n\":Infinity}}",
        "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":{\"n\":1.}}",
        "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":{\"n\":-01}}",
        "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":{\"n\":1e+}}",
        /* UTF-8 sai: overlong, byte không hợp lệ, surrogate, vượt U+10FFFF. */
        "{\"v\":1,\"id\":1,\"type\":\"\xe0\x80\x80\",\"payload\":{}}",
        "{\"v\":1,\"id\":1,\"type\":\"\xff\",\"payload\":{}}",
        "{\"v\":1,\"id\":1,\"type\":\"\xed\xa0\x80\",\"payload\":{}}",
        "{\"v\":1,\"id\":1,\"type\":\"\xf4\x90\x80\x80\",\"payload\":{}}"
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++) {
        assert(parse(invalid[i], strlen(invalid[i])) == BAD_REQUEST);
    }

    /* Byte NUL thô ở cuối thân (sizeof tính cả '\0'). */
    assert(parse(HELLO_JSON, sizeof HELLO_JSON) == BAD_REQUEST);

    /* Chuỗi "\\u0000" là dấu '\' thật theo sau bởi u0000, không phải NUL: hợp lệ. */
    const char literal[] = "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":{\"x\":\"\\\\u0000\"}}";
    assert(parse(literal, strlen(literal)) == OK);
    const char number[] = "{\"v\":1,\"id\":1,\"type\":\"A\",\"payload\":{\"x\":-0.01e+02}}";
    assert(parse(number, strlen(number)) == OK);
}

/* Trả số ký tự khi chuỗi hợp lệ, -1 khi utf8Validate từ chối. */
static long charsOf(const char *text, size_t length) {
    size_t count = 99;
    if (!utf8Validate((const uint8_t *)text, length, &count)) {
        assert(count == 0); /* chuỗi sai không được báo số ký tự */
        return -1;
    }
    return (long)count;
}

static void testUtf8Validate(void) {
    assert(charsOf("", 0) == 0);
    assert(charsOf("A", 1) == 1);
    assert(charsOf("\n", 1) == 1);                  /* ký tự điều khiển vẫn là UTF-8 hợp lệ */
    assert(charsOf("H\xc3\xa0", 3) == 2);           /* "Hà" */
    assert(charsOf("\xe1\xbb\x87", 3) == 1);        /* ệ */
    assert(charsOf("\xf0\x9f\x83\x8f", 4) == 1);    /* U+1F0CF */
    char longText[1000];
    memset(longText, 'A', sizeof longText);         /* dài hơn buffer một lượt của iconv */
    assert(charsOf(longText, sizeof longText) == 1000);
    assert(utf8Validate((const uint8_t *)"A", 1, NULL)); /* không cần đếm thì truyền NULL */

    assert(charsOf("\xc3\xa9", 1) == -1);           /* bị cắt cụt */
    assert(charsOf("\x80", 1) == -1);               /* byte nối đứng đầu */
    assert(charsOf("\xc3\x41", 2) == -1);           /* byte nối sai */
    assert(charsOf("\xc0\xaf", 2) == -1);           /* overlong 2 byte */
    assert(charsOf("\xe0\x80\x80", 3) == -1);       /* overlong 3 byte */
    assert(charsOf("\xed\xa0\x80", 3) == -1);       /* surrogate */
    assert(charsOf("\xf4\x90\x80\x80", 4) == -1);   /* > U+10FFFF */
    assert(charsOf("\xf5\x80\x80\x80", 4) == -1);   /* byte dẫn F5 */
    assert(charsOf("\xff", 1) == -1);
}

/* So envelope giải mã được với dòng fixture, rồi trả BUSY để kiểm lỗi callback lan ra ngoài. */
static Status matchFixture(const Envelope *envelope, void *context) {
    struct json_object *fixture = context;
    assert(envelope->v == json_object_get_int(json_object_object_get(fixture, "v")));
    assert(envelope->id == json_object_get_int(json_object_object_get(fixture, "id")));
    const char *expectedType = json_object_get_string(json_object_object_get(fixture, "type"));
    assert(strcmp(envelope->type, expectedType) == 0);
    assert(json_object_equal(envelope->payload, json_object_object_get(fixture, "payload")));
    return BUSY;
}

static void testFixtures(void) {
    struct json_object *rows = json_object_from_file("tests/fixtures/requests.json");
    assert(rows && json_object_array_length(rows) >= 4);
    for (size_t i = 0; i < json_object_array_length(rows); i++) {
        struct json_object *fixture = json_object_array_get_idx(rows, i);
        Envelope envelope = {json_object_get_int(json_object_object_get(fixture, "v")),
                             json_object_get_int(json_object_object_get(fixture, "id")),
                             json_object_get_string(json_object_object_get(fixture, "type")),
                             json_object_object_get(fixture, "payload")};
        uint8_t out[FRAME_CAPACITY];
        size_t length;
        /* Buffer 4 byte chỉ đủ tiền tố: phải báo lỗi và không ghi gì. */
        assert(frameEncode(&envelope, out, 4, &length) == BAD_REQUEST && length == 0);
        assert(frameEncode(&envelope, out, sizeof out, &length) == OK);
        FrameReader reader = {0};
        assert(frameFeed(&reader, out, length, matchFixture, fixture) == BUSY);
    }
    json_object_put(rows);
}

static void testStatusCode(void) {
    const struct {
        Status status;
        const char *name;
    } cases[] = {
        {OK, "OK"},
        {BAD_REQUEST, "BAD_REQUEST"},
        {UNAUTHENTICATED, "UNAUTHENTICATED"},
        {FORBIDDEN, "FORBIDDEN"},
        {BUSY, "BUSY"},
        {NOT_FOUND, "NOT_FOUND"},
        {ROOM_FULL, "ROOM_FULL"},
        {INVALID_ACTION, "INVALID_ACTION"},
        {NOT_YOUR_TURN, "NOT_YOUR_TURN"},
        {STALE_TURN, "STALE_TURN"},
        {STALE_REQUEST, "STALE_REQUEST"},
        {RATE_LIMITED, "RATE_LIMITED"},
        {STORAGE_ERROR, "STORAGE_ERROR"},
        {SERVER_FULL, "SERVER_FULL"},
        {(Status)99, "BAD_REQUEST"} /* giá trị ngoài enum không được lọt ra wire */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert(strcmp(statusCode(cases[i].status), cases[i].name) == 0);
    }
}

static void testCommandGroupOf(void) {
    assert(commandGroupOf("HELLO") == COMMAND_HELLO);
    assert(commandGroupOf("PING") == COMMAND_PING);
    assert(commandGroupOf("RESUME") == COMMAND_ACCOUNT);
    assert(commandGroupOf("PARTY_LEAVE") == COMMAND_ROOM);
    assert(commandGroupOf("INVITE_REPLY") == COMMAND_ROOM);
    assert(commandGroupOf("QUEUE_LEAVE") == COMMAND_QUEUE);
    assert(commandGroupOf("LOBBY_GET") == COMMAND_SOCIAL);
    assert(commandGroupOf("CHAT") == COMMAND_MATCH);
    /* TIMEOUT và UNO_PENALTY do server tự sinh, client không được gửi. */
    assert(commandGroupOf("TIMEOUT") == COMMAND_UNKNOWN);
    assert(commandGroupOf("UNO_PENALTY") == COMMAND_UNKNOWN);
    assert(commandGroupOf("play") == COMMAND_UNKNOWN);
    assert(commandGroupOf("") == COMMAND_UNKNOWN);
    assert(commandGroupOf(NULL) == COMMAND_UNKNOWN);
}

int main(void) {
    testFragmentedAndCoalesced();
    testLengthPrefixIsNetworkOrder();
    testFrameLimits();
    testInvalidJson();
    testUtf8Validate();
    testFixtures();
    testStatusCode();
    testCommandGroupOf();
    puts("protocol: OK");
    return 0;
}
