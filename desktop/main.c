#define _POSIX_C_SOURCE 200809L
#include "desktop/bridge.h"
#include "desktop/net_session.h"
#include "desktop/tcp_client.h"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    DEFAULT_PORT = 9090,
    WINDOW_WIDTH = 1024,
    WINDOW_HEIGHT = 768,
    /* Server đóng kết nối sau 15000 ms không nhận frame, nên PING mỗi 5000 ms
     * giữ client rảnh vẫn sống và còn dư chỗ cho gói bị mất. */
    PING_INTERVAL_MS = 5000,
    /* Cùng ngưỡng với server: nếu 15000 ms không nhận được gì (kể cả trả lời
     * PING) thì đường truyền đã chết dù TCP chưa nhận ra. */
    HEARTBEAT_TIMEOUT_MS = 15000,
    /* Máy chủ nuốt gói SYN sẽ không bao giờ trả lời: bỏ lần thử sau khoảng này
     * và để lịch backoff hẹn lần sau (slide Lec07: connect có timeout). */
    CONNECT_TIMEOUT_MS = 3000,
    /* Chẩn đoán --loop-probe: tick thường xuyên, báo các khoảng trễ người dùng cảm thấy. */
    LOOP_PROBE_INTERVAL_MS = 100,
    LOOP_STALL_REPORT_MS = 500,
    NO_SOURCE = 0
};

/* Chỉ cho phép WebView mở trang của chính ứng dụng. */
static const char APP_URI_ROOT[] = "uno://app";
static const char APP_URI_PREFIX[] = "uno://app/";
static const char APP_START_URI[] = "uno://app/index.html";

/* ------------------------------------------------------------------------ */
/* Trạng thái toàn cục (chỉ luồng GTK chạm vào)                              */
/* ------------------------------------------------------------------------ */

/* Lần connect non-blocking đang chờ kết quả; fd = -1 khi không có. */
typedef struct {
    int fd;
    GIOChannel *channel;
    guint watchId;
    guint timeoutId;
} ConnectAttempt;

static Client *gClient = NULL;
static NetSession *gSession = NULL;
static WebKitWebView *gWebView = NULL;
static GIOChannel *gIoChannel = NULL;
static guint gIoWatchId = NO_SOURCE;
static guint gPingTimerId = NO_SOURCE;
static guint gReconnectTimerId = NO_SOURCE;
static gint64 gLastReceiveMs = 0;
static const char *gHost = "127.0.0.1";
static uint16_t gPort = DEFAULT_PORT;
/* Gửi lại khi trang tải xong, vì sự kiện gửi trước đó bị mất. */
static const char *gLastStatus = NULL;
static bool gQuitting = false;
static gint64 gProbeLastMs = 0;
static gint64 gProbeMaxGapMs = 0;
/* Phân giải một lần lúc khởi động để các lần kết nối lại không phải chờ DNS. */
static struct sockaddr_in gServerAddress;
static ConnectAttempt gAttempt = {-1, NULL, NO_SOURCE, NO_SOURCE};

static gboolean onSocketIo(GIOChannel *source, GIOCondition condition, gpointer data);

/* Đồng hồ đơn điệu: đổi giờ hệ thống không làm giả hay che khoảng lặng heartbeat. */
static gint64 monotonicNowMs(void) {
    return g_get_monotonic_time() / G_TIME_SPAN_MILLISECOND;
}

