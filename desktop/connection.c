/*
 * Giữ kết nối tới server và tự nối lại khi mất mạng.
 *
 * Vòng đời kết nối:
 *   startConnectAttempt -> thành công -> finishConnect -> "connected"
 *                       -> thất bại   -> connectFailed -> chờ 2 giây -> thử lại
 *   đang kết nối mà lỗi -> handleDisconnect -> "reconnecting" -> chờ 2 giây -> thử lại
 *
 * Tất cả chạy trên một luồng của GTK. Socket và timer được đăng ký với vòng lặp GTK, có việc thì
 * GTK gọi callback. Vì vậy không hàm nào ở đây được chặn, nếu không cửa sổ sẽ đơ.
 *
 * Với callback của GLib: trả G_SOURCE_CONTINUE để được gọi tiếp, G_SOURCE_REMOVE để tự gỡ.
 */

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
    /* GLib không bao giờ cấp id 0, nên dùng 0 để chỉ "chưa đăng ký". */
    NO_SOURCE = 0
};

/* NULL khi chưa kết nối hoặc vừa mất kết nối. Bridge cũng đọc biến này qua clientSlot. */
static Client *gClient = NULL;
static WebKitWebView *gWebView = NULL;
static GIOChannel *gIoChannel = NULL;
static guint gIoWatchId = NO_SOURCE;
static guint gPingTimerId = NO_SOURCE;
static guint gReconnectTimerId = NO_SOURCE;
/* Lần cuối nhận được dữ liệu từ server, dùng để phát hiện kết nối chết. */
static gint64 gLastReceiveMs = 0;
static const char *gHost;
static uint16_t gPort;
/* Trang tải xong mới nhận được sự kiện, nên lưu trạng thái để phát lại. */
static const char *gLastStatus = NULL;
static bool gQuitting = false;
/* Địa chỉ server, dùng lại cho mỗi lần kết nối lại. */
static ClientAddress gAddress;
/* fd của lần kết nối đang chờ, hoặc -1 nếu không có. */
static int gConnectFd = -1;
static GIOChannel *gConnectChannel = NULL;
static guint gConnectWatchId = NO_SOURCE;
static guint gConnectTimeoutId = NO_SOURCE;

static gboolean onSocketReady(GIOChannel *source, GIOCondition condition, gpointer data);

/* Thời gian hiện tại theo mili giây, chỉ dùng để đo khoảng cách giữa hai thời điểm. */
static gint64 monotonicNowMs(void) {
    /* Đồng hồ monotonic giúp việc chỉnh giờ không ảnh hưởng timeout. */
    return g_get_monotonic_time() / G_TIME_SPAN_MILLISECOND;
}

/* Báo giao diện trạng thái "connecting", "connected" hoặc "reconnecting". */
static void emitStatus(const char *status) {
    gLastStatus = status;
    json_object *payload = json_object_new_object();
    if (payload == NULL) {
        return;
    }
    json_object_object_add(payload, "status", json_object_new_string(status));
    /* id = 0 vì đây là sự kiện tự phát, không trả lời yêu cầu nào của JS. */
    Envelope event = {0, "CONNECTION_STATE", payload};
    bridgeSendToUi(gWebView, &event);
    json_object_put(payload);
}

/* Đặt id về NO_SOURCE sau khi gỡ để gọi lại nhiều lần vẫn an toàn. */
static void removeSource(guint *sourceId) {
    if (*sourceId != NO_SOURCE) {
        g_source_remove(*sourceId);
        *sourceId = NO_SOURCE;
    }
}

/*
 * Đăng ký lại các sự kiện cần theo dõi trên socket. GLib không cho đổi điều kiện của nguồn đã
 * đăng ký, nên phải gỡ nguồn cũ rồi tạo nguồn mới.
 */
static void updateSocketWatch(void) {
    removeSource(&gIoWatchId);
    if (!gIoChannel || !gClient) return;

    GIOCondition cond = G_IO_IN | G_IO_HUP | G_IO_ERR;
    /* Chỉ chờ ghi khi còn byte chưa gửi, tránh vòng lặp chạy liên tục. */
    if (gClient->conn.outLen > gClient->conn.outPos) {
        cond |= G_IO_OUT;
    }
    gIoWatchId = g_io_add_watch(gIoChannel, cond, onSocketReady, NULL);
}

