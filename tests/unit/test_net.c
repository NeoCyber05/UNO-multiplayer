#include "shared/net.h"
#include "desktop/tcp_client.h"
#include "shared/protocol.h"
#include "server/app.h"
#include <assert.h>
#include <errno.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
    int count;
    int lastId;
    char lastType[32];
} TestReceiver;

static Status onFrameReceived(const Envelope *envelope, void *context) {
    TestReceiver *receiver = (TestReceiver *)context;
    receiver->count++;
    receiver->lastId = envelope->id;
    strncpy(receiver->lastType, envelope->type, sizeof(receiver->lastType) - 1);
    receiver->lastType[sizeof(receiver->lastType) - 1] = '\0';
    return OK;
}

static void testPartialWriteAndFlush(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    assert(netSetNonBlocking(socketPair[0]));
    assert(netSetNonBlocking(socketPair[1]));

    /* Set small send buffer on socketPair[0] and small recv buffer on socketPair[1] */
    int bufferSize = 2048;
    assert(setsockopt(socketPair[0], SOL_SOCKET, SO_SNDBUF, &bufferSize, sizeof(bufferSize)) == 0);
    assert(setsockopt(socketPair[1], SOL_SOCKET, SO_RCVBUF, &bufferSize, sizeof(bufferSize)) == 0);

    Conn connection;
    assert(connInit(&connection, socketPair[0], 0, 1) == OK);

    /* Construct an envelope with ~8KB payload to force partial write */
    struct json_object *payload = json_object_new_object();
    char bigString[8192];
    memset(bigString, 'X', sizeof(bigString) - 1);
    bigString[sizeof(bigString) - 1] = '\0';
    json_object_object_add(payload, "bulk", json_object_new_string(bigString));

    Envelope envelope = {1, 42, "HELLO", payload};
    assert(connQueue(&connection, &envelope) == OK);
    json_object_put(payload);

    assert(connection.outLen > 8000);
    assert(connection.outPos == 0);

    /* Flush once: should write until kernel buffer is full and hit EAGAIN */
    Status status = connFlush(&connection);
    assert(status == OK);
    assert(connection.outPos > 0);
    assert(connection.outPos < connection.outLen);

    /* Read some bytes from socketPair[1] */
    uint8_t receiveBuffer[16384];
    size_t totalReceived = 0;
    while (1) {
        ssize_t byteCount = recv(socketPair[1], receiveBuffer + totalReceived,
                                 sizeof(receiveBuffer) - totalReceived, 0);
        if (byteCount < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            assert(0 && "recv error");
        }
        if (byteCount == 0) break;
        totalReceived += (size_t)byteCount;
    }
    assert(totalReceived == connection.outPos);

    /* Flush again to send remaining data */
    status = connFlush(&connection);
    assert(status == OK);

    /* If still remaining, drain and flush until fully sent */
    while (connection.outPos < connection.outLen) {
        ssize_t byteCount = recv(socketPair[1], receiveBuffer + totalReceived,
                                 sizeof(receiveBuffer) - totalReceived, 0);
        if (byteCount > 0) totalReceived += (size_t)byteCount;
        status = connFlush(&connection);
        assert(status == OK);
    }
    assert(connection.outLen == 0);
    assert(connection.outPos == 0);

    /* Drain any remaining bytes from receiver */
    while (1) {
        ssize_t byteCount = recv(socketPair[1], receiveBuffer + totalReceived,
                                 sizeof(receiveBuffer) - totalReceived, 0);
        if (byteCount <= 0) break;
        totalReceived += (size_t)byteCount;
    }

    /* Verify receiver got the full envelope */
    FrameReader reader;
    frameReaderReset(&reader);
    TestReceiver receiver = {0};
    assert(frameFeed(&reader, receiveBuffer, totalReceived, onFrameReceived, &receiver) == OK);
    assert(receiver.count == 1);
    assert(receiver.lastId == 42);
    assert(strcmp(receiver.lastType, "HELLO") == 0);

    connClose(&connection);
    close(socketPair[1]);
}

