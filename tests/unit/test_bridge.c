#include "desktop/bridge.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void testBridgeDispatchValidation(void) {
    int32_t jsId = -1;

    assert(bridgeHandleUiMessage(NULL, NULL, 0, &jsId) == BAD_REQUEST);
    assert(bridgeHandleUiMessage(NULL, "", 0, &jsId) == BAD_REQUEST);

    const char *badJson = "{\"id\":";
    assert(bridgeHandleUiMessage(NULL, badJson, strlen(badJson), &jsId) == BAD_REQUEST);

    const char *zeroId = "{\"id\": 0, \"type\": \"PING\", \"payload\": {}}";
    assert(bridgeHandleUiMessage(NULL, zeroId, strlen(zeroId), &jsId) == BAD_REQUEST);

    const char *emptyType = "{\"id\": 1, \"type\": \"\", \"payload\": {}}";
    assert(bridgeHandleUiMessage(NULL, emptyType, strlen(emptyType), &jsId) == BAD_REQUEST);

    const char *noPayload = "{\"id\": 1, \"type\": \"PING\"}";
    assert(bridgeHandleUiMessage(NULL, noPayload, strlen(noPayload), &jsId) == BAD_REQUEST);

    /* Disconnected (client == NULL) returns BUSY with parsed jsId. */
    const char *ping = "{\"id\": 9, \"type\": \"PING\", \"payload\": {}}";
    assert(bridgeHandleUiMessage(NULL, ping, strlen(ping), &jsId) == BUSY);
    assert(jsId == 9);

    /* SPIKE_DONE works without a TCP client. */
    const char *spike = "{\"id\": 99, \"type\": \"SPIKE_DONE\", \"payload\": {}}";
    assert(bridgeHandleUiMessage(NULL, spike, strlen(spike), &jsId) == OK);
    assert(jsId == 99);
}

static int g_ready_reports = 0;

static void countReady(void *ctx) {
    (void)ctx;
    g_ready_reports++;
}

/* UI_READY is handled locally, so it must work before the TCP client exists. */
static void testUiReadyReportsLocally(void) {
    int32_t jsId = -1;
    const char *ready = "{\"id\": 1, \"type\": \"UI_READY\", \"payload\": {}}";
    bridgeSetReadyCallback(countReady, NULL);
    assert(bridgeHandleUiMessage(NULL, ready, strlen(ready), &jsId) == OK);
    assert(g_ready_reports == 1);
    bridgeSetReadyCallback(NULL, NULL);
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
        "{\"id\": 7, \"type\": \"RESUME\", \"payload\": {\"token\": \"abc\"}}";
    assert(bridgeHandleUiMessage(client, resume, strlen(resume), &jsId) == OK);
    assert(jsId == 7);

    /* Closing peer triggers disconnect callback on send error. */
    assert(close(fds[1]) == 0);
    bridgeSetDisconnectCallback(countDisconnect, NULL);
    g_disconnect_reports = 0;

    const char *ping = "{\"id\": 8, \"type\": \"PING\", \"payload\": {}}";
    assert(bridgeHandleUiMessage(client, ping, strlen(ping), &jsId) != OK);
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

    Envelope envelope = {42, "OK", payload};
    char *script = bridgeFormatEmitScript(&envelope);
    assert(script != NULL);
    assert(strstr(script, "secret_token_123") != NULL);
    assert(strstr(script, "alice") != NULL);

    g_free(script);
    json_object_put(payload);
}

int main(void) {
    testBridgeDispatchValidation();
    testUiReadyReportsLocally();
    testDispatchForwardsIdAndReportsDisconnect();
    testBridgeEmitPreservesToken();
    testSchemeResolvePath();
    testMimeTypes();
    printf("bridge: OK\n");
    return 0;
}
