/*
 * Phần mạng của server: mở cổng, nhận kết nối, đọc/ghi socket và đóng kết nối.
 *
 * Mỗi vòng của appPollLoop:
 *   1. Cho trận đấu và hàng chờ chạy theo đồng hồ (hết giờ lượt, bot đi, ghép trận)
 *   2. poll() đợi socket nào có việc, tối đa POLL_TIMEOUT_MS
 *   3. Có người kết nối mới       -> acceptClients
 *   4. Có dữ liệu hoặc gửi tiếp được -> serveClient -> appHandleCommand (xem dispatch.c)
 *   5. Đóng kết nối hỏng và kết nối im lặng quá lâu
 *
 * Một luồng phục vụ mọi client nên socket đều ở chế độ không chặn: không ai bắt người khác chờ.
 *
 * Mỗi kết nối chiếm một ô trong app->slots. Ô được dùng lại sau khi đóng, nên đi kèm số
 * generation tăng dần để phân biệt kết nối cũ với kết nối mới ở cùng ô.
 */

#define _POSIX_C_SOURCE 200809L
#include "server/app.h"
#include "server/auth/accounts.h"
#include "server/core/log.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum {
    /* Độ dài hàng chờ kết nối trước accept(). */
    LISTEN_BACKLOG = 128,
    /* Đủ ngắn để lượt chơi và bot chạy đúng giờ dù không có dữ liệu mạng. */
    POLL_TIMEOUT_MS = 50,
    SERVER_FULL_FRAME_SIZE = 256
};

#ifndef MSG_NOSIGNAL
/* Nếu hệ thống thiếu cờ này, appInit vẫn bỏ qua SIGPIPE cho cả tiến trình. */
#define MSG_NOSIGNAL 0
#endif

