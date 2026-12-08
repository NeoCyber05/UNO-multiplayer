#define _POSIX_C_SOURCE 200809L
#include "app.h"
#include "server/auth/accounts.h"
#include "server/auth/auth_worker.h"
#include "server/dispatch.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/rooms.h"
#include "server/lobby/social.h"
#include "server/storage/store.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
/* Nếu hệ thống thiếu cờ này, appInit vẫn bỏ qua SIGPIPE cho cả tiến trình. */
#define MSG_NOSIGNAL 0
#endif

/* sig_atomic_t cho phép bộ xử lý tín hiệu đặt cờ để vòng lặp đọc an toàn. */
static volatile sig_atomic_t gStopRequested = 0;

/* SIGINT và SIGTERM chỉ đặt cờ để việc thu hồi tài nguyên diễn ra ngoài
 * bộ xử lý tín hiệu. */
static void handleStopSignal(int signalNumber) {
    (void)signalNumber;
    gStopRequested = 1;
}

/* Đính kèm generation để onFrame loại frame thuộc kết nối cũ đã mất ô. */
typedef struct {
    App *app;
    uint32_t slotIndex;
    uint32_t generation;
} FrameContext;

enum {
    MS_PER_SECOND = 1000,
    NS_PER_MS = 1000000,
    /* Giới hạn hàng chờ kết nối mà hệ điều hành dùng trước accept(). */
    LISTEN_BACKLOG = 128,
    /* Giới hạn thời gian chờ poll để lượt và bot vẫn chạy khi mạng im lặng. */
    POLL_TIMEOUT_MS = 50,
    /* Bộ đệm riêng cho frame lỗi khi không thể cấp ô kết nối. */
    SERVER_FULL_FRAME_SIZE = 256,
    /* Vị trí cố định trong mảng pollfd: ô 0 là socket lắng nghe (như slide
     * Lec06), ô 1 là pipe báo kết quả xác thực, client bắt đầu từ ô 2. */
    LISTEN_POLL_INDEX = 0,
    AUTH_PIPE_POLL_INDEX = 1,
    FIRST_CLIENT_POLL_INDEX = 2
};

/* Mỗi kết nối hồi 30 token/giây để chặn gửi liên tục quá hạn mức. */
static const double RATE_TOKENS_PER_MS = 0.03;
static const double RATE_BURST_TOKENS = 60.0;

uint64_t appNowMs(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (uint64_t)now.tv_sec * MS_PER_SECOND + (uint64_t)(now.tv_nsec / NS_PER_MS);
}

static const char *statusMessage(Status status) {
    switch (status) {
    case BAD_REQUEST: return "Malformed or unsupported request";
    case UNAUTHENTICATED: return "Authentication required";
    case FORBIDDEN: return "Not allowed";
    case BUSY: return "Resource busy";
    case NOT_FOUND: return "Not found";
    case ROOM_FULL: return "Room is full";
    case INVALID_ACTION: return "Action not allowed now";
    case NOT_YOUR_TURN: return "Not your turn";
    case STALE_TURN: return "Turn already advanced";
    case STALE_REQUEST: return "Request id must increase";
    case RATE_LIMITED: return "Too many requests";
    case STORAGE_ERROR: return "Storage unavailable";
    case SERVER_FULL: return "Server is full";
    default: return "Request failed";
    }
}

AppConnSlot *appLiveSlot(App *app, ConnId conn) {
    if (!app || conn.slot >= APP_MAX_CONNS) return NULL;
    AppConnSlot *slot = &app->slots[conn.slot];
    if (!slot->active || slot->generation != conn.generation) return NULL;
    return slot;
}

/* Giữ phần gửi thiếu trong bộ đệm đến POLLOUT. Lỗi I/O đánh dấu kết nối
 * để vòng lặp dọn sau, tránh đóng ô giữa lúc đang xử lý yêu cầu. */
static Status sendEnvelope(AppConnSlot *slot, const Envelope *envelope) {
    Status queued = connQueue(&slot->conn, envelope);
    if (queued != OK) return queued;
    return connFlush(&slot->conn);
}