static void emitConnectionState(json_object *payload) {
    Envelope event = {PROTOCOL_VERSION, 0, "CONNECTION_STATE", payload};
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

/* ------------------------------------------------------------------------ */
/* Socket đã kết nối: theo dõi đọc/ghi, mất kết nối, gửi lệnh nội bộ         */
/* ------------------------------------------------------------------------ */

static void updateSocketWatch(void) {
    if (gIoWatchId != NO_SOURCE) {
        g_source_remove(gIoWatchId);
        gIoWatchId = NO_SOURCE;
    }
    if (!gIoChannel || !gClient) return;

    GIOCondition cond = G_IO_IN | G_IO_HUP | G_IO_ERR;
    /* Chỉ chờ "ghi được" khi còn phần gửi dở; nếu không, socket luôn ghi được
     * sẽ làm vòng lặp chính quay liên tục (giống POLLOUT phía server). */
    if (gClient->conn.outLen > gClient->conn.outPos) {
        cond |= G_IO_OUT;
    }
    gIoWatchId = g_io_add_watch(gIoChannel, cond, onSocketIo, NULL);
}

static void stopSocketWatch(void) {
    if (gIoWatchId != NO_SOURCE) {
        g_source_remove(gIoWatchId);
        gIoWatchId = NO_SOURCE;
    }
    if (gIoChannel) {
        g_io_channel_unref(gIoChannel);
        gIoChannel = NULL;
    }
}

static void onClientPendingWrite(void *context, bool hasPending) {
    (void)context;
    (void)hasPending;
    updateSocketWatch();
}

static gboolean onReconnectTimer(gpointer data);

static void scheduleReconnect(void) {
    if (gQuitting || gReconnectTimerId != NO_SOURCE || gAttempt.fd >= 0) return;
    uint32_t delayMs = nsNextBackoffMs(gSession);
    fprintf(stderr, "desktop: reconnecting to %s:%u in %u ms\n", gHost, gPort, delayMs);
    gReconnectTimerId = g_timeout_add(delayMs, onReconnectTimer, NULL);
}

/* Bỏ kết nối đã chết nhưng giữ cửa sổ và token phiên, để lần kết nối sau
 * RESUME lại đúng ghế cũ. */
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

/* Gửi request mà phần native tự đọc phản hồi (PING, RESUME), không qua JS. */
static Status sendNative(int32_t wireId, const char *type, json_object *payload) {
    json_object *body = payload ? json_object_get(payload) : json_object_new_object();
    if (body == NULL) return BUSY;
    Envelope request = {PROTOCOL_VERSION, wireId, type, body};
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

    /* Đọc trước khi xét HUP để các frame gửi ngay trước khi đóng vẫn tới JS;
     * đầu kia đóng sẽ lộ ra thành lỗi đọc (recv trả 0). */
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
            /* Gửi hết rồi: đăng ký lại watch không có G_IO_OUT; source này bị thay. */
            updateSocketWatch();
            return G_SOURCE_REMOVE;
        }
    }

    return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------------ */
/* Connect non-blocking có timeout và kết nối lại                             */
/* ------------------------------------------------------------------------ */

static void connectFailed(const char *reason);

/* Nhận quyền sở hữu client đã kết nối: theo dõi socket và bắt đầu phiên
 * (gửi RESUME khi còn token, nếu không thì báo "connected"). */
static void attachClient(Client *client) {
    GIOChannel *channel = g_io_channel_unix_new(clientFd(client));
    /* Byte thô, không đệm: việc tách frame do Conn làm, không phải GIOChannel. */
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
        /* JS ở trạng thái "reconnecting" tới khi có trả lời RESUME. */
        if (sendResume() != OK) {
            handleDisconnect("RESUME send failed");
        }
        return;
    }
    emitStatus("connected");
}

/* Bỏ watch, timer và channel của lần thử đang chờ; trả fd của nó, từ đây bên
 * gọi sở hữu fd (để hoàn tất hoặc hủy). */
static int detachConnectAttempt(void) {
    if (gAttempt.watchId != NO_SOURCE) {
        g_source_remove(gAttempt.watchId);
    }
    if (gAttempt.timeoutId != NO_SOURCE) {
        g_source_remove(gAttempt.timeoutId);
    }
    if (gAttempt.channel) {
        /* Channel không sở hữu fd (close_on_unref đang tắt). */
        g_io_channel_unref(gAttempt.channel);
    }
    int connectionSocket = gAttempt.fd;
    gAttempt = (ConnectAttempt){-1, NULL, NO_SOURCE, NO_SOURCE};
    return connectionSocket;
}

