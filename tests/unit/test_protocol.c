#include "shared/protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define PING "{\"id\":1,\"type\":\"PING\",\"payload\":{}}"

static Status countPing(const Envelope *envelope, void *context) {
    assert(envelope->id == 1 && strcmp(envelope->type, "PING") == 0);
    assert(json_object_is_type(envelope->payload, json_type_object));
    ++*(int *)context;
    return OK;
}

static Status feedBody(const char *body, size_t length, FrameCallback onFrame, void *context) {
    FrameReader reader = {0};
    uint8_t prefix[] = {0, (uint8_t)(length >> 16), (uint8_t)(length >> 8), (uint8_t)length};
    Status status = frameAssemble(&reader, prefix, sizeof prefix, onFrame, context);
    if (status != OK) return status;
    return frameAssemble(&reader, (const uint8_t *)body, length, onFrame, context);
}

static void testFragmentedAndCoalesced(void) {
    Envelope ping = {1, "PING", json_object_new_object()};
    uint8_t pair[256];
    size_t length;
    assert(frameEncode(&ping, pair, sizeof pair / 2, &length) == OK);
    assert(length == sizeof PING + 3 && pair[3] == length - 4);
    json_object_put(ping.payload);
    FrameReader reader;
    frameReaderReset(&reader);
    int callbacks = 0;
    for (size_t i = 0; i < length; i++)
        assert(frameAssemble(&reader, pair + i, 1, countPing, &callbacks) == OK);
    memcpy(pair + length, pair, length);
    assert(frameAssemble(&reader, pair, 2 * length, countPing, &callbacks) == OK);
    assert(callbacks == 3);
}

static bool rejectLength(size_t length) {
    FrameReader reader = {0};
    uint8_t prefix[] = {0, (uint8_t)(length >> 16), (uint8_t)(length >> 8), (uint8_t)length};
    return frameAssemble(&reader, prefix, 4, countPing, NULL) == BAD_REQUEST;
}

static Status observed(const Envelope *envelope, void *context) {
    (void)envelope;
    ++*(int *)context;
    return OK;
}

static Status parse(const char *body, size_t length) {
    int calls = 0;
    Status status = feedBody(body, length, observed, &calls);
    assert(calls == (status == OK));
    return status;
}

static void testFrameLimits(void) {
    assert(rejectLength(0) && rejectLength(65537));
    char json[FRAME_MAX_JSON];
    memset(json, ' ', sizeof json);
    memcpy(json + sizeof json - strlen(PING), PING, strlen(PING));
    assert(parse(json, sizeof json) == OK);
}

static void testInvalidJson(void) {
    const char *invalid[] = {
        "null", "[]", "{}",
        "{\"id\":2147483648,\"type\":\"A\",\"payload\":{}}",
        "{\"id\":-1,\"type\":\"A\",\"payload\":{}}",
        "{\"id\":\"1\",\"type\":\"A\",\"payload\":{}}",
        "{\"id\":1,\"type\":\"A\",\"payload\":[]}"
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++)
        assert(parse(invalid[i], strlen(invalid[i])) == BAD_REQUEST);
    const char number[] = "{\"id\":1,\"type\":\"A\",\"payload\":{\"x\":-0.01e+02}}";
    assert(parse(number, strlen(number)) == OK);
}

static Status matchFixture(const Envelope *envelope, void *context) {
    struct json_object *fixture = context;
    assert(envelope->id == json_object_get_int(json_object_object_get(fixture, "id")));
    const char *expectedType = json_object_get_string(json_object_object_get(fixture, "type"));
    assert(strcmp(envelope->type, expectedType) == 0);
    assert(json_object_equal(envelope->payload, json_object_object_get(fixture, "payload")));
    return BUSY; /* also verify callback errors reach the caller */
}

static void testFixtures(void) {
    struct json_object *rows = json_object_from_file("tests/fixtures/requests.json");
    assert(rows && json_object_array_length(rows) >= 4);
    for (size_t i = 0; i < json_object_array_length(rows); i++) {
        struct json_object *fixture = json_object_array_get_idx(rows, i);
        Envelope envelope = {json_object_get_int(json_object_object_get(fixture, "id")),
                      json_object_get_string(json_object_object_get(fixture, "type")),
                      json_object_object_get(fixture, "payload")};
        uint8_t out[FRAME_CAPACITY];
        size_t length;
        assert(frameEncode(&envelope, out, 4, &length) == BAD_REQUEST && length == 0);
        assert(frameEncode(&envelope, out, sizeof out, &length) == OK);
        FrameReader reader = {0};
        assert(frameAssemble(&reader, out, length, matchFixture, fixture) == BUSY);
    }
    json_object_put(rows);
}

static void testStatusCode(void) {
    assert(strcmp(statusCode(OK), "OK") == 0);
    assert(strcmp(statusCode(STALE_REQUEST), "STALE_REQUEST") == 0);
    assert(strcmp(statusCode(SERVER_FULL), "SERVER_FULL") == 0);
    assert(strcmp(statusCode((Status)99), "BAD_REQUEST") == 0);
}

int main(void) {
    testFragmentedAndCoalesced();
    testFrameLimits();
    testInvalidJson();
    testFixtures();
    testStatusCode();
    puts("protocol: OK");
    return 0;
}