Status appPush(App *app, UserId user, const char *type, json_object *payload) {
    if (!app || !user || !type || !payload) return BAD_REQUEST;
    ConnId conn;
    if (sessionsFindConn(app, user, &conn) != OK) return NOT_FOUND;
    AppConnSlot *slot = appLiveSlot(app, conn);
    if (!slot) return NOT_FOUND;
    /* Giao thức dành id 0 cho thông báo chủ động để client phân biệt với phản hồi. */
    Envelope push = {PROTOCOL_VERSION, 0, type, payload};
    return sendEnvelope(slot, &push);
}

void appReplyError(App *app, ConnId conn, int32_t id, Status status, const char *message) {
    AppConnSlot *slot = appLiveSlot(app, conn);
    if (!slot) return;
    json_object *payload = json_object_new_object();
    if (!payload) return;
    json_object_object_add(payload, "code", json_object_new_string(statusCode(status)));
    json_object_object_add(payload, "message",
                           json_object_new_string(message ? message : statusMessage(status)));
    Envelope reply = {PROTOCOL_VERSION, id, "ERROR", payload};
    /* Lỗi I/O sẽ được vòng lặp xử lý qua cờ closing. */
    (void)sendEnvelope(slot, &reply);
    json_object_put(payload);
}

void appReplyStatus(App *app, ConnId conn, int32_t id, Status status) {
    if (status != OK) {
        appReplyError(app, conn, id, status, NULL);
        return;
    }
    /* OK không có dữ liệu kết quả: payload là object rỗng {}. */
    json_object *payload = json_object_new_object();
    if (!payload) return;
    appReplyOk(app, conn, id, payload);
    json_object_put(payload);
}

void appReplyOk(App *app, ConnId conn, int32_t id, json_object *payload) {
    if (!payload) return;
    AppConnSlot *slot = appLiveSlot(app, conn);
    if (!slot) return;
    Envelope reply = {PROTOCOL_VERSION, id, "OK", payload};
    (void)sendEnvelope(slot, &reply);
}

bool appConnCheckRateLimit(AppConnSlot *slot, uint64_t nowMs) {
    if (!slot) return false;
    if (nowMs > slot->rateLastMs) {
        uint64_t elapsed = nowMs - slot->rateLastMs;
        slot->rateTokens += (double)elapsed * RATE_TOKENS_PER_MS;
        if (slot->rateTokens > RATE_BURST_TOKENS) {
            slot->rateTokens = RATE_BURST_TOKENS;
        }
        slot->rateLastMs = nowMs;
    }
    if (slot->rateTokens < 1.0) {
        return false;
    }
    slot->rateTokens -= 1.0;
    return true;
}

void appUserLeave(App *app, ConnId conn, UserId user) {
    if (!app || user == 0) return;
    PresenceWatch watch;
    memset(&watch, 0, sizeof watch);
    /* Không cần chụp trạng thái hiện diện khi máy chủ đang đóng toàn bộ kết nối. */
    if (app->running) socialWatchBegin(app, &watch, user);
    uint64_t nowMs = appNowMs();
    /* Báo mất kết nối cho trận khi phiên còn gắn. Ghế trong trận đang chạy
     * được giữ để người chơi vào lại qua RESUME hoặc LOGIN. */
    app->leavingUser = user;
    (void)matchesConnected(app->matches, user, false, nowMs);
    app->leavingUser = 0;
    /* Rút cả nhóm khỏi hàng chờ khi còn tra được thành viên, trước khi giải tán. */
    queueUserGone(app, user);
    roomsDisconnect(app, user, nowMs);
    sessionsDisconnect(app, conn);
    /* Đợi ngắt phiên để trạng thái gửi cho bạn bè phản ánh việc mất kết nối. */
    socialWatchEnd(app, &watch);
}