static void cancelConnectAttempt(void) {
    clientConnectAbort(detachConnectAttempt());
}

static void connectFailed(const char *reason) {
    fprintf(stderr, "desktop: failed to connect to %s:%u (%s)\n", gHost, gPort, reason);
    /* Lần lỗi đầu tiên sau "connecting" chuyển giao diện sang "reconnecting". */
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
    /* Ghi được hay báo lỗi đều nghĩa là bắt tay đã xong; SO_ERROR cho biết kết quả.
     * detachConnectAttempt gỡ chính source này, nên trả G_SOURCE_REMOVE. */
    finishConnect(detachConnectAttempt());
    return G_SOURCE_REMOVE;
}

static gboolean onConnectTimeout(gpointer data) {
    (void)data;
    /* Timer đang chạy chính là timer này: quên nó trước khi detach để không gỡ hai lần. */
    gAttempt.timeoutId = NO_SOURCE;
    cancelConnectAttempt();
    connectFailed("timed out");
    return G_SOURCE_REMOVE;
}

/* Bắt đầu một lần thử mà không chặn luồng GTK: connect() trả về ngay, kết quả
 * tới qua watch G_IO_OUT (socket ghi được, slide Lec06) hoặc qua timeout. */
static void startConnectAttempt(void) {
    if (gQuitting || gClient || gAttempt.fd >= 0) return;

    int connectionSocket = -1;
    bool inProgress = false;
    if (clientConnectStart(&gServerAddress, &connectionSocket, &inProgress) != OK) {
        connectFailed("connect error");
        return;
    }
    if (!inProgress) {
        finishConnect(connectionSocket);
        return;
    }
    gAttempt.fd = connectionSocket;
    gAttempt.channel = g_io_channel_unix_new(connectionSocket);
    gAttempt.watchId = g_io_add_watch(gAttempt.channel, G_IO_OUT | G_IO_ERR | G_IO_HUP,
                                      onConnectReady, NULL);
    gAttempt.timeoutId = g_timeout_add(CONNECT_TIMEOUT_MS, onConnectTimeout, NULL);
}

static gboolean onReconnectTimer(gpointer data) {
    (void)data;
    gReconnectTimerId = NO_SOURCE;
    startConnectAttempt();
    return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------------ */
/* Heartbeat                                                                 */
/* ------------------------------------------------------------------------ */

/* Chạy mỗi PING_INTERVAL_MS (5000 ms): server đóng kết nối sau 15000 ms không có
 * frame, và không nhận gì trong HEARTBEAT_TIMEOUT_MS nghĩa là đường truyền đã chết
 * dù TCP chưa nhận ra. */
static gboolean onHeartbeat(gpointer data) {
    (void)data;
    if (!gClient) return G_SOURCE_CONTINUE;

    if (monotonicNowMs() - gLastReceiveMs >= HEARTBEAT_TIMEOUT_MS) {
        handleDisconnect("heartbeat timeout");
        return G_SOURCE_CONTINUE;
    }
    int32_t wireId = nsInternal(gSession, "PING");
    if (wireId == 0) {
        /* Hết chỗ cho request nội bộ nghĩa là không có trả lời nào về; nhánh
         * timeout ở trên sẽ bắt trường hợp đó, nên lúc này không gửi gì. */
        return G_SOURCE_CONTINUE;
    }
    if (sendNative(wireId, "PING", NULL) != OK) {
        handleDisconnect("PING send failed");
    }
    return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------------ */
/* WebView và cửa sổ GTK                                                      */
/* ------------------------------------------------------------------------ */

/* Chặn mọi điều hướng ra ngoài trang của ứng dụng (uno://app/...). */
static gboolean onDecidePolicy(WebKitWebView *webView,
                               WebKitPolicyDecision *decision,
                               WebKitPolicyDecisionType type,
                               gpointer userData)
{
    (void)webView;
    (void)userData;

    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION ||
        type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
        WebKitNavigationPolicyDecision *navigationDecision =
            WEBKIT_NAVIGATION_POLICY_DECISION(decision);
        WebKitNavigationAction *action =
            webkit_navigation_policy_decision_get_navigation_action(navigationDecision);
        WebKitURIRequest *req = webkit_navigation_action_get_request(action);
        const char *uri = req ? webkit_uri_request_get_uri(req) : NULL;

        if (!uri || (strncmp(uri, APP_URI_PREFIX, sizeof APP_URI_PREFIX - 1) != 0 &&
                     strcmp(uri, APP_URI_ROOT) != 0)) {
            webkit_policy_decision_ignore(decision);
            return TRUE;
        }
    }

    return FALSE;
}

static void onLoadChanged(WebKitWebView *webView, WebKitLoadEvent event, gpointer data) {
    (void)webView;
    (void)data;
    /* Lần connect đầu xảy ra trước khi trang tồn tại; báo lại trạng thái lúc này. */
    if (event == WEBKIT_LOAD_FINISHED && gLastStatus != NULL) {
        emitStatus(gLastStatus);
    }
}

static void requestQuit(void) {
    gQuitting = true;
    gtk_main_quit();
}

static void onWindowDestroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    /* WebView bị hủy cùng cửa sổ; các lần emit sau không được chạm vào nó. */
    gWebView = NULL;
    fprintf(stderr, "desktop: window closed\n");
    requestQuit();
}

