#define _POSIX_C_SOURCE 200809L
#include "app_internal.h"
#include "server/auth/accounts.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/social.h"
#include <string.h>
#include <time.h>

enum {
    MS_PER_SECOND = 1000,
    NS_PER_MS = 1000000,
    /* Một người ra lệnh, các ghế phòng, thành viên nhóm và người mời. */
    PRESENCE_WATCH_MAX = 1 + ROOM_MAX_SEATS + PARTY_MAX_MEMBERS + 1
};

/* Chụp trạng thái trước lệnh để chỉ báo cho bạn bè khi có thay đổi. */
typedef struct {
    UserId users[PRESENCE_WATCH_MAX];
    Presence before[PRESENCE_WATCH_MAX];
    size_t count;
} PresenceWatch;

typedef enum {
    COMMAND_UNKNOWN, COMMAND_HELLO, COMMAND_PING, COMMAND_ACCOUNT, COMMAND_ROOM,
    COMMAND_QUEUE, COMMAND_SOCIAL, COMMAND_MATCH
} CommandGroup;

static CommandGroup commandGroup(const char *type) {
    static const struct {
        const char *name;
        CommandGroup group;
    } commands[] = {
        {"HELLO", COMMAND_HELLO}, {"PING", COMMAND_PING},
        {"REGISTER", COMMAND_ACCOUNT}, {"LOGIN", COMMAND_ACCOUNT},
        {"RESUME", COMMAND_ACCOUNT}, {"LOGOUT", COMMAND_ACCOUNT},
        {"ROOM_CREATE", COMMAND_ROOM}, {"ROOM_JOIN", COMMAND_ROOM},
        {"ROOM_LEAVE", COMMAND_ROOM}, {"ROOM_BOT", COMMAND_ROOM},
        {"ROOM_KICK", COMMAND_ROOM}, {"ROOM_MODE", COMMAND_ROOM},
        {"ROOM_START", COMMAND_ROOM}, {"INVITE_SEND", COMMAND_ROOM},
        {"INVITE_REPLY", COMMAND_ROOM}, {"PARTY_LEAVE", COMMAND_ROOM},
        {"QUEUE_JOIN", COMMAND_QUEUE}, {"QUEUE_LEAVE", COMMAND_QUEUE},
        {"FRIEND_LIST", COMMAND_SOCIAL}, {"FRIEND_REQUEST", COMMAND_SOCIAL},
        {"FRIEND_REPLY", COMMAND_SOCIAL}, {"PROFILE_GET", COMMAND_SOCIAL},
        {"PROFILE_UPDATE", COMMAND_SOCIAL}, {"LEADERBOARD_GET", COMMAND_SOCIAL},
        {"LOBBY_GET", COMMAND_SOCIAL},
        {"PLAY", COMMAND_MATCH}, {"DRAW", COMMAND_MATCH}, {"PASS", COMMAND_MATCH},
        {"SAY_UNO", COMMAND_MATCH}, {"DRAFT_PICK", COMMAND_MATCH},
        {"MATCH_LEAVE", COMMAND_MATCH}, {"CHAT", COMMAND_MATCH}
    };
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        if (strcmp(type, commands[i].name) == 0) return commands[i].group;
    }
    return COMMAND_UNKNOWN;
}

static void watchAdd(App *app, PresenceWatch *watch, UserId user) {
    if (user == 0 || watch->count >= PRESENCE_WATCH_MAX) return;
    for (size_t index = 0; index < watch->count; index++) {
        if (watch->users[index] == user) return;
    }
    watch->users[watch->count] = user;
    watch->before[watch->count] = socialPresenceOf(app, user);
    watch->count++;
}

/* Theo dõi người ra lệnh và những người có thể đổi trạng thái khi phòng
 * đổi thành viên, nhóm giải tán hoặc vào hàng chờ. */
static void watchBegin(App *app, PresenceWatch *watch, UserId actor) {
    memset(watch, 0, sizeof *watch);
    watchAdd(app, watch, actor);
    const Room *room = roomsFindByUser(app->rooms, actor);
    for (int seat = 0; room && seat < ROOM_MAX_SEATS; seat++) {
        if (room->seats[seat].occupied && !room->seats[seat].isBot) {
            watchAdd(app, watch, room->seats[seat].userId);
        }
    }
    const Party *party = partyFindByUser(app->rooms, actor);
    for (size_t member = 0; party && member < party->memberCount; member++) {
        watchAdd(app, watch, party->members[member]);
    }
}

/* Chấp nhận lời mời vào nhóm có thể đổi cả trạng thái của người mời. */
static void watchInviter(App *app, PresenceWatch *watch, const Envelope *envelope) {
    json_object *idObj = NULL;
    if (!envelope->payload || !json_object_object_get_ex(envelope->payload, "inviteId", &idObj) ||
        !json_object_is_type(idObj, json_type_string)) {
        return;
    }
    const char *inviteId = json_object_get_string(idObj);
    const Invite *invite = roomsFindInvite(app->rooms, inviteId);
    if (invite) watchAdd(app, watch, invite->senderId);
}

static void watchEnd(App *app, PresenceWatch *watch) {
    for (size_t index = 0; index < watch->count; index++) {
        Presence now = socialPresenceOf(app, watch->users[index]);
        /* onMatchStart đã báo in_match cho bạn bè, bỏ qua để tránh gửi trùng. */
        if (now != watch->before[index] && now != PRESENCE_IN_MATCH) {
            socialPresence(app, watch->users[index]);
        }
    }
}