static void testFragmentedRead(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    assert(netSetNonBlocking(socketPair[0]));
    assert(netSetNonBlocking(socketPair[1]));

    Conn connection;
    assert(connInit(&connection, socketPair[0], 0, 1) == OK);

    /* Encode two envelopes into a buffer */
    struct json_object *firstPayload = json_object_new_object();
    Envelope firstEnvelope = {1, 1, "PING", firstPayload};
    uint8_t firstFrame[256];
    size_t firstLength = 0;
    assert(frameEncode(&firstEnvelope, firstFrame, sizeof(firstFrame), &firstLength) == OK);
    json_object_put(firstPayload);

    struct json_object *secondPayload = json_object_new_object();
    json_object_object_add(secondPayload, "val", json_object_new_int(99));
    Envelope secondEnvelope = {1, 2, "HELLO", secondPayload};
    uint8_t secondFrame[256];
    size_t secondLength = 0;
    assert(frameEncode(&secondEnvelope, secondFrame, sizeof(secondFrame), &secondLength) == OK);
    json_object_put(secondPayload);

    uint8_t combined[512];
    memcpy(combined, firstFrame, firstLength);
    memcpy(combined + firstLength, secondFrame, secondLength);
    size_t totalLength = firstLength + secondLength;

    TestReceiver receiver = {0};

    /* Send in irregular chunk sizes: 1, 3, 2, 7... bytes */
    size_t sentTotal = 0;
    size_t chunkSizes[] = {1, 3, 2, 7, 5, 4, 11, 1, 6};
    size_t chunkIndex = 0;
    while (sentTotal < totalLength) {
        size_t chunk = chunkSizes[chunkIndex % (sizeof(chunkSizes) / sizeof(chunkSizes[0]))];
        if (chunk > totalLength - sentTotal) chunk = totalLength - sentTotal;
        ssize_t byteCount = send(socketPair[1], combined + sentTotal, chunk, 0);
        assert(byteCount == (ssize_t)chunk);
        sentTotal += chunk;
        chunkIndex++;

        /* Read whatever is available into conn */
        Status status = connRead(&connection, onFrameReceived, &receiver);
        assert(status == OK);
    }

    assert(receiver.count == 2);
    assert(receiver.lastId == 2);
    assert(strcmp(receiver.lastType, "HELLO") == 0);

    connClose(&connection);
    close(socketPair[1]);
}

static void testSlowConsumerThreshold(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    assert(netSetNonBlocking(socketPair[0]));
    assert(netSetNonBlocking(socketPair[1]));

    Conn connection;
    assert(connInit(&connection, socketPair[0], 0, 1) == OK);

    /* Construct payload of ~32KB */
    struct json_object *payload = json_object_new_object();
    char largeText[32000];
    memset(largeText, 'Z', sizeof(largeText) - 1);
    largeText[sizeof(largeText) - 1] = '\0';
    json_object_object_add(payload, "data", json_object_new_string(largeText));
    Envelope envelope = {1, 1, "PING", payload};

    Status lastStatus = OK;
    int queuedCount = 0;
    for (int i = 0; i < 20; i++) {
        lastStatus = connQueue(&connection, &envelope);
        if (lastStatus != OK) break;
        queuedCount++;
    }
    json_object_put(payload);

    /* Output buffer size is 256 KiB = 262144 bytes.
     * Queuing ~32KB repeatedly should trigger RATE_LIMITED before 10 frames. */
    assert(lastStatus == RATE_LIMITED);
    assert(connection.closing == true);
    assert(connection.outLen <= CONN_OUT_BUF_SIZE);

    connClose(&connection);
    close(socketPair[1]);
}

static void testConnCloseIdempotent(void) {
    Conn connection;
    assert(connInit(&connection, -1, 0, 1) == OK);
    connClose(&connection);
    connClose(&connection);
    assert(connection.fd == -1);
}