void appCloseSlot(App *app, int slotIndex) {
    if (slotIndex < 0 || slotIndex >= APP_MAX_CONNS) return;
    AppConnSlot *slot = &app->slots[slotIndex];
    if (!slot->active) return;
    ConnId conn = {(uint32_t)slotIndex, slot->generation};
    UserId userId = 0;
    if (sessionsUser(app, conn, &userId) == OK && userId != 0) {
        appUserLeave(app, conn, userId);
    }
    connClose(&slot->conn);
    slot->active = false;
    slot->generation++;
    slot->clientIp[0] = '\0';
    slot->rateLastMs = 0;
    slot->rateTokens = 0.0;
    slot->lastRequestId = 0;
    slot->lastFrameMs = 0;
}

/**
 * @brief Kiểm tra kết nối và hạn mức trước khi chuyển yêu cầu đến mô-đun xử lý.
 * @param[in] envelope Frame đã được giải mã.
 * @param[in] context Ngữ cảnh FrameContext chứa ô, generation và trạng thái máy chủ.
 * @return OK nếu vòng đọc có thể tiếp tục, kể cả khi đã trả một lỗi ứng dụng.
 *         Mã khác được chuyển cho connRead để đánh dấu đóng kết nối.
 */
static Status onFrame(const Envelope *envelope, void *context) {
    FrameContext *frameContext = (FrameContext *)context;
    App *app = frameContext->app;
    if (frameContext->slotIndex >= APP_MAX_CONNS) return BAD_REQUEST;
    AppConnSlot *slot = &app->slots[frameContext->slotIndex];
    if (!slot->active || slot->generation != frameContext->generation) {
        return BAD_REQUEST;
    }

    ConnId conn = {frameContext->slotIndex, frameContext->generation};
    uint64_t nowMs = appNowMs();
    if (!appConnCheckRateLimit(slot, nowMs)) {
        appReplyStatus(app, conn, envelope->id, RATE_LIMITED);
        return OK;
    }

    /* Từ chối id lặp hoặc nhỏ hơn id trước để tránh chạy lại yêu cầu cũ. */
    if (envelope->id <= slot->lastRequestId) {
        appReplyStatus(app, conn, envelope->id, STALE_REQUEST);
        return OK;
    }
    slot->lastRequestId = envelope->id;
    slot->lastFrameMs = nowMs;

    /* Từ đây là tầng giao thức ứng dụng: chọn hàm xử lý theo loại lệnh. */
    return dispatchRequest(app, conn, envelope, nowMs);
}

/**
 * @brief Tạo pipe báo kết quả xác thực và khởi động luồng băm mật khẩu.
 *
 * Luồng xác thực ghi AuthResult vào đầu ghi; vòng poll theo dõi đầu đọc nên
 * được đánh thức ngay khi có kết quả. Hai đầu đều non-blocking để luồng này
 * không bao giờ phải chờ luồng kia.
 *
 * @return OK, hoặc BUSY khi pipe(), fcntl() hay authWorkerInit() lỗi. Các fd
 *         đã ghi vào @p app nên appCleanup luôn đóng được chúng.
 */
static Status openAuthPipe(App *app) {
    int authPipe[2];
    if (pipe(authPipe) < 0) {
        perror("pipe");
        return BUSY;
    }
    app->authPipeRead = authPipe[0];
    app->authPipeWrite = authPipe[1];

    if (!netSetNonBlocking(app->authPipeRead) || !netSetNonBlocking(app->authPipeWrite)) {
        return BUSY;
    }
    if (authWorkerInit(&app->authWorker, app->authPipeWrite) != OK) return BUSY;
    return OK;
}

/**
 * @brief Cài bộ xử lý tín hiệu cho cả tiến trình (slide Lec05).
 * @return OK, hoặc BUSY khi sigaction() lỗi.
 */