Status appListen(App *app, const char *bindIp, uint16_t port) {
    /* Bước 1. Tạo socket TCP/IPv4 dành riêng để nhận kết nối mới. */
    int listenSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (listenSocket < 0) {
        perror("socket");
        return BUSY;
    }

    /* SO_REUSEADDR cho phép mở lại cổng khi kết nối cũ còn ở TIME_WAIT.
     * Không chặn để accept() dừng ở EAGAIN khi hết hàng chờ. */
    int reuseAddress = 1;
    int flags = fcntl(listenSocket, F_GETFL, 0);
    if (setsockopt(listenSocket, SOL_SOCKET, SO_REUSEADDR, &reuseAddress,
                   sizeof(reuseAddress)) < 0 ||
        flags < 0 || fcntl(listenSocket, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("setsockopt/fcntl");
        close(listenSocket);
        return BUSY;
    }

    /* Bước 2. Gắn địa chỉ lắng nghe. htons() đổi cổng sang thứ tự byte mạng. */
    struct sockaddr_in serverAddress;
    memset(&serverAddress, 0, sizeof(serverAddress));
    serverAddress.sin_family = AF_INET;
    serverAddress.sin_port = htons(port);
    if (inet_pton(AF_INET, bindIp, &serverAddress.sin_addr) <= 0) {
        close(listenSocket);
        return BAD_REQUEST;
    }

    if (bind(listenSocket, (struct sockaddr *)&serverAddress, sizeof(serverAddress)) < 0) {
        perror("bind");
        close(listenSocket);
        return BUSY;
    }

    /* Bước 3. Bật lắng nghe để hệ điều hành xếp hàng kết nối cho appRun. */
    if (listen(listenSocket, LISTEN_BACKLOG) < 0) {
        perror("listen");
        close(listenSocket);
        return BUSY;
    }

    /* Nếu truyền cổng 0, hệ điều hành chọn cổng. Đọc lại bằng getsockname()
     * rồi dùng ntohs() để appRun in số cổng mà kiểm thử có thể kết nối. */
    struct sockaddr_in boundAddress;
    socklen_t addressLength = sizeof(boundAddress);
    if (getsockname(listenSocket, (struct sockaddr *)&boundAddress, &addressLength) == 0) {
        app->boundPort = ntohs(boundAddress.sin_port);
    } else {
        app->boundPort = port;
    }

    app->listenFd = listenSocket;
    return OK;
}

AppConnSlot *appFindLiveSlot(App *app, ConnId conn) {
    if (!app || conn.slot >= APP_MAX_CONNS) return NULL;
    AppConnSlot *slot = &app->slots[conn.slot];
    if (!slot->active || slot->generation != conn.generation) return NULL;
    return slot;
}

void appCloseSlot(App *app, int slotIndex) {
    if (slotIndex < 0 || slotIndex >= APP_MAX_CONNS) return;
    AppConnSlot *slot = &app->slots[slotIndex];
    if (!slot->active) return;
    ConnId conn = {(uint32_t)slotIndex, slot->generation};
    UserId userId = 0;
    /* Rút tài khoản khỏi hàng chờ và phòng khi socket và phiên vẫn còn. */
    if (sessionsFindUser(app, conn, &userId) == OK) {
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

/* Nhận hết các kết nối đang xếp hàng, mỗi kết nối được cấp một ô trống. */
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
        /* Tìm ô trống đầu tiên cho client mới. */
        int slotIndex = 0;
        while (slotIndex < APP_MAX_CONNS && app->slots[slotIndex].active) slotIndex++;
        if (slotIndex == APP_MAX_CONNS) {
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
        /* Gửi gói nhỏ ngay, không chờ client ACK gói trước. Bật lỗi thì chỉ chậm hơn, vẫn chơi được. */
        int noDelay = 1;
        if (setsockopt(connectionSocket, IPPROTO_TCP, TCP_NODELAY, &noDelay, sizeof noDelay) < 0) {
            perror("setsockopt TCP_NODELAY");
        }
        slot->active = true;
        slot->generation++;
        /* Cho socket mới đủ một khoảng heartbeat để gửi frame đầu tiên. */
        slot->lastFrameMs = appNowMs();
        logLine("CONN", "#%d kết nối từ %s:%u", slotIndex, inet_ntoa(peer.sin_addr),
                (unsigned)ntohs(peer.sin_port));
    }
}

/* Xử lý một client theo các sự kiện mà poll() báo. */
static void serveClient(App *app, int slotIndex, short events) {
    AppConnSlot *slot = &app->slots[slotIndex];
    if (!slot->active) return;

    /* Gửi phần tồn trước để còn chỗ đệm cho phản hồi của lệnh mới. */
    if ((events & POLLOUT) &&
        (connFlush(&slot->conn) != OK || slot->conn.closing)) {
        appCloseSlot(app, slotIndex);
        return;
    }
    if (events & POLLIN) {
        AppFrameContext context = {app, {(uint32_t)slotIndex, slot->generation}};
        if (connRead(&slot->conn, appHandleCommand, &context) != OK || slot->conn.closing) {
            appCloseSlot(app, slotIndex);
            return;
        }
    }
    if (events & (POLLERR | POLLHUP | POLLNVAL)) appCloseSlot(app, slotIndex);
}

void appPollLoop(App *app) {
    /* Vị trí 0 là cổng lắng nghe, còn lại là các client. slotByPollIndex cho biết mỗi vị trí
     * ứng với ô nào, vì danh sách bỏ qua các ô trống. */
    struct pollfd pollFds[1 + APP_MAX_CONNS];
    int slotByPollIndex[1 + APP_MAX_CONNS];
    while (!appStopRequested()) {
        /* Bước 1. Chạy đồng hồ lượt, bot và hàng chờ ngay cả khi không có dữ liệu mạng. */
        uint64_t nowMs = appNowMs();
        matchesCheckTimers(app->matches, nowMs);
        queueCheckWaiting(app, nowMs);

        /* Bước 2. Lập danh sách socket cần theo dõi. */
        pollFds[0] = (struct pollfd){.fd = app->listenFd, .events = POLLIN};
        int pollCount = 1;
        for (int i = 0; i < APP_MAX_CONNS; i++) {
            const AppConnSlot *slot = &app->slots[i];
            if (!slot->active || slot->conn.fd < 0) continue;
            pollFds[pollCount] = (struct pollfd){.fd = slot->conn.fd, .events = POLLIN};
            /* Chỉ chờ POLLOUT khi còn byte để socket rảnh không đánh thức poll. */
            if (slot->conn.outLen > slot->conn.outPos) pollFds[pollCount].events |= POLLOUT;
            slotByPollIndex[pollCount++] = i;
        }

        /* Bước 3. Đợi socket nào đó có việc. */
        if (poll(pollFds, pollCount, POLL_TIMEOUT_MS) < 0) {
            /* EINTR quay về đầu vòng để kiểm tra tín hiệu dừng. */
            if (errno == EINTR) continue;
            break;
        }

        /* Bước 4. Nhận client mới, rồi đọc và gửi dữ liệu cho từng client. */
        if (pollFds[0].revents & POLLIN) acceptClients(app);
        for (int i = 1; i < pollCount; i++) {
            serveClient(app, slotByPollIndex[i], pollFds[i].revents);
        }

        /* Bước 5. Đóng socket chậm bị đánh dấu trong lúc gửi thông báo ở bước 4. */
        for (int i = 0; i < APP_MAX_CONNS; i++) {
            if (app->slots[i].active && app->slots[i].conn.closing) appCloseSlot(app, i);
        }

        /* Bước 6. Đóng client im lặng quá hạn, tính từ frame được chấp nhận gần nhất, kể cả
         * ngoài PING. */
        nowMs = appNowMs();
        for (int i = 0; i < APP_MAX_CONNS; i++) {
            const AppConnSlot *slot = &app->slots[i];
            if (!slot->active || nowMs < slot->lastFrameMs) continue;
            if (nowMs - slot->lastFrameMs >= (uint64_t)app->heartbeatMs) {
                logLine("CONN", "#%d im lặng quá %d ms", i, app->heartbeatMs);
                appCloseSlot(app, i);
            }
        }
    }
}