static void testClientResolve(void) {
    struct sockaddr_in address;
    assert(clientResolve(NULL, 9090, &address) == BAD_REQUEST);
    assert(clientResolve("127.0.0.1", 0, &address) == BAD_REQUEST);
    assert(clientResolve("127.0.0.1", 9090, NULL) == BAD_REQUEST);

    assert(clientResolve("127.0.0.1", 9090, &address) == OK);
    assert(address.sin_family == AF_INET);
    assert(address.sin_port == htons(9090));
    assert(address.sin_addr.s_addr == htonl(INADDR_LOOPBACK));

    /* Tên máy đi qua getaddrinfo, chỉ lấy IPv4. */
    assert(clientResolve("localhost", 9090, &address) == OK);
    assert(address.sin_family == AF_INET);

    /* Server chỉ nghe IPv4 nên client không nhận IPv6. */
    assert(clientResolve("::1", 9090, &address) == NOT_FOUND);
    assert(clientResolve("this.host.does.not.exist.invalid.local", 9090, &address) == NOT_FOUND);
}

/* Listening socket on an ephemeral loopback port; returns the fd. */
static int openListener(uint16_t *outPort) {
    int listenFd = socket(AF_INET, SOCK_STREAM, 0);
    assert(listenFd >= 0);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    assert(bind(listenFd, (struct sockaddr *)&address, sizeof(address)) == 0);
    assert(listen(listenFd, 4) == 0);
    socklen_t length = sizeof(address);
    assert(getsockname(listenFd, (struct sockaddr *)&address, &length) == 0);
    *outPort = ntohs(address.sin_port);
    return listenFd;
}

/* Wait for a pending connect the way the GTK host does: writable or error. */
static void waitWritable(int fd) {
    struct pollfd pollFd = {fd, POLLOUT, 0};
    assert(poll(&pollFd, 1, 2000) == 1);
}

static void testClientConnectStartFinish(void) {
    int fd = -1;
    bool inProgress = false;
    Client *client = NULL;
    assert(clientConnectStart(NULL, &fd, &inProgress) == BAD_REQUEST);
    assert(clientConnectFinish(-1, &client) == BAD_REQUEST);
    assert(client == NULL);

    uint16_t port = 0;
    int listenFd = openListener(&port);
    struct sockaddr_in address;
    assert(clientResolve("127.0.0.1", port, &address) == OK);

    /* Success: the start never blocks; finish turns the fd into a Client. */
    assert(clientConnectStart(&address, &fd, &inProgress) == OK);
    assert(fd >= 0);
    assert((fcntl(fd, F_GETFL, 0) & O_NONBLOCK) != 0);
    if (inProgress) {
        waitWritable(fd);
    }
    assert(clientConnectFinish(fd, &client) == OK);
    assert(client != NULL);
    assert(clientFd(client) == fd);
    clientClose(client);
    client = NULL;

    /* Refused: either start fails at once or finish reports SO_ERROR. */
    close(listenFd);
    Status started = clientConnectStart(&address, &fd, &inProgress);
    if (started == OK) {
        assert(inProgress);
        waitWritable(fd);
        assert(clientConnectFinish(fd, &client) != OK);
        assert(client == NULL);
    } else {
        assert(started == BAD_REQUEST);
    }

    /* Abort closes a pending attempt's fd. */
    listenFd = openListener(&port);
    assert(clientResolve("127.0.0.1", port, &address) == OK);
    assert(clientConnectStart(&address, &fd, &inProgress) == OK);
    clientConnectAbort(fd);
    assert(fcntl(fd, F_GETFD) == -1 && errno == EBADF);
    close(listenFd);
}