static void onBridgeDisconnect(void *context) {
    (void)context;
    handleDisconnect("send failed");
}

static void onSpikeDone(void *context) {
    (void)context;
    requestQuit();
}

/* ------------------------------------------------------------------------ */
/* Chẩn đoán và tắt chương trình                                             */
/* ------------------------------------------------------------------------ */

static void reportLoopProbe(void) {
    if (gProbeLastMs != 0) {
        fprintf(stderr, "desktop: loop probe max gap %" G_GINT64_FORMAT " ms\n", gProbeMaxGapMs);
    }
}

/* Chẩn đoán --loop-probe: timer lẽ ra chạy mỗi 100 ms; khoảng trễ dài hơn nghĩa
 * là có gì đó đã chặn luồng GTK (và làm đứng giao diện). */
static gboolean onLoopProbe(gpointer data) {
    (void)data;
    gint64 nowMs = monotonicNowMs();
    gint64 gapMs = nowMs - gProbeLastMs;
    if (gapMs > gProbeMaxGapMs) {
        gProbeMaxGapMs = gapMs;
    }
    if (gapMs > LOOP_STALL_REPORT_MS) {
        fprintf(stderr, "desktop: main loop stalled for %" G_GINT64_FORMAT " ms\n", gapMs);
    }
    gProbeLastMs = nowMs;
    return G_SOURCE_CONTINUE;
}

static gboolean onTimeout(gpointer data) {
    (void)data;
    reportLoopProbe();
    fprintf(stderr, "desktop: safety timeout reached\n");
    gtk_main_quit();
    exit(1);
    return G_SOURCE_REMOVE;
}

/* Gỡ mọi source có thể chạm vào client trước khi đóng nó. */
static void shutdownNetwork(void) {
    gQuitting = true;
    /* Đóng giữa lúc đang connect: bỏ cả watch, timer và fd của lần thử đó. */
    if (gAttempt.fd >= 0) {
        fprintf(stderr, "desktop: cancelled pending connect on shutdown\n");
    }
    cancelConnectAttempt();
    stopSocketWatch();
    if (gPingTimerId != NO_SOURCE) {
        g_source_remove(gPingTimerId);
        gPingTimerId = NO_SOURCE;
    }
    if (gReconnectTimerId != NO_SOURCE) {
        g_source_remove(gReconnectTimerId);
        gReconnectTimerId = NO_SOURCE;
    }
    if (gClient) {
        clientClose(gClient);
        gClient = NULL;
    }
    nsDestroy(gSession);
    gSession = NULL;
}

/* ------------------------------------------------------------------------ */
/* Khởi động                                                                 */
/* ------------------------------------------------------------------------ */

