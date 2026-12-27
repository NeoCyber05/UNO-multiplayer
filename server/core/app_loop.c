#define _POSIX_C_SOURCE 200809L
#include "app_internal.h"
#include "log.h"
#include "server/auth/accounts.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum {
    POLL_TIMEOUT_MS = 50,
    SERVER_FULL_FRAME_SIZE = 256
};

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

void appInstallSignals(void) {
    /* Bỏ qua SIGPIPE để mất kết nối trong lúc gửi không làm dừng cả máy chủ. */
    signal(SIGPIPE, SIG_IGN);
    struct sigaction stopAction;
    memset(&stopAction, 0, sizeof(stopAction));
    stopAction.sa_handler = handleStopSignal;
    sigaction(SIGINT, &stopAction, NULL);
    sigaction(SIGTERM, &stopAction, NULL);
}

void appCloseSlot(App *app, int slotIndex) {
    if (slotIndex < 0 || slotIndex >= APP_MAX_CONNS) return;
    AppConnSlot *slot = &app->slots[slotIndex];
    if (!slot->active) return;
    ConnId conn = {(uint32_t)slotIndex, slot->generation};
    UserId userId = 0;
    if (sessionsUser(app, conn, &userId) == OK) {
        appUserLeave(app, conn, userId);
    }
    logLine("CONN", "#%d đóng kết nối", slotIndex);
    connClose(&slot->conn);
    slot->active = false;
    slot->generation++;
    slot->lastFrameMs = 0;
}

Status appRejectConnection(int connectionSocket) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "code", json_object_new_string("SERVER_FULL"));
    const char *fullMessage = "Server connection limit reached";
    json_object_object_add(payload, "message", json_object_new_string(fullMessage));
    Envelope fullEnvelope = {0, "ERROR", payload};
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
        if (sessionsUser(app, conn, &userId) == OK) {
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
        if (nowMs - slot->lastFrameMs >= limitMs) {
            logLine("CONN", "#%d im lặng quá %d ms", index, app->heartbeatMs);
            appCloseSlot(app, index);
        }
    }
}

static int buildPollSet(const App *app, struct pollfd pollFds[], int slotByPollIndex[]) {
    pollFds[0] = (struct pollfd){.fd = app->listenFd, .events = POLLIN};
    int count = 1;
    for (int i = 0; i < APP_MAX_CONNS; i++) {
        const AppConnSlot *slot = &app->slots[i];
        if (!slot->active || slot->conn.fd < 0) continue;
        pollFds[count] = (struct pollfd){.fd = slot->conn.fd, .events = POLLIN};
        /* Chỉ chờ POLLOUT khi còn byte để socket rảnh không đánh thức poll. */
        if (slot->conn.outLen > slot->conn.outPos) pollFds[count].events |= POLLOUT;
        slotByPollIndex[count++] = i;
    }
    return count;
}

static int findFreeSlot(const App *app) {
    for (int i = 0; i < APP_MAX_CONNS; i++) {
        if (!app->slots[i].active) return i;
    }
    return -1;
}

static void acceptClients(App *app) {
    while (1) {
        struct sockaddr_in peer = {0};
        socklen_t peerLength = sizeof peer;
        int connectionSocket = accept(app->listenFd, (struct sockaddr *)&peer, &peerLength);
        if (connectionSocket < 0) {
            if (errno == EINTR) continue;
            /* EAGAIN báo hàng chờ đã cạn. Lỗi khác cũng kết thúc đợt nhận này. */
            return;
        }
        int slotIndex = findFreeSlot(app);
        if (slotIndex < 0) {
            logLine("CONN", "từ chối %s: hết chỗ", inet_ntoa(peer.sin_addr));
            (void)appRejectConnection(connectionSocket);
            continue;
        }
        AppConnSlot *slot = &app->slots[slotIndex];
        if (connInit(&slot->conn, connectionSocket, (uint32_t)slotIndex,
                     slot->generation + 1) != OK) {
            close(connectionSocket);
            continue;
        }
        slot->active = true;
        slot->generation++;
        /* Cho socket mới đủ một khoảng heartbeat để gửi frame đầu tiên. */
        slot->lastFrameMs = appNowMs();
        logLine("CONN", "#%d kết nối từ %s:%u", slotIndex, inet_ntoa(peer.sin_addr),
                (unsigned)ntohs(peer.sin_port));
    }
}

static void serviceSlot(App *app, int slotIndex, short events) {
    AppConnSlot *slot = &app->slots[slotIndex];
    if (!slot->active) return;

    /* Gửi phần tồn trước để còn chỗ đệm cho phản hồi của lệnh mới. */
    if ((events & POLLOUT) &&
        (connFlush(&slot->conn) != OK || slot->conn.closing)) {
        appCloseSlot(app, slotIndex);
        return;
    }
    if (events & POLLIN) {
        AppFrameContext context = {app, (uint32_t)slotIndex, slot->generation};
        if (connRead(&slot->conn, appOnFrame, &context) != OK || slot->conn.closing) {
            appCloseSlot(app, slotIndex);
            return;
        }
    }
    if (events & (POLLERR | POLLHUP | POLLNVAL)) appCloseSlot(app, slotIndex);
}

static void closeFlaggedSlots(App *app) {
    /* Push giữa các lượt đọc có thể đánh dấu một socket chậm cần đóng. */
    for (int i = 0; i < APP_MAX_CONNS; i++) {
        if (app->slots[i].active && app->slots[i].conn.closing) appCloseSlot(app, i);
    }
}

static void runPollLoop(App *app) {
    struct pollfd pollFds[1 + APP_MAX_CONNS];
    int slotByPollIndex[1 + APP_MAX_CONNS];
    while (app->running && !gStopRequested) {
        /* Tick lượt, bot và hàng chờ ngay cả khi không có dữ liệu mạng. */
        uint64_t nowMs = appNowMs();
        matchesTick(app->matches, nowMs);
        queueTick(app, nowMs);

        int pollCount = buildPollSet(app, pollFds, slotByPollIndex);
        if (poll(pollFds, pollCount, POLL_TIMEOUT_MS) < 0) {
            /* EINTR quay về đầu vòng để kiểm tra tín hiệu dừng. */
            if (errno == EINTR) continue;
            break;
        }
        if (pollFds[0].revents & POLLIN) acceptClients(app);
        for (int i = 1; i < pollCount; i++) {
            serviceSlot(app, slotByPollIndex[i], pollFds[i].revents);
        }
        closeFlaggedSlots(app);
        sweepIdleConnections(app, appNowMs());
    }
}

int appRun(const char *bindIp, uint16_t port, const char *dbPath, int heartbeatMs) {
    App *app = calloc(1, sizeof *app);
    if (!app) {
        fprintf(stderr, "Failed to allocate App memory\n");
        return 1;
    }

    int result = 1;
    Status status = appInit(app, bindIp, port, dbPath);
    if (status != OK) {
        fprintf(stderr, "Failed to initialize server (error %d)\n", status);
    } else {
        if (heartbeatMs > 0) app->heartbeatMs = heartbeatMs;
        if (appPrepareRuntime(app)) {
            printf("PORT %u\n", app->boundPort);
            fflush(stdout);
            runPollLoop(app);
            announceShutdown(app);
            result = 0;
        }
    }

    appCleanup(app);
    free(app);
    return result;
}