static void testTokenBucketRateLimiter(void) {
    AppConnSlot slot;
    memset(&slot, 0, sizeof(slot));
    uint64_t nowMs = 1000000;
    slot.rateLastMs = nowMs;
    slot.rateTokens = 60.0;

    /* Burst cap: 60 requests in the same millisecond should succeed */
    for (int i = 0; i < 60; i++) {
        assert(appConnCheckRateLimit(&slot, nowMs) == true);
    }

    /* 61st request in the same millisecond should be rejected */
    assert(appConnCheckRateLimit(&slot, nowMs) == false);

    /* After 100ms, refill: 100ms * 0.03 = 3 tokens */
    nowMs += 100;
    for (int i = 0; i < 3; i++) {
        assert(appConnCheckRateLimit(&slot, nowMs) == true);
    }
    /* 4th request after refill should be rejected */
    assert(appConnCheckRateLimit(&slot, nowMs) == false);

    /* Burst cap clamp: after 10000ms (+300 tokens), should be capped at 60 */
    nowMs += 10000;
    for (int i = 0; i < 60; i++) {
        assert(appConnCheckRateLimit(&slot, nowMs) == true);
    }
    /* 61st request should be rejected */
    assert(appConnCheckRateLimit(&slot, nowMs) == false);
}

/* Copy of the one envelope a rejected client receives; the decoder frees its own. */
typedef struct {
    int count;
    int version;
    int32_t id;
    char type[16];
    char code[32];
    char message[64];
} RejectFrame;

static void copyPayloadString(json_object *payload, const char *key, char *out, size_t size) {
    json_object *value = NULL;
    assert(json_object_object_get_ex(payload, key, &value));
    snprintf(out, size, "%s", json_object_get_string(value));
}

static Status onRejectFrame(const Envelope *envelope, void *context) {
    RejectFrame *frame = (RejectFrame *)context;
    frame->count++;
    frame->version = envelope->v;
    frame->id = envelope->id;
    snprintf(frame->type, sizeof(frame->type), "%s", envelope->type);
    copyPayloadString(envelope->payload, "code", frame->code, sizeof(frame->code));
    copyPayloadString(envelope->payload, "message", frame->message, sizeof(frame->message));
    return OK;
}

static void testRejectConnectionSendsServerFull(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    assert(appRejectConnection(socketPair[0]) == OK);
    /* The call owns the socket and must have closed it. */
    assert(fcntl(socketPair[0], F_GETFD) == -1 && errno == EBADF);

    /* Read until EOF: the server side is closed, so recv() ends with 0. */
    uint8_t receiveBuffer[512];
    size_t totalReceived = 0;
    while (totalReceived < sizeof(receiveBuffer)) {
        ssize_t byteCount = recv(socketPair[1], receiveBuffer + totalReceived,
                                 sizeof(receiveBuffer) - totalReceived, 0);
        assert(byteCount >= 0);
        if (byteCount == 0) break;
        totalReceived += (size_t)byteCount;
    }

    FrameReader reader;
    frameReaderReset(&reader);
    RejectFrame frame = {0};
    assert(frameFeed(&reader, receiveBuffer, totalReceived, onRejectFrame, &frame) == OK);
    assert(reader.used == 0);
    assert(frame.count == 1);
    assert(frame.version == 1 && frame.id == 0);
    assert(strcmp(frame.type, "ERROR") == 0);
    assert(strcmp(frame.code, "SERVER_FULL") == 0);
    assert(strcmp(frame.message, "Server connection limit reached") == 0);
    close(socketPair[1]);
}

static void testRejectConnectionReportsBrokenPeer(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    close(socketPair[1]);
    /* MSG_NOSIGNAL: EPIPE comes back as an error instead of killing the test. */
    assert(appRejectConnection(socketPair[0]) == BAD_REQUEST);
    assert(fcntl(socketPair[0], F_GETFD) == -1 && errno == EBADF);
}

/* Đọc một lần từ socket và giải mã các frame vào @p frame. */
static void receiveFrames(int fd, RejectFrame *frame) {
    uint8_t receiveBuffer[512];
    ssize_t byteCount = recv(fd, receiveBuffer, sizeof(receiveBuffer), 0);
    assert(byteCount > 0);
    FrameReader reader;
    frameReaderReset(&reader);
    assert(frameFeed(&reader, receiveBuffer, (size_t)byteCount, onRejectFrame, frame) == OK);
    assert(reader.used == 0);
}

