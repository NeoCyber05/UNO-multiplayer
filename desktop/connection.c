#define _POSIX_C_SOURCE 200809L
#include "connection.h"
#include "bridge.h"
#include <stdio.h>
#include <string.h>

enum {
    /* PING thường xuyên hơn hạn ngắt kết nối 15 giây của server. */
    PING_INTERVAL_MS = 5000,
    HEARTBEAT_TIMEOUT_MS = 15000,
    /* Giới hạn thời gian chờ khi máy đích không trả lời SYN. */
    CONNECT_TIMEOUT_MS = 3000,
    RECONNECT_DELAY_MS = 2000,
    NO_SOURCE = 0
};

static Client *gClient = NULL;
static NetSession *gSession = NULL;
static WebKitWebView *gWebView = NULL;
static GIOChannel *gIoChannel = NULL;
static guint gIoWatchId = NO_SOURCE;
static guint gPingTimerId = NO_SOURCE;
static guint gReconnectTimerId = NO_SOURCE;
static gint64 gLastReceiveMs = 0;
static const char *gHost;
static uint16_t gPort;
/* Trang tải xong mới nhận được sự kiện, nên lưu trạng thái để phát lại. */
static const char *gLastStatus = NULL;
static bool gQuitting = false;
/* Dùng lại địa chỉ đã phân giải để lần kết nối lại không phải chờ DNS. */
static ClientAddress gAddress;
/* fd của lần kết nối đang chờ, hoặc -1 nếu không có. */
static int gConnectFd = -1;
static GIOChannel *gConnectChannel = NULL;
static guint gConnectWatchId = NO_SOURCE;
static guint gConnectTimeoutId = NO_SOURCE;

static gboolean onSocketIo(GIOChannel *source, GIOCondition condition, gpointer data);

static gint64 monotonicNowMs(void) {
    /* Đồng hồ monotonic giúp việc chỉnh giờ không ảnh hưởng timeout. */
    return g_get_monotonic_time() / G_TIME_SPAN_MILLISECOND;
}

static void emitConnectionState(json_object *payload) {
    Envelope event = {1, 0, "CONNECTION_STATE", payload};
    bridgeEmit(gWebView, &event);
}

static void emitStatus(const char *status) {
    gLastStatus = status;
    json_object *payload = json_object_new_object();
    if (payload == NULL) {
        return;
    }
    json_object_object_add(payload, "status", json_object_new_string(status));
    emitConnectionState(payload);
    json_object_put(payload);
}

static void removeSource(guint *sourceId) {
    if (*sourceId != NO_SOURCE) {
        g_source_remove(*sourceId);
        *sourceId = NO_SOURCE;
    }
}

static void updateSocketWatch(void) {
    removeSource(&gIoWatchId);
    if (!gIoChannel || !gClient) return;

    GIOCondition cond = G_IO_IN | G_IO_HUP | G_IO_ERR;
    /* Chỉ chờ ghi khi còn byte chưa gửi, tránh vòng lặp chạy liên tục. */
    if (gClient->conn.outLen > gClient->conn.outPos) {
        cond |= G_IO_OUT;
    }
    gIoWatchId = g_io_add_watch(gIoChannel, cond, onSocketIo, NULL);
}

static void stopSocketWatch(void) {
    removeSource(&gIoWatchId);
    if (gIoChannel) {
        g_io_channel_unref(gIoChannel);
        gIoChannel = NULL;
    }
}

static void onClientPendingWrite(void *context) {
    (void)context;
    updateSocketWatch();
}

static gboolean onReconnectTimer(gpointer data);

static void scheduleReconnect(void) {
    if (gQuitting || gReconnectTimerId != NO_SOURCE || gConnectFd >= 0) return;
    fprintf(stderr, "desktop: reconnecting to %s:%u in %d ms\n", gHost, gPort,
            RECONNECT_DELAY_MS);
    gReconnectTimerId = g_timeout_add(RECONNECT_DELAY_MS, onReconnectTimer, NULL);
}

/* Giữ token khi rớt mạng để RESUME về ghế cũ sau khi kết nối lại. */
static void handleDisconnect(const char *reason) {
    if (!gClient) return;
    fprintf(stderr, "desktop: connection lost (%s)\n", reason);
    stopSocketWatch();
    clientClose(gClient);
    gClient = NULL;
    nsOnDisconnected(gSession);
    emitStatus("reconnecting");
    scheduleReconnect();
}

/* PING và RESUME do mã C gửi và nhận phản hồi. */
static Status sendNative(int32_t wireId, const char *type, json_object *payload) {
    json_object *body = payload ? json_object_get(payload) : json_object_new_object();
    if (body == NULL) return BUSY;
    Envelope request = {1, wireId, type, body};
    Status status = clientSend(gClient, &request);
    json_object_put(body);
    return status;
}