static Status installSignalHandlers(void) {
    /* Bỏ qua SIGPIPE để mất kết nối trong lúc gửi không làm dừng cả máy chủ. */
    struct sigaction ignoreAction;
    memset(&ignoreAction, 0, sizeof(ignoreAction));
    ignoreAction.sa_handler = SIG_IGN;

    /* Ctrl-C (SIGINT) và SIGTERM chỉ đặt cờ; appRun tự thoát vòng lặp và dọn dẹp. */
    struct sigaction stopAction;
    memset(&stopAction, 0, sizeof(stopAction));
    stopAction.sa_handler = handleStopSignal;

    if (sigaction(SIGPIPE, &ignoreAction, NULL) < 0 ||
        sigaction(SIGINT, &stopAction, NULL) < 0 ||
        sigaction(SIGTERM, &stopAction, NULL) < 0) {
        perror("sigaction");
        return BUSY;
    }
    return OK;
}

/**
 * @brief Mở socket lắng nghe theo các bước socket → bind → listen (slide Lec04).
 *
 * @param[in] bindIp Địa chỉ IPv4 dạng "a.b.c.d".
 * @param[in] port Cổng theo thứ tự byte của máy; 0 để hệ điều hành tự chọn.
 * @param[out] outSocket Socket lắng nghe non-blocking khi thành công.
 * @param[out] outBoundPort Cổng thực tế đã bind.
 * @return OK; BAD_REQUEST khi @p bindIp không phải IPv4 hợp lệ; BUSY khi một
 *         lời gọi hệ thống lỗi. Mọi nhánh lỗi đều đã đóng socket.
 */
static Status openListenSocket(const char *bindIp, uint16_t port, int *outSocket,
                               uint16_t *outBoundPort) {
    // Bước 1. Tạo socket TCP/IPv4 dành riêng để nhận kết nối mới.
    int listenSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (listenSocket < 0) {
        perror("socket");
        return BUSY;
    }

    // Bước 2. Cho phép mở lại cổng khi kết nối cũ còn ở TIME_WAIT, rồi chuyển
    // sang non-blocking để accept() trả EAGAIN khi hết hàng chờ thay vì treo.
    int reuseAddress = 1;
    if (setsockopt(listenSocket, SOL_SOCKET, SO_REUSEADDR, &reuseAddress,
                   sizeof(reuseAddress)) < 0) {
        perror("setsockopt");
        close(listenSocket);
        return BUSY;
    }
    if (!netSetNonBlocking(listenSocket)) {
        close(listenSocket);
        return BUSY;
    }

    // Bước 3. Điền địa chỉ: inet_pton đổi chuỗi IP sang dạng nhị phân,
    // htons() đổi cổng sang thứ tự byte mạng (slide Lec03).
    struct sockaddr_in serverAddress;
    memset(&serverAddress, 0, sizeof(serverAddress));
    serverAddress.sin_family = AF_INET;
    serverAddress.sin_port = htons(port);
    if (inet_pton(AF_INET, bindIp, &serverAddress.sin_addr) <= 0) {
        close(listenSocket);
        return BAD_REQUEST;
    }

    // Bước 4. Gắn địa chỉ vào socket.
    if (bind(listenSocket, (struct sockaddr *)&serverAddress, sizeof(serverAddress)) < 0) {
        perror("bind");
        close(listenSocket);
        return BUSY;
    }

    // Bước 5. Bật lắng nghe để hệ điều hành xếp hàng kết nối chờ accept().
    if (listen(listenSocket, LISTEN_BACKLOG) < 0) {
        perror("listen");
        close(listenSocket);
        return BUSY;
    }

    // Bước 6. Đọc lại cổng thật (khi truyền cổng 0) bằng getsockname + ntohs.
    struct sockaddr_in boundAddress;
    socklen_t addressLength = sizeof(boundAddress);
    if (getsockname(listenSocket, (struct sockaddr *)&boundAddress, &addressLength) < 0) {
        perror("getsockname");
        close(listenSocket);
        return BUSY;
    }

    *outSocket = listenSocket;
    *outBoundPort = ntohs(boundAddress.sin_port);
    return OK;
}

