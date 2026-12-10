#define _POSIX_C_SOURCE 200809L
#include "app_internal.h"
#include "server/auth/accounts.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/social.h"
#include "server/storage/store.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum {
    MS_PER_SECOND = 1000,
    NS_PER_MS = 1000000,
    /* Độ dài hàng chờ kết nối trước accept(). */
    LISTEN_BACKLOG = 128
};

uint64_t appNowMs(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (uint64_t)now.tv_sec * MS_PER_SECOND + (uint64_t)(now.tv_nsec / NS_PER_MS);
}

/* Đọc /dev/urandom bằng open/read/close. Thiếu nguồn ngẫu nhiên thì token
 * đoán được, nên dừng hẳn máy chủ thay vì chạy tiếp. */
void appRandomBytes(void *buffer, size_t length) {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        perror("open /dev/urandom");
        exit(EXIT_FAILURE);
    }
    size_t done = 0;
    while (done < length) {
        ssize_t got = read(fd, (unsigned char *)buffer + done, length - done);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) {
            perror("read /dev/urandom");
            exit(EXIT_FAILURE);
        }
        done += (size_t)got;
    }
    close(fd);
}

void appRandomHex(char *out, size_t byteCount) {
    enum { RANDOM_HEX_MAX_BYTES = 64 };
    unsigned char bytes[RANDOM_HEX_MAX_BYTES];
    if (byteCount > sizeof bytes) byteCount = sizeof bytes;
    appRandomBytes(bytes, byteCount);
    for (size_t i = 0; i < byteCount; i++) sprintf(out + 2 * i, "%02x", bytes[i]);
    out[2 * byteCount] = '\0';
}

static void onMatchPush(void *context, UserId userId, const char *type,
                           json_object *payload) {
    /* Ghế mất kết nối nhận lại trạng thái hiện tại qua RESUME. */
    (void)appPush((App *)context, userId, type, payload);
}

static bool recordInMatch(const App *app, const AppMatchRecord *record) {
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        if (matchesContains(app->matches, record->users[seat])) return true;
    }
    return false;
}

static void recordMatch(App *app, const RoomStart *roomStart) {
    AppMatchRecord *slot = NULL;
    for (int index = 0; index < APP_MATCH_RECORDS && !slot; index++) {
        if (!app->matchRecords[index].active) slot = &app->matchRecords[index];
    }
    /* Nếu hết bản ghi trống, có thể dùng lại bản ghi của trận đã kết thúc. */
    for (int index = 0; index < APP_MATCH_RECORDS && !slot; index++) {
        if (!recordInMatch(app, &app->matchRecords[index])) {
            slot = &app->matchRecords[index];
        }
    }
    if (!slot) return;
    memset(slot, 0, sizeof *slot);
    slot->active = true;
    memcpy(slot->roomId, roomStart->roomId, sizeof slot->roomId);
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        if (!roomStart->players[seat].isBot) slot->users[seat] = roomStart->players[seat].userId;
    }
}

static void onMatchEnded(void *context, const char *roomId) {
    App *app = (App *)context;
    /* Bộ điều phối đã nhả trận để các thành viên có thể vào phòng ngay. */
    roomsMatchEnded(app, roomId);
    for (int index = 0; index < APP_MATCH_RECORDS; index++) {
        AppMatchRecord *record = &app->matchRecords[index];
        /* Giữ bản ghi còn tài khoản trong trận vì mã phòng có thể được tái sử dụng. */
        if (!record->active || strcmp(record->roomId, roomId) != 0 ||
            recordInMatch(app, record)) {
            continue;
        }
        record->active = false;
        /* Bỏ qua cập nhật hiện diện nếu máy chủ đang đóng tất cả kết nối. */
        if (!app->running) continue;
        for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
            UserId seated = record->users[seat];
            /* Phiên người đang rời vẫn còn gắn với socket. Đợi appUserLeave
             * ngắt phiên và gửi trạng thái offline để tránh báo online thoáng qua. */
            if (seated && seated != app->leavingUser) socialPresence(app, seated);
        }
    }
}

static Status onMatchStart(App *app, const RoomStart *roomStart, MatchId *outMatchId) {
    if (!app || !app->matches) return BUSY;
    Status started = matchesStart(app->matches, roomStart, appNowMs(), outMatchId);
    if (started != OK) return started;
    recordMatch(app, roomStart);
    /* Cả phòng và hàng chờ báo in_match tại đây để bạn bè không nhận tin trùng. */
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        if (!roomStart->players[seat].isBot) socialPresence(app, roomStart->players[seat].userId);
    }
    return OK;
}

static Status openListenSocket(App *app, uint16_t port) {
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
    if (inet_pton(AF_INET, app->bindIp, &serverAddress.sin_addr) <= 0) {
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

Status appInit(App *app, const char *bindIp, uint16_t port, const char *dbPath) {
    if (!app) return BAD_REQUEST;
    memset(app, 0, sizeof(*app));
    app->listenFd = -1;
    app->heartbeatMs = APP_DEFAULT_HEARTBEAT_MS;

    snprintf(app->bindIp, sizeof app->bindIp, "%s", bindIp ? bindIp : "0.0.0.0");
    snprintf(app->dbPath, sizeof app->dbPath, "%s", dbPath ? dbPath : "uno.db");

    sessionsInit(app);
    roomsInit(&app->rooms, app, onMatchStart);
    Status queueStatus = queueInit(&app->queue);
    if (queueStatus != OK) return queueStatus;

    appInstallSignals();
    Status status = openListenSocket(app, port);
    if (status == OK) app->running = true;
    return status;
}

bool appPrepareRuntime(App *app) {
    if (!app->store) {
        Status status = storeOpen(&app->store, app->dbPath);
        if (status != OK) {
            fprintf(stderr, "Failed to open database at %s (error %d)\n", app->dbPath, status);
            return false;
        }
    }
    app->matches = matchesCreate(app->store, onMatchPush, onMatchEnded, app);
    if (!app->matches) {
        fprintf(stderr, "Failed to create match coordinator\n");
        return false;
    }
    return true;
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
}