/* Ngừng theo dõi socket và bỏ channel. Không đóng socket, việc đó của clientClose. */
static void stopSocketWatch(void) {
    removeSource(&gIoWatchId);
    if (gIoChannel) {
        g_io_channel_unref(gIoChannel);
        gIoChannel = NULL;
    }
}

/* Được gọi sau mỗi lần gửi. Socket đầy thì phần còn lại sẽ gửi tiếp khi có G_IO_OUT. */
static void onClientPendingWrite(void *context) {
    (void)context;
    updateSocketWatch();
}

static gboolean onReconnectTimer(gpointer data);

/* Bỏ qua nếu đang thoát, đã hẹn giờ, hoặc đang có lần kết nối chưa xong. */
static void scheduleReconnect(void) {
    if (gQuitting || gReconnectTimerId != NO_SOURCE || gConnectFd >= 0) return;
    fprintf(stderr, "desktop: reconnecting to %s:%u in %d ms\n", gHost, gPort,
            RECONNECT_DELAY_MS);
    gReconnectTimerId = g_timeout_add(RECONNECT_DELAY_MS, onReconnectTimer, NULL);
}

/*
 * Điểm xử lý chung cho mọi kiểu mất kết nối. Gỡ theo dõi trước khi đóng socket để GTK không theo
 * dõi một fd đã đóng. Gọi lặp lại không sao vì gClient đã là NULL.
 */
static void handleDisconnect(const char *reason) {
    if (!gClient) return;
    fprintf(stderr, "desktop: connection lost (%s)\n", reason);
    stopSocketWatch();
    clientClose(gClient);
    gClient = NULL;
    emitStatus("reconnecting");
    scheduleReconnect();
}

/* Nhận từng frame đầy đủ từ server. Frame nào cũng chứng tỏ kết nối còn sống. */
static Status onServerMessage(const Envelope *envelope, void *context) {
    (void)context;
    gLastReceiveMs = monotonicNowMs();
    /* Phản hồi của PING nội bộ dùng id = 0, không đẩy lên JS. */
    if (envelope->id == 0 && envelope->type && strcmp(envelope->type, "OK") == 0) {
        return OK;
    }
    bridgeSendToUi(gWebView, envelope);
    return OK;
}