Status appInit(App *app, const char *bindIp, uint16_t port, const char *dbPath, int authLimit) {
    if (!app) return BAD_REQUEST;
    memset(app, 0, sizeof(*app));
    app->listenFd = -1;
    app->authPipeRead = -1;
    app->authPipeWrite = -1;
    app->running = false;
    app->authLimit = authLimit;
    app->heartbeatMs = APP_DEFAULT_HEARTBEAT_MS;
    strncpy(app->bindIp, bindIp ? bindIp : "0.0.0.0", sizeof(app->bindIp) - 1);
    strncpy(app->dbPath, dbPath ? dbPath : "uno.db", sizeof(app->dbPath) - 1);

    sessionsInit(app);
    roomsInit(&app->rooms, app, dispatchMatchStart);
    Status status = queueInit(&app->queue);
    if (status != OK) return status;

    status = openAuthPipe(app);
    if (status != OK) return status;

    status = installSignalHandlers();
    if (status != OK) return status;

    status = openListenSocket(app->bindIp, port, &app->listenFd, &app->boundPort);
    if (status != OK) return status;

    app->running = true;
    return OK;
}

void appStop(App *app) {
    if (app) app->running = false;
}

void appCleanup(App *app) {
    if (!app) return;
    /* Tắt cập nhật hiện diện trước khi appCloseSlot ngắt các phiên. */
    app->running = false;
    for (int i = 0; i < APP_MAX_CONNS; i++) {
        if (app->slots[i].active) {
            appCloseSlot(app, i);
        }
    }
    if (app->listenFd >= 0) {
        close(app->listenFd);
        app->listenFd = -1;
    }
    /* Dừng luồng xác thực trước khi đóng pipe mà nó có thể còn ghi vào. */
    if (app->authWorker) {
        authWorkerDestroy(app->authWorker);
        app->authWorker = NULL;
    }
    if (app->authPipeRead >= 0) {
        close(app->authPipeRead);
        app->authPipeRead = -1;
    }
    if (app->authPipeWrite >= 0) {
        close(app->authPipeWrite);
        app->authPipeWrite = -1;
    }
    /* Giữ hàng chờ và phòng đến khi xử lý xong mọi lượt ngắt phiên. */
    queueDestroy(app->queue);
    app->queue = NULL;
    if (app->rooms) {
        roomsDestroy(app->rooms);
        app->rooms = NULL;
    }
    sessionsCleanup(app);
    /* Bộ điều phối mượn kho dữ liệu nên cần giải phóng trước khi đóng kho. */
    matchesDestroy(app->matches);
    app->matches = NULL;
    if (app->store) {
        storeClose(app->store);
        app->store = NULL;
    }
    app->running = false;
}

Status appRejectConnection(int connectionSocket) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "code", json_object_new_string("SERVER_FULL"));
    const char *fullMessage = "Server connection limit reached";
    json_object_object_add(payload, "message", json_object_new_string(fullMessage));
    Envelope fullEnvelope = {PROTOCOL_VERSION, 0, "ERROR", payload};
    uint8_t fullFrame[SERVER_FULL_FRAME_SIZE];
    size_t frameLength = 0;
    Status status = frameEncode(&fullEnvelope, fullFrame, sizeof(fullFrame), &frameLength);
    json_object_put(payload);

    if (status == OK) {
        /* Socket chưa qua connInit nên trên Linux vẫn ở chế độ chặn. Chỉ thử
         * gửi một lần cho kết nối bị từ chối, kể cả khi gửi thiếu byte. */
        ssize_t bytesSent = send(connectionSocket, fullFrame, frameLength, MSG_NOSIGNAL);
        if (bytesSent < 0) {
            fprintf(stderr, "SERVER_FULL reject: send failed: %s\n", strerror(errno));
            status = BAD_REQUEST;
        } else if ((size_t)bytesSent < frameLength) {
            fprintf(stderr, "SERVER_FULL reject: sent %zd of %zu bytes\n", bytesSent, frameLength);
            status = BAD_REQUEST;
        }
    } else {
        status = BAD_REQUEST;
    }
    close(connectionSocket);
    return status;
}

