/*
 * Vòng đời của server: khởi động, chạy, rồi dọn dẹp.
 *
 *   main -> appRun -> appInit         tạo các module, mở cổng, mở database
 *                  -> appPollLoop     phục vụ client đến khi có Ctrl+C (xem app_loop.c)
 *                  -> announceShutdown báo cho client biết server sắp tắt
 *                  -> appCleanup      đóng kết nối và giải phóng bộ nhớ
 *
 * File này cũng nối các module với nhau: phòng/hàng chờ gọi onMatchStart để mở trận, trận gọi
 * onMatchPush để gửi tin và onMatchEnded khi kết thúc. Nhờ vậy module trận không cần biết
 * gì về socket hay phòng.
 *
 * Server chỉ có một luồng nên không cần khóa (mutex) khi sửa dữ liệu chung.
 */

#define _POSIX_C_SOURCE 200809L
#include "server/app.h"
#include "server/auth/accounts.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/social.h"
#include "server/storage/store.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* sig_atomic_t cho phép bộ xử lý tín hiệu đặt cờ để vòng lặp đọc an toàn. */
static volatile sig_atomic_t gStopRequested = 0;

/* Chỉ đặt cờ. Nhiều hàm như free() hay printf() không an toàn khi gọi trong bộ xử lý tín hiệu,
 * nên việc dọn dẹp để cho appRun làm sau khi vòng lặp dừng. */
static void handleStopSignal(int signalNumber) {
    (void)signalNumber;
    gStopRequested = 1;
}

bool appStopRequested(void) {
    return gStopRequested != 0;
}

/* Module trận gọi hàm này để gửi tin cho người chơi mà không cần biết về socket. */
static void onMatchPush(void *context, UserId userId, const char *type, json_object *payload) {
    /* Ghế mất kết nối nhận lại trạng thái hiện tại qua RESUME. */
    (void)appPushToUser((App *)context, userId, type, payload);
}

/* Module trận gọi khi trận kết thúc: giải phóng phòng và báo bạn bè là người chơi đã rảnh. */
static void onMatchEnded(void *context, const char *roomId, const MatchResult *result) {
    App *app = (App *)context;
    /* Bộ điều phối đã nhả trận để các thành viên có thể vào phòng ngay. */
    roomsMatchEnded(app, roomId);
    /* Bỏ qua cập nhật hiện diện nếu máy chủ đang đóng tất cả kết nối. */
    if (!app->running) return;
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        UserId user = result->players[seat].userId; /* Bằng 0 nếu là bot. */
        /* Phiên người đang rời vẫn còn gắn với socket. Đợi appUserLeave
         * ngắt phiên và gửi trạng thái offline để tránh báo online thoáng qua. */
        if (user && user != app->leavingUser) socialBroadcastPresence(app, user);
    }
}

/* Phòng và hàng chờ gọi khi đủ bốn người: mở trận và báo bạn bè là người chơi đang trong trận. */
static Status onMatchStart(App *app, const RoomStart *roomStart, MatchId *outMatchId) {
    if (!app || !app->matches) return BUSY;
    Status started = matchesStart(app->matches, roomStart, appNowMs(), outMatchId);
    if (started != OK) return started;
    /* Cả phòng và hàng chờ báo in_match tại đây để bạn bè không nhận tin trùng. */
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        const PlayerSpec *player = &roomStart->players[seat];
        if (!player->isBot) socialBroadcastPresence(app, player->userId);
    }
    return OK;
}

void appUserLeave(App *app, ConnId conn, UserId user) {
    if (!app || user == 0) return;
    /* Báo mất kết nối cho trận khi phiên còn gắn. Ghế trong trận đang chạy
     * được giữ để người chơi vào lại qua RESUME hoặc LOGIN. */
    app->leavingUser = user;
    (void)matchesSetConnected(app->matches, user, false, appNowMs());
    /* Rút cả nhóm khỏi hàng chờ khi còn tra được thành viên, trước khi rời nhóm. */
    queueLeave(app, user);
    roomsDisconnect(app, user);
    sessionsDisconnect(app, conn);
    app->leavingUser = 0;
    /* Đợi ngắt phiên để trạng thái gửi cho bạn bè phản ánh việc mất kết nối. */
    if (app->running) socialBroadcastPresence(app, user);
}

Status appInit(App *app, const char *bindIp, uint16_t port, const char *dbPath) {
    if (!app) return BAD_REQUEST;
    memset(app, 0, sizeof(*app));
    /* fd 0 là stdin, nên phải dùng -1 để chỉ "chưa mở". */
    app->listenFd = -1;
    app->heartbeatMs = APP_DEFAULT_HEARTBEAT_MS;
    if (!dbPath) dbPath = "uno.db";

    sessionsInit(app);
    roomsInit(&app->rooms, app, onMatchStart);
    Status status = queueInit(&app->queue);
    if (status != OK) return status;

    /* Bỏ qua SIGPIPE để mất kết nối trong lúc gửi không làm dừng cả máy chủ. */
    signal(SIGPIPE, SIG_IGN);
    struct sigaction stopAction;
    memset(&stopAction, 0, sizeof(stopAction));
    stopAction.sa_handler = handleStopSignal;
    sigaction(SIGINT, &stopAction, NULL);
    sigaction(SIGTERM, &stopAction, NULL);

    status = appListen(app, bindIp ? bindIp : "0.0.0.0", port);
    if (status != OK) return status;

    status = storeOpen(&app->store, dbPath);
    if (status != OK) {
        fprintf(stderr, "Failed to open database at %s (error %d)\n", dbPath, status);
        return status;
    }
    app->matches = matchesCreate(app->store, onMatchPush, onMatchEnded, app);
    if (!app->matches) return BUSY;
    app->running = true;
    return OK;
}

void appCleanup(App *app) {
    if (!app) return;
    /* Tắt cập nhật hiện diện trước khi appCloseSlot ngắt các phiên. */
    app->running = false;
    /* appCloseSlot tự bỏ qua ô trống. */
    for (int i = 0; i < APP_MAX_CONNS; i++) appCloseSlot(app, i);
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

int appRun(const char *bindIp, uint16_t port, const char *dbPath, int heartbeatMs) {
    /* App chứa bộ đệm của mọi kết nối, quá lớn để đặt trên stack. */
    App *app = calloc(1, sizeof *app);
    if (!app) {
        fprintf(stderr, "Failed to allocate App memory\n");
        return 1;
    }

    Status status = appInit(app, bindIp, port, dbPath);
    if (status == OK) {
        if (heartbeatMs > 0) app->heartbeatMs = heartbeatMs;
        /* Script kiểm thử chờ dòng này để biết server đã sẵn sàng và ở cổng nào. */
        printf("PORT %u\n", app->boundPort);
        fflush(stdout);
        appPollLoop(app);

        /* Báo SERVER_SHUTDOWN trước khi đóng socket để client biết lý do mất kết nối. */
        json_object *payload = json_object_new_object();
        for (int index = 0; index < APP_MAX_CONNS; index++) {
            ConnId conn = {(uint32_t)index, app->slots[index].generation};
            UserId userId = 0;
            /* sessionsFindUser cũng loại các ô trống và kết nối chưa đăng nhập. */
            if (sessionsFindUser(app, conn, &userId) == OK) {
                (void)appPushToUser(app, userId, "SERVER_SHUTDOWN", payload);
            }
        }
        json_object_put(payload);
    } else {
        fprintf(stderr, "Failed to initialize server (error %d)\n", status);
    }

    appCleanup(app);
    free(app);
    return status == OK ? 0 : 1;
}