static Status sendResume(void) {
    int32_t wireId = nsInternal(gSession, "RESUME");
    if (wireId == 0) return BUSY;
    json_object *payload = json_object_new_object();
    if (payload == NULL) return BUSY;
    json_object_object_add(payload, "token", json_object_new_string(nsToken(gSession)));
    Status status = sendNative(wireId, "RESUME", payload);
    json_object_put(payload);
    return status;
}

static Status onClientFrame(const Envelope *envelope, void *context) {
    (void)context;
    gLastReceiveMs = monotonicNowMs();

    int32_t jsId = 0;
    json_object *connState = NULL;
    NsVerdict verdict = nsIncoming(gSession, envelope, &jsId, &connState);
    if (connState != NULL) {
        bool expired = json_object_object_get(connState, "sessionExpired") != NULL;
        fprintf(stderr, "desktop: %s\n", expired ? "session expired" : "session resumed");
        gLastStatus = "connected";
        emitConnectionState(connState);
        json_object_put(connState);
    }
    if (verdict == NS_FORWARD) {
        Envelope forwarded = *envelope;
        forwarded.id = jsId;
        bridgeEmit(gWebView, &forwarded);
    }
    return OK;
}

static gboolean onSocketIo(GIOChannel *source, GIOCondition condition, gpointer data) {
    (void)source;
    (void)data;
    if (!gClient) return G_SOURCE_REMOVE;

    /* Đọc trước khi xử lý HUP để JS nhận được frame cuối phía bên kia đã gửi. */
    if (condition & G_IO_IN) {
        if (clientRead(gClient, onClientFrame, NULL) != OK) {
            handleDisconnect("closed by peer or read error");
            return G_SOURCE_REMOVE;
        }
    }

    if (condition & (G_IO_HUP | G_IO_ERR)) {
        handleDisconnect("socket hang-up");
        return G_SOURCE_REMOVE;
    }

    if (condition & G_IO_OUT) {
        if (connFlush(&gClient->conn) != OK) {
            handleDisconnect("write error");
            return G_SOURCE_REMOVE;
        }
        if (gClient->conn.outLen == gClient->conn.outPos) {
            /* Đã gửi hết, thay nguồn theo dõi bằng nguồn không chờ ghi. */
            updateSocketWatch();
            return G_SOURCE_REMOVE;
        }
    }

    return G_SOURCE_CONTINUE;
}

static void connectFailed(const char *reason);

/* Nhận quyền sở hữu client và khởi động phiên trên kết nối mới. */
static void attachClient(Client *client) {
    GIOChannel *channel = g_io_channel_unix_new(clientFd(client));
    /* Dùng chế độ byte thô và không đệm vì Conn tự ghép frame. */
    if (g_io_channel_set_encoding(channel, NULL, NULL) != G_IO_STATUS_NORMAL) {
        g_io_channel_unref(channel);
        clientClose(client);
        connectFailed("socket channel setup failed");
        return;
    }
    g_io_channel_set_buffered(channel, FALSE);

    gClient = client;
    gIoChannel = channel;
    clientSetPendingCallback(gClient, onClientPendingWrite, NULL);
    updateSocketWatch();
    gLastReceiveMs = monotonicNowMs();
    nsOnConnected(gSession);
    fprintf(stderr, "desktop: connected to %s:%u\n", gHost, gPort);

    if (nsState(gSession) == NS_RESUMING) {
        /* JS vẫn ở trạng thái "reconnecting" cho đến khi có phản hồi RESUME. */
        if (sendResume() != OK) {
            handleDisconnect("RESUME send failed");
        }
        return;
    }
    emitStatus("connected");
}

/* Hủy theo dõi lần kết nối đang chờ. Nơi gọi nhận fd để hoàn tất hoặc đóng. */
static int detachConnectAttempt(void) {
    removeSource(&gConnectWatchId);
    removeSource(&gConnectTimeoutId);
    if (gConnectChannel) {
        /* GIOChannel không đóng fd khi bỏ tham chiếu. */
        g_io_channel_unref(gConnectChannel);
        gConnectChannel = NULL;
    }
    int connectionSocket = gConnectFd;
    gConnectFd = -1;
    return connectionSocket;
}

static void cancelConnectAttempt(void) {
    clientConnectAbort(detachConnectAttempt());
}

static void connectFailed(const char *reason) {
    fprintf(stderr, "desktop: failed to connect to %s:%u (%s)\n", gHost, gPort, reason);
    /* Chỉ báo "reconnecting" khi UI chưa ở trạng thái này. */
    if (gLastStatus == NULL || strcmp(gLastStatus, "reconnecting") != 0) {
        emitStatus("reconnecting");
    }
    scheduleReconnect();
}