/* Báo SERVER_SHUTDOWN trước khi đóng socket để client biết lý do mất kết nối. */
static void announceShutdown(App *app) {
    json_object *payload = json_object_new_object();
    if (!payload) return;
    for (int index = 0; index < APP_MAX_CONNS; index++) {
        AppConnSlot *slot = &app->slots[index];
        UserId userId = 0;
        if (!slot->active) continue;
        ConnId conn = {(uint32_t)index, slot->generation};
        if (sessionsUser(app, conn, &userId) == OK && userId != 0) {
            (void)appPush(app, userId, "SERVER_SHUTDOWN", payload);
        }
    }
    json_object_put(payload);
}

/* Thời hạn heartbeat tính từ frame được chấp nhận gần nhất, kể cả ngoài PING. */
static void sweepIdleConnections(App *app, uint64_t nowMs) {
    uint64_t limitMs = (uint64_t)app->heartbeatMs;
    for (int index = 0; index < APP_MAX_CONNS; index++) {
        AppConnSlot *slot = &app->slots[index];
        if (!slot->active || nowMs < slot->lastFrameMs) continue;
        if (nowMs - slot->lastFrameMs >= limitMs) appCloseSlot(app, index);
    }
}

/* ------------------------------------------------------------------------ */
/* Vòng lặp poll() (slide Lec06)                                             */
/* ------------------------------------------------------------------------ */

/**
 * @brief Điền mảng pollfd cho một vòng poll().
 *
 * Ô LISTEN_POLL_INDEX là socket lắng nghe, ô AUTH_PIPE_POLL_INDEX là đầu đọc
 * pipe xác thực, từ FIRST_CLIENT_POLL_INDEX trở đi mỗi ô là một client đang mở.
 * Slide giữ mảng cố định và đặt fd = -1 cho ô trống; ở đây mảng được dựng lại
 * mỗi vòng vì events của từng client thay đổi: chỉ chờ POLLOUT khi còn byte tồn.
 *
 * @param[out] slotByPollIndex Với mỗi ô client, chỉ số slot tương ứng trong app->slots.
 * @return Số ô đã điền.
 */
static int buildPollSet(const App *app, struct pollfd pollFds[], int slotByPollIndex[]) {
    pollFds[LISTEN_POLL_INDEX].fd = app->listenFd;
    pollFds[LISTEN_POLL_INDEX].events = POLLIN;
    pollFds[LISTEN_POLL_INDEX].revents = 0;

    pollFds[AUTH_PIPE_POLL_INDEX].fd = app->authPipeRead;
    pollFds[AUTH_PIPE_POLL_INDEX].events = (app->authPipeRead >= 0) ? POLLIN : 0;
    pollFds[AUTH_PIPE_POLL_INDEX].revents = 0;

    int pollCount = FIRST_CLIENT_POLL_INDEX;
    for (int i = 0; i < APP_MAX_CONNS; i++) {
        const AppConnSlot *slot = &app->slots[i];
        if (!slot->active || slot->conn.fd < 0) continue;
        pollFds[pollCount].fd = slot->conn.fd;
        pollFds[pollCount].events = POLLIN;
        /* Chỉ chờ POLLOUT khi có byte tồn để socket rảnh không đánh thức poll. */
        if (slot->conn.outLen > slot->conn.outPos) pollFds[pollCount].events |= POLLOUT;
        pollFds[pollCount].revents = 0;
        slotByPollIndex[pollCount] = i;
        pollCount++;
    }
    return pollCount;
}

/* Chỉ số slot trống đầu tiên, hoặc -1 khi server đã đủ APP_MAX_CONNS kết nối. */
static int findFreeSlot(const App *app) {
    for (int i = 0; i < APP_MAX_CONNS; i++) {
        if (!app->slots[i].active) return i;
    }
    return -1;
}

