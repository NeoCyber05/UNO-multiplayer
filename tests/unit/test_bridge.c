#include "desktop/bridge.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void testBridgeDispatchValidation(void) {
    int32_t jsId = -1;

    assert(bridgeDispatch(NULL, NULL, 0, &jsId) == BAD_REQUEST);
    assert(bridgeDispatch(NULL, "", 0, &jsId) == BAD_REQUEST);

    const char *badJson = "{\"v\": 1, \"id\":";
    assert(bridgeDispatch(NULL, badJson, strlen(badJson), &jsId) == BAD_REQUEST);

    const char *wrongV = "{\"v\": 2, \"id\": 1, \"type\": \"HELLO\", \"payload\": {}}";
    assert(bridgeDispatch(NULL, wrongV, strlen(wrongV), &jsId) == BAD_REQUEST);

    const char *zeroId = "{\"v\": 1, \"id\": 0, \"type\": \"HELLO\", \"payload\": {}}";
    assert(bridgeDispatch(NULL, zeroId, strlen(zeroId), &jsId) == BAD_REQUEST);

    const char *emptyType = "{\"v\": 1, \"id\": 1, \"type\": \"\", \"payload\": {}}";
    assert(bridgeDispatch(NULL, emptyType, strlen(emptyType), &jsId) == BAD_REQUEST);

    const char *noPayload = "{\"v\": 1, \"id\": 1, \"type\": \"HELLO\"}";
    assert(bridgeDispatch(NULL, noPayload, strlen(noPayload), &jsId) == BAD_REQUEST);

    /* Disconnected (client == NULL) returns BUSY with parsed jsId. */
    const char *hello = "{\"v\": 1, \"id\": 9, \"type\": \"HELLO\", \"payload\": {}}";
    assert(bridgeDispatch(NULL, hello, strlen(hello), &jsId) == BUSY);
    assert(jsId == 9);

    /* SPIKE_DONE works without a TCP client. */
    const char *spike = "{\"v\": 1, \"id\": 99, \"type\": \"SPIKE_DONE\", \"payload\": {}}";
    assert(bridgeDispatch(NULL, spike, strlen(spike), &jsId) == OK);
    assert(jsId == 99);
}

static int g_disconnect_reports = 0;

static void countDisconnect(void *ctx) {
    (void)ctx;
    g_disconnect_reports++;
}

static void testDispatchForwardsIdAndReportsDisconnect(void) {
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    Client *client = calloc(1, sizeof(*client));
    assert(client != NULL);
    assert(connInit(&client->conn, fds[0], 0, 0) == OK);

    /* Valid request is sent directly with the original JS id. */
    int32_t jsId = -1;
    const char *resume =
        "{\"v\": 1, \"id\": 7, \"type\": \"RESUME\", \"payload\": {\"token\": \"abc\"}}";
    assert(bridgeDispatch(client, resume, strlen(resume), &jsId) == OK);
    assert(jsId == 7);

    /* Closing peer triggers disconnect callback on send error. */
    assert(close(fds[1]) == 0);
    bridgeSetDisconnectCallback(countDisconnect, NULL);
    g_disconnect_reports = 0;

    const char *hello = "{\"v\": 1, \"id\": 8, \"type\": \"HELLO\", \"payload\": {}}";
    assert(bridgeDispatch(client, hello, strlen(hello), &jsId) != OK);
    assert(jsId == 8);
    assert(g_disconnect_reports == 1);

    bridgeSetDisconnectCallback(NULL, NULL);
    clientClose(client);
}

static void testSchemeResolvePath(void) {
    char outPath[512];

    assert(bridgeResolvePath("tests/fixtures", "uno://app/index.html", outPath,
                             sizeof(outPath)) == OK);
    assert(strcmp(outPath, "tests/fixtures/index.html") == 0);

    assert(bridgeResolvePath("tests/fixtures", "uno://app/", outPath, sizeof(outPath)) == OK);
    assert(strcmp(outPath, "tests/fixtures/index.html") == 0);

    assert(bridgeResolvePath("tests/fixtures", "uno://app", outPath, sizeof(outPath)) == OK);
    assert(strcmp(outPath, "tests/fixtures/index.html") == 0);

    assert(bridgeResolvePath("client/dist", "uno://app/assets/main.js", outPath,
                             sizeof(outPath)) == OK);
    assert(strcmp(outPath, "client/dist/assets/main.js") == 0);
}

static void testMimeTypes(void) {
    assert(strcmp(bridgeMimeType("index.html"), "text/html") == 0);
    assert(strcmp(bridgeMimeType("app.js"), "application/javascript") == 0);
    assert(strcmp(bridgeMimeType("style.css"), "text/css") == 0);
    assert(strcmp(bridgeMimeType("icon.png"), "image/png") == 0);
    assert(strcmp(bridgeMimeType("data.json"), "application/json") == 0);
    assert(strcmp(bridgeMimeType("unknown.xyz"), "application/octet-stream") == 0);
}

static void testBridgeEmitPreservesToken(void) {
    struct json_object *payload = json_object_new_object();
    json_object_object_add(payload, "token", json_object_new_string("secret_token_123"));
    json_object_object_add(payload, "user", json_object_new_string("alice"));

    Envelope envelope = {1, 42, "OK", payload};
    char *script = bridgeFormatEmitScript(&envelope);
    assert(script != NULL);
    assert(strstr(script, "secret_token_123") != NULL);
    assert(strstr(script, "alice") != NULL);

    g_free(script);
    json_object_put(payload);
}

int main(void) {
    testBridgeDispatchValidation();
    testDispatchForwardsIdAndReportsDisconnect();
    testBridgeEmitPreservesToken();
    testSchemeResolvePath();
    testMimeTypes();
    printf("bridge: OK\n");
    return 0;
}