static void finishConnect(int connectionSocket) {
    Client *client = NULL;
    if (clientConnectFinish(connectionSocket, &client) != OK) {
        connectFailed("refused or unreachable");
        return;
    }
    attachClient(client);
}

static gboolean onConnectReady(GIOChannel *source, GIOCondition condition, gpointer data) {
    (void)source;
    (void)condition;
    (void)data;
    /* Ghi được hay báo lỗi đều kết thúc bắt tay TCP. SO_ERROR cho biết kết quả. */
    finishConnect(detachConnectAttempt());
    return G_SOURCE_REMOVE;
}

static gboolean onConnectTimeout(gpointer data) {
    (void)data;
    /* Timer này sẽ tự gỡ khi callback trả G_SOURCE_REMOVE. */
    gConnectTimeoutId = NO_SOURCE;
    cancelConnectAttempt();
    connectFailed("timed out");
    return G_SOURCE_REMOVE;
}

/* connect() không chặn GTK. Theo dõi G_IO_OUT hoặc chờ timeout để xử lý kết quả. */
static void startConnectAttempt(void) {
    if (gQuitting || gClient || gConnectFd >= 0) return;

    int connectionSocket = -1;
    bool inProgress = false;
    if (clientConnectStart(&gAddress, &connectionSocket, &inProgress) != OK) {
        connectFailed("connect error");
        return;
    }
    if (!inProgress) {
        finishConnect(connectionSocket);
        return;
    }
    gConnectFd = connectionSocket;
    gConnectChannel = g_io_channel_unix_new(connectionSocket);
    gConnectWatchId = g_io_add_watch(gConnectChannel, G_IO_OUT | G_IO_ERR | G_IO_HUP,
                                        onConnectReady, NULL);
    gConnectTimeoutId = g_timeout_add(CONNECT_TIMEOUT_MS, onConnectTimeout, NULL);
}

static gboolean onReconnectTimer(gpointer data) {
    (void)data;
    gReconnectTimerId = NO_SOURCE;
    startConnectAttempt();
    return G_SOURCE_REMOVE;
}

static gboolean onHeartbeat(gpointer data) {
    (void)data;
    if (!gClient) return G_SOURCE_CONTINUE;

    if (monotonicNowMs() - gLastReceiveMs >= HEARTBEAT_TIMEOUT_MS) {
        handleDisconnect("heartbeat timeout");
        return G_SOURCE_CONTINUE;
    }
    int32_t wireId = nsInternal(gSession, "PING");
    if (wireId == 0) {
        /* Hết chỗ chờ phản hồi. Timeout ở trên vẫn phát hiện được mất kết nối. */
        return G_SOURCE_CONTINUE;
    }
    if (sendNative(wireId, "PING", NULL) != OK) {
        handleDisconnect("PING send failed");
    }
    return G_SOURCE_CONTINUE;
}

static void onBridgeDisconnect(void *context) {
    (void)context;
    handleDisconnect("send failed");
}

Status connectionPrepare(const char *host, uint16_t port) {
    gHost = host;
    gPort = port;
    return clientResolve(host, port, &gAddress);
}

Status connectionStart(WebKitWebView *webView) {
    gSession = nsCreate();
    if (!gSession) return BUSY;

    Status status = bridgeInit(webView, gSession, &gClient);
    if (status != OK) {
        nsDestroy(gSession);
        gSession = NULL;
        return status;
    }

    gWebView = webView;
    bridgeSetDisconnectCallback(onBridgeDisconnect, NULL);

    /* Máy chủ chưa mở thì vẫn hiển thị cửa sổ và thử kết nối lại. */
    emitStatus("connecting");
    startConnectAttempt();
    gPingTimerId = g_timeout_add(PING_INTERVAL_MS, onHeartbeat, NULL);
    return OK;
}

void connectionReplayStatus(void) {
    if (gLastStatus) emitStatus(gLastStatus);
}

void connectionBeginShutdown(void) {
    gQuitting = true;
    gWebView = NULL;
}

/* Gỡ các nguồn callback trước khi đóng client và giải phóng phiên. */
void connectionShutdown(void) {
    connectionBeginShutdown();
    if (gConnectFd >= 0) {
        fprintf(stderr, "desktop: cancelled pending connect on shutdown\n");
    }
    cancelConnectAttempt();
    stopSocketWatch();
    removeSource(&gPingTimerId);
    removeSource(&gReconnectTimerId);
    if (gClient) {
        clientClose(gClient);
        gClient = NULL;
    }
    nsDestroy(gSession);
    gSession = NULL;
}