/* Gắn socket vừa accept() vào một slot trống và đặt lại trạng thái của slot. */
static void openSlot(App *app, int slotIndex, int connectionSocket,
                     const struct sockaddr_in *clientAddress) {
    AppConnSlot *slot = &app->slots[slotIndex];
    slot->active = true;
    slot->generation++;
    /* Đổi địa chỉ sang chuỗi (inet_ntop, slide Lec03) để áp hạn mức xác thực theo IP. */
    inet_ntop(AF_INET, &clientAddress->sin_addr, slot->clientIp, sizeof(slot->clientIp));
    slot->rateLastMs = appNowMs();
    slot->rateTokens = RATE_BURST_TOKENS;
    slot->lastRequestId = 0;
    /* Cho kết nối mới đủ một khoảng heartbeat để gửi frame đầu tiên. */
    slot->lastFrameMs = slot->rateLastMs;
    /* Socket không chuyển được sang non-blocking sẽ làm treo vòng poll,
     * nên đóng ngay thay vì phục vụ nó. */
    if (connInit(&slot->conn, connectionSocket, (uint32_t)slotIndex, slot->generation) != OK) {
        appCloseSlot(app, slotIndex);
    }
}

/**
 * @brief Nhận mọi kết nối đang chờ trên socket lắng nghe.
 *
 * Slide gọi accept() một lần mỗi khi poll() báo POLLIN. Ở đây socket lắng nghe
 * là non-blocking nên có thể lặp accept() tới khi gặp EAGAIN: nhận hết hàng chờ
 * trong một lượt mà không sợ bị treo.
 */
static void acceptNewClients(App *app) {
    while (1) {
        struct sockaddr_in clientAddress;
        socklen_t clientAddressLength = sizeof(clientAddress);
        int connectionSocket = accept(app->listenFd, (struct sockaddr *)&clientAddress,
                                      &clientAddressLength);
        if (connectionSocket < 0) {
            /* Tín hiệu cắt ngang accept(): gọi lại (slide Lec05, EINTR). */
            if (errno == EINTR) continue;
            /* EAGAIN hoặc EWOULDBLOCK báo hàng chờ hiện đã cạn. */
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            /* Lỗi khác kết thúc đợt nhận này để vòng poll tiếp tục phục vụ
             * các socket đang hoạt động. */
            return;
        }

        int slotIndex = findFreeSlot(app);
        if (slotIndex < 0) {
            /* Hàm tự ghi lỗi và đóng socket để vòng nhận vẫn tiếp tục. */
            (void)appRejectConnection(connectionSocket);
            continue;
        }
        openSlot(app, slotIndex, connectionSocket, &clientAddress);
    }
}

/**
 * @brief Xử lý các sự kiện mà poll() báo cho một client.
 *
 * Thứ tự: gửi phần còn tồn (POLLOUT) → đọc dữ liệu mới (POLLIN) → đóng khi
 * socket lỗi hoặc đầu kia đã ngắt (POLLERR/POLLHUP/POLLNVAL).
 */
static void serveClient(App *app, int slotIndex, short revents) {
    AppConnSlot *slot = &app->slots[slotIndex];
    if (revents == 0 || !slot->active) return;

    /* Gửi phần còn tồn trước khi đọc, để nhường chỗ cho phản hồi mới. */
    if (revents & POLLOUT) {
        Status ioStatus = connFlush(&slot->conn);
        if (ioStatus != OK || slot->conn.closing) {
            appCloseSlot(app, slotIndex);
            return;
        }
    }

    /* TCP có thể chia một frame thành nhiều lần recv(). connRead ghép
     * đủ frame rồi mới gọi onFrame và báo lỗi khi đầu kia đóng. */
    if (revents & POLLIN) {
        FrameContext context = {app, (uint32_t)slotIndex, slot->generation};
        Status ioStatus = connRead(&slot->conn, onFrame, &context);
        if (ioStatus != OK || slot->conn.closing) {
            appCloseSlot(app, slotIndex);
            return;
        }
    }

    /* Đóng socket lỗi hoặc đã ngắt và thu hồi ô kết nối. */
    if (revents & (POLLERR | POLLHUP | POLLNVAL)) appCloseSlot(app, slotIndex);
}