static void testAppReplyError(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    App *app = calloc(1, sizeof(App));
    assert(app != NULL);
    AppConnSlot *slot = &app->slots[0];
    slot->active = true;
    slot->generation = 3;
    assert(connInit(&slot->conn, socketPair[0], 0, 3) == OK);
    ConnId conn = {0, 3};
    ConnId staleConn = {0, 2}; /* socket cũ đã trả ô này lại */

    assert(appLiveSlot(app, conn) == slot);
    assert(appLiveSlot(app, staleConn) == NULL);
    assert(appLiveSlot(NULL, conn) == NULL);

    /* Socket cũ không được nhận gì; chỉ frame thứ hai tới nơi. */
    appReplyError(app, staleConn, 6, BUSY, "ignored");
    appReplyError(app, conn, 7, RATE_LIMITED, "Rate limit exceeded");
    RejectFrame frame = {0};
    receiveFrames(socketPair[1], &frame);
    assert(frame.count == 1 && frame.version == PROTOCOL_VERSION && frame.id == 7);
    assert(strcmp(frame.type, "ERROR") == 0);
    assert(strcmp(frame.code, "RATE_LIMITED") == 0);
    assert(strcmp(frame.message, "Rate limit exceeded") == 0);

    /* appReplyStatus dùng thông báo mặc định của Status. */
    appReplyStatus(app, conn, 8, NOT_FOUND);
    receiveFrames(socketPair[1], &frame);
    assert(frame.count == 2 && frame.id == 8);
    assert(strcmp(frame.code, "NOT_FOUND") == 0);
    assert(strcmp(frame.message, "Not found") == 0);

    connClose(&slot->conn);
    close(socketPair[1]);
    free(app);
}

static void testNetSetNonBlocking(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    assert((fcntl(socketPair[0], F_GETFL, 0) & O_NONBLOCK) == 0);
    assert(netSetNonBlocking(socketPair[0]));
    assert((fcntl(socketPair[0], F_GETFL, 0) & O_NONBLOCK) != 0);
    assert(!netSetNonBlocking(-1));
    close(socketPair[0]);
    close(socketPair[1]);
}

static bool isNonBlocking(int fd) {
    return fd >= 0 && (fcntl(fd, F_GETFL, 0) & O_NONBLOCK) != 0;
}

static void testAppInitSetsUpSockets(void) {
    App *app = calloc(1, sizeof(App));
    assert(app != NULL);
    assert(appInit(app, "127.0.0.1", 0, ":memory:", 5) == OK);
    assert(app->boundPort != 0);
    assert(isNonBlocking(app->listenFd));
    assert(isNonBlocking(app->authPipeRead));
    assert(isNonBlocking(app->authPipeWrite));
    assert(app->authWorker != NULL);
    appCleanup(app);
    assert(app->listenFd == -1 && app->authPipeRead == -1 && app->authWorker == NULL);

    /* IP sai được phát hiện sau khi pipe và luồng auth đã chạy: appCleanup phải dọn được. */
    assert(appInit(app, "not-an-ip", 0, ":memory:", 5) == BAD_REQUEST);
    appCleanup(app);
    assert(app->authPipeRead == -1 && app->authWorker == NULL);
    free(app);
}

int main(void) {
    testTokenBucketRateLimiter();
    testNetSetNonBlocking();
    testAppInitSetsUpSockets();
    testPartialWriteAndFlush();
    testFragmentedRead();
    testSlowConsumerThreshold();
    testConnCloseIdempotent();
    testClientResolve();
    testClientConnectStartFinish();
    testRejectConnectionSendsServerFull();
    testRejectConnectionReportsBrokenPeer();
    testAppReplyError();
    puts("net: OK");
    return 0;
}