/* Bao quanh lệnh phòng hoặc hàng chờ để so trạng thái trước và sau xử lý. */
static Status dispatchWatched(App *app, ConnId conn, UserId actor, const Envelope *envelope,
                              Status (*handle)(App *, ConnId, UserId, const Envelope *)) {
    PresenceWatch watch;
    watchBegin(app, &watch, actor);
    if (strcmp(envelope->type, "INVITE_REPLY") == 0) watchInviter(app, &watch, envelope);
    Status result = handle(app, conn, actor, envelope);
    watchEnd(app, &watch);
    return result;
}

void appUserLeave(App *app, ConnId conn, UserId user) {
    if (!app || user == 0) return;
    PresenceWatch watch;
    memset(&watch, 0, sizeof watch);
    /* Không cần chụp trạng thái hiện diện khi máy chủ đang đóng toàn bộ kết nối. */
    if (app->running) watchBegin(app, &watch, user);
    /* Báo mất kết nối cho trận khi phiên còn gắn. Ghế trong trận đang chạy
     * được giữ để người chơi vào lại qua RESUME hoặc LOGIN. */
    app->leavingUser = user;
    (void)matchesConnected(app->matches, user, false, appNowMs());
    app->leavingUser = 0;
    /* Rút cả nhóm khỏi hàng chờ khi còn tra được thành viên, trước khi giải tán. */
    queueUserGone(app, user);
    roomsDisconnect(app, user);
    sessionsDisconnect(app, conn);
    /* Đợi ngắt phiên để trạng thái gửi cho bạn bè phản ánh việc mất kết nối. */
    watchEnd(app, &watch);
}

static Status replyHello(App *app, ConnId conn, int32_t id) {
    /* Client hiển thị giờ thực. Bộ đếm deadline dùng đồng hồ monotonic. */
    struct timespec wallClock = {0};
    clock_gettime(CLOCK_REALTIME, &wallClock);
    uint64_t serverTimeMs = (uint64_t)wallClock.tv_sec * MS_PER_SECOND +
                            (uint64_t)(wallClock.tv_nsec / NS_PER_MS);
    json_object *payload = json_object_new_object();
    if (!payload) return BUSY;
    json_object_object_add(payload, "serverTimeMs", json_object_new_int64(serverTimeMs));
    Status sent = appSendOk(app, conn, id, payload);
    json_object_put(payload);
    return sent;
}

static Status dispatchMatch(App *app, ConnId conn, UserId user, const Envelope *envelope,
                            uint64_t nowMs) {
    /* matchesHandle có thể phát GAME_STATE trước phản hồi mang id yêu cầu. */
    Status result = matchesHandle(app->matches, user, envelope, nowMs);
    appReplyStatus(app, conn, envelope->id, result);
    return OK;
}

/**
 * @brief Nhận một frame đầy đủ từ connRead và chuyển tới module xử lý.
 *
 * Lệnh phòng, hàng chờ, xã hội và trận đấu cần phiên đăng nhập. Phiên được kiểm tra
 * một lần tại đây nên các handler phía sau nhận sẵn UserId hợp lệ.
 *
 * @param[in] envelope Frame đã giải mã, chỉ hợp lệ trong lúc hàm chạy.
 * @param[in] context  AppFrameContext do vòng poll tạo cho socket đang đọc.
 * @return OK để tiếp tục đọc. Mã khác OK khiến vòng lặp đóng kết nối.
 */
Status appOnFrame(const Envelope *envelope, void *context) {
    const AppFrameContext *frame = context;
    App *app = frame->app;
    ConnId conn = {frame->slotIndex, frame->generation};
    /* Lệnh trước trong cùng lần đọc có thể đã đóng hoặc cấp lại ô này. */
    AppConnSlot *slot = appLiveSlot(app, conn);
    if (!slot) return BAD_REQUEST;

    uint64_t nowMs = appNowMs();
    slot->lastFrameMs = nowMs;

    CommandGroup group = commandGroup(envelope->type);
    switch (group) {
        case COMMAND_HELLO: return replyHello(app, conn, envelope->id);
        case COMMAND_PING: return appSendOk(app, conn, envelope->id, NULL);
        case COMMAND_ACCOUNT: return accountsHandle(app, conn, envelope);
        case COMMAND_UNKNOWN:
            /* TIMEOUT và UNO_PENALTY do máy chủ sinh ra. Client vẫn có thể gửi lệnh tiếp. */
            appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
            return OK;
        default:
            break;
    }

    UserId user = 0;
    if (sessionsUser(app, conn, &user) != OK) {
        appReplyStatus(app, conn, envelope->id, UNAUTHENTICATED);
        return OK;
    }
    switch (group) {
        case COMMAND_ROOM: return dispatchWatched(app, conn, user, envelope, roomsHandle);
        case COMMAND_QUEUE: return dispatchWatched(app, conn, user, envelope, queueHandle);
        case COMMAND_SOCIAL: return socialHandle(app, conn, user, envelope);
        case COMMAND_MATCH: return dispatchMatch(app, conn, user, envelope, nowMs);
        default: return BAD_REQUEST;
    }
}