/* Tùy chọn dòng lệnh; --host và --port ghi thẳng vào gHost và gPort. */
typedef struct {
    const char *assetsDir;
    int timeoutSec;
    bool loopProbe;
} CommandLine;

/* Đọc --host, --port, --assets, --timeout, --loop-probe; tùy chọn lạ bị bỏ qua. */
static void parseCommandLine(int argc, char *argv[], CommandLine *options) {
    options->assetsDir = "./client/dist";
    options->timeoutSec = 0;
    options->loopProbe = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            gHost = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            gPort = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--assets") == 0 && i + 1 < argc) {
            options->assetsDir = argv[++i];
        } else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            options->timeoutSec = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--loop-probe") == 0) {
            options->loopProbe = true;
        }
    }
}

/* Dựng cửa sổ chính chứa WebView, nối các callback và gán gWebView. */
static GtkWidget *createMainWindow(void) {
    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(window), WINDOW_WIDTH, WINDOW_HEIGHT);
    gtk_window_set_title(GTK_WINDOW(window), "UNO Multiplayer");
    g_signal_connect(window, "destroy", G_CALLBACK(onWindowDestroy), NULL);

    GtkWidget *viewWidget = webkit_web_view_new();
    gWebView = WEBKIT_WEB_VIEW(viewWidget);
    g_signal_connect(gWebView, "decide-policy", G_CALLBACK(onDecidePolicy), NULL);
    g_signal_connect(gWebView, "load-changed", G_CALLBACK(onLoadChanged), NULL);
    gtk_container_add(GTK_CONTAINER(window), viewWidget);
    return window;
}

int main(int argc, char *argv[]) {
    // Bước 1. Đọc tùy chọn và cấu hình bridge.
    CommandLine options;
    parseCommandLine(argc, argv, &options);
    bridgeSetAssetsDir(options.assetsDir);
    bridgeSetDoneCallback(onSpikeDone, NULL);
    bridgeSetDisconnectCallback(onBridgeDisconnect, NULL);

    // Bước 2. Phân giải địa chỉ server một lần, trước khi có cửa sổ. Host cố định
    // suốt đời tiến trình; tên không phân giải được là lỗi cấu hình, không phải mất mạng.
    if (clientResolve(gHost, gPort, &gServerAddress) != OK) {
        fprintf(stderr, "desktop: cannot resolve %s:%u\n", gHost, gPort);
        return 1;
    }

    // Bước 3. Dựng phiên, cửa sổ và bridge giữa JS với native.
    gtk_init(&argc, &argv);
    gSession = nsCreate();
    if (!gSession) {
        fprintf(stderr, "desktop: out of memory\n");
        return 1;
    }
    GtkWidget *window = createMainWindow();
    if (bridgeInit(gWebView, gSession, &gClient) != OK) {
        fprintf(stderr, "desktop: failed to initialize bridge\n");
        nsDestroy(gSession);
        return 1;
    }

    // Bước 4. Bắt đầu kết nối và các timer. Server chưa chạy không phải lỗi
    // nghiêm trọng: vẫn mở cửa sổ và thử lại theo backoff, như sau khi mất kết nối.
    emitStatus("connecting");
    startConnectAttempt();
    gPingTimerId = g_timeout_add(PING_INTERVAL_MS, onHeartbeat, NULL);
    if (options.timeoutSec > 0) {
        g_timeout_add_seconds(options.timeoutSec, onTimeout, NULL);
    }
    if (options.loopProbe) {
        gProbeLastMs = monotonicNowMs();
        g_timeout_add(LOOP_PROBE_INTERVAL_MS, onLoopProbe, NULL);
    }

    // Bước 5. Mở trang và chạy vòng lặp sự kiện GTK tới khi đóng cửa sổ.
    webkit_web_view_load_uri(gWebView, APP_START_URI);
    gtk_widget_show_all(window);
    gtk_main();

    reportLoopProbe();
    shutdownNetwork();
    return 0;
}