/* Những push phát sinh giữa vòng có thể đánh dấu client chậm để đóng ngay. */
static void closeMarkedSlots(App *app) {
    for (int i = 0; i < APP_MAX_CONNS; i++) {
        if (app->slots[i].active && app->slots[i].conn.closing) appCloseSlot(app, i);
    }
}

/**
 * @brief Mở cơ sở dữ liệu và bộ điều phối trận sau khi appInit thành công.
 *
 * Kiểm thử có thể gán sẵn app->store trước khi gọi, nên chỉ mở khi còn NULL.
 *
 * @return OK; mã lỗi của storeOpen; hoặc BUSY khi không tạo được bộ điều phối.
 */
static Status startServices(App *app, int heartbeatMs) {
    if (heartbeatMs > 0) app->heartbeatMs = heartbeatMs;

    if (!app->store) {
        Status status = storeOpen(&app->store, app->dbPath);
        if (status != OK) {
            fprintf(stderr, "Failed to open database at %s (error %d)\n", app->dbPath, status);
            return status;
        }
    }

    app->matches = matchesCreate(app->store, dispatchMatchPush, dispatchMatchEnded, app);
    if (!app->matches) {
        fprintf(stderr, "Failed to create match coordinator\n");
        return BUSY;
    }
    return OK;
}

int appRun(const char *bindIp, uint16_t port, const char *dbPath, int authLimit,
            int heartbeatMs) {
    App *app = calloc(1, sizeof(App));
    if (!app) {
        fprintf(stderr, "Failed to allocate App memory\n");
        return 1;
    }
    Status status = appInit(app, bindIp, port, dbPath, authLimit);
    if (status != OK) fprintf(stderr, "Failed to initialize server (error %d)\n", status);
    if (status == OK) status = startServices(app, heartbeatMs);
    if (status != OK) {
        appCleanup(app);
        free(app);
        return 1;
    }
    /* Test và script đọc dòng PORT để biết cổng thật, nên phải đẩy ra ngay. */
    printf("PORT %u\n", app->boundPort);
    if (fflush(stdout) != 0) perror("fflush");

    struct pollfd pollFds[FIRST_CLIENT_POLL_INDEX + APP_MAX_CONNS];
    int slotByPollIndex[FIRST_CLIENT_POLL_INDEX + APP_MAX_CONNS];
    while (app->running && !gStopRequested) {
        // Bước 1. Lượt chơi, bot và hàng chờ chạy theo thời gian, kể cả khi mạng im lặng.
        uint64_t tickMs = appNowMs();
        matchesTick(app->matches, tickMs);
        queueTick(app, tickMs);

        // Bước 2. Chờ sự kiện trên mọi fd, tối đa POLL_TIMEOUT_MS.
        int pollCount = buildPollSet(app, pollFds, slotByPollIndex);
        if (poll(pollFds, pollCount, POLL_TIMEOUT_MS) < 0) {
            /* EINTR quay lại đầu vòng để kiểm tra cờ dừng do tín hiệu đặt. */
            if (errno == EINTR) continue;
            perror("poll");
            break;
        }
        // Bước 3. Áp dụng kết quả xác thực trước khi xử lý lệnh mới của client.
        if (pollFds[AUTH_PIPE_POLL_INDEX].revents & (POLLIN | POLLERR | POLLHUP)) authDrain(app);
        // Bước 4. Nhận hết kết nối đang chờ trên socket lắng nghe.
        if (pollFds[LISTEN_POLL_INDEX].revents & POLLIN) acceptNewClients(app);
        // Bước 5. Phục vụ từng client có sự kiện.
        for (int k = FIRST_CLIENT_POLL_INDEX; k < pollCount; k++) {
            serveClient(app, slotByPollIndex[k], pollFds[k].revents);
        }
        // Bước 6. Lấy thêm kết quả xác thực, đóng client bị đánh dấu hoặc quá hạn heartbeat.
        authDrain(app);
        closeMarkedSlots(app);
        sweepIdleConnections(app, appNowMs());
    }

    announceShutdown(app);
    appCleanup(app);
    free(app);
    return 0;
}