/* GTK gọi khi socket có dữ liệu để đọc, có chỗ để ghi, hoặc bị lỗi/đóng. */
static gboolean onSocketReady(GIOChannel *source, GIOCondition condition, gpointer data) {
    (void)source;
    (void)data;
    if (!gClient) return G_SOURCE_REMOVE;

    /* Đọc trước khi xử lý HUP để JS nhận được frame cuối phía bên kia đã gửi. */
    if (condition & G_IO_IN) {
        if (clientRead(gClient, onServerMessage, NULL) != OK) {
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

/* Bỏ lần kết nối đang chờ và đóng socket của nó. Không có lần nào thì không làm gì. */
static void cancelConnectAttempt(void) {
    clientConnectAbort(detachConnectAttempt());
}

/* Một lần kết nối thất bại: báo giao diện rồi hẹn thử lại. */
static void connectFailed(const char *reason) {
    fprintf(stderr, "desktop: failed to connect to %s:%u (%s)\n", gHost, gPort, reason);
    /* Chỉ báo "reconnecting" khi UI chưa ở trạng thái này. */
    if (gLastStatus == NULL || strcmp(gLastStatus, "reconnecting") != 0) {
        emitStatus("reconnecting");
    }
    scheduleReconnect();
}

/* Lấy kết quả bắt tay TCP. clientConnectFinish tự đóng fd khi lỗi. */
static void finishConnect(int connectionSocket) {
    Client *client = NULL;
    if (clientConnectFinish(connectionSocket, &client) != OK) {
        connectFailed("refused or unreachable");
        return;
    }

    GIOChannel *channel = g_io_channel_unix_new(clientFd(client));
    /* Dùng chế độ byte thô và không đệm vì Conn tự ghép frame. */
    if (g_io_channel_set_encoding(channel, NULL, NULL) != G_IO_STATUS_NORMAL) {
        g_io_channel_unref(channel);
        clientClose(client);
        connectFailed("socket channel setup failed");
        return;
    }
    g_io_channel_set_buffered(channel, FALSE);

    /* Từ đây gClient giữ kết nối mới và GTK bắt đầu theo dõi socket. */
    gClient = client;
    gIoChannel = channel;
    clientSetPendingCallback(gClient, onClientPendingWrite, NULL);
    updateSocketWatch();
    gLastReceiveMs = monotonicNowMs();
    fprintf(stderr, "desktop: connected to %s:%u\n", gHost, gPort);
    emitStatus("connected");
}

/* GTK gọi khi connect() đã có kết quả, thành công hoặc thất bại. */
static gboolean onConnectReady(GIOChannel *source, GIOCondition condition, gpointer data) {
    (void)source;
    (void)condition;
    (void)data;
    /* Ghi được hay báo lỗi đều kết thúc bắt tay TCP. SO_ERROR cho biết kết quả. */
    finishConnect(detachConnectAttempt());
    return G_SOURCE_REMOVE;
}

/* Quá CONNECT_TIMEOUT_MS mà server chưa trả lời: bỏ lần này và hẹn thử lại. */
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
    /* Kết nối xong ngay, thường gặp khi server ở cùng máy. */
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

/* Hết thời gian chờ thì thử kết nối lại. */
static gboolean onReconnectTimer(gpointer data) {
    (void)data;
    gReconnectTimerId = NO_SOURCE;
    startConnectAttempt();
    return G_SOURCE_REMOVE;
}

/*
 * Chạy mỗi PING_INTERVAL_MS. Rút dây mạng hay máy kia tắt đột ngột thì TCP không báo ngay, nên
 * phải tự kết luận mất kết nối khi quá lâu không nhận được gì.
 */
static gboolean onHeartbeat(gpointer data) {
    (void)data;
    if (!gClient) return G_SOURCE_CONTINUE;

    if (monotonicNowMs() - gLastReceiveMs >= HEARTBEAT_TIMEOUT_MS) {
        handleDisconnect("heartbeat timeout");
        return G_SOURCE_CONTINUE;
    }
    /* PING vừa cho server biết client còn sống, vừa buộc server trả lời để kiểm tra chiều về. */
    json_object *body = json_object_new_object();
    Envelope ping = {0, "PING", body};
    Status status = body ? clientSend(gClient, &ping) : BUSY;
    json_object_put(body);
    if (status != OK) handleDisconnect("PING send failed");
    return G_SOURCE_CONTINUE;
}

/* Bridge báo gửi yêu cầu của người chơi thất bại vì socket hỏng. */
static void onBridgeDisconnect(void *context) {
    (void)context;
    handleDisconnect("send failed");
}

/* Sự kiện phát trước khi giao diện lắng nghe sẽ mất, nên gửi lại trạng thái gần nhất. */
static void onBridgeReady(void *context) {
    (void)context;
    if (gLastStatus) emitStatus(gLastStatus);
}

Status connectionPrepare(const char *host, uint16_t port) {
    gHost = host;
    gPort = port;
    return clientParseAddress(host, port, &gAddress);
}

Status connectionStart(WebKitWebView *webView) {
    Status status = bridgeInit(webView, &gClient);
    if (status != OK) return status;

    gWebView = webView;
    bridgeSetDisconnectCallback(onBridgeDisconnect, NULL);
    bridgeSetReadyCallback(onBridgeReady, NULL);

    /* Máy chủ chưa mở thì vẫn hiển thị cửa sổ và thử kết nối lại. */
    emitStatus("connecting");
    startConnectAttempt();
    gPingTimerId = g_timeout_add(PING_INTERVAL_MS, onHeartbeat, NULL);
    return OK;
}

void connectionBeginShutdown(void) {
    gQuitting = true;
    /* WebView sắp bị hủy cùng cửa sổ. bridgeSendToUi bỏ qua NULL nên callback đến muộn vẫn
     * an toàn. */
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
}
