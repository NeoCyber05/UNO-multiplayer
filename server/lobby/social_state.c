#include "social_internal.h"
#include "server/auth/accounts.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/game/rating.h"
#include "server/lobby/queue.h"
#include "server/lobby/rooms.h"
#include "server/storage/store.h"

enum { MS_PER_SECOND = 1000 };

/* Thứ tự phải khớp với Mode để ghi đúng thống kê từng chế độ. */
static const char *const MODE_KEYS[STORE_MODE_COUNT] = {"classic", "2v2", "side", "draft"};

static const char *const PRESENCE_KEYS[] = {"offline", "idle", "online", "in_match"};

static const struct { BadgeBit bit; const char *key; } BADGE_KEYS[] = {
    {BADGE_FIRST_WIN, "first-win"}, {BADGE_WIN_100, "win-100"},
    {BADGE_STREAK_10, "streak-10"}, {BADGE_PLUS4, "plus4"},
    {BADGE_UNO_MASTER, "uno-master"}, {BADGE_TEAM, "team"},
    {BADGE_MATCHES, "matches-500"}, {BADGE_DIAMOND, "diamond"}
};

Presence socialPresenceOf(App *app, UserId user) {
    if (!app || user == 0) return PRESENCE_OFFLINE;
    ConnId conn;
    if (sessionsFindConn(app, user, &conn) != OK) return PRESENCE_OFFLINE;
    if (matchesContains(app->matches, user)) return PRESENCE_IN_MATCH;
    if (roomsFindByUser(app->rooms, user) || partyFindByUser(app->rooms, user) ||
        queueContains(app->queue, user)) {
        return PRESENCE_ONLINE;
    }
    return PRESENCE_IDLE;
}

const char *socialPresenceKey(Presence presence) {
    size_t keyCount = sizeof PRESENCE_KEYS / sizeof PRESENCE_KEYS[0];
    if ((size_t)presence >= keyCount) return PRESENCE_KEYS[PRESENCE_OFFLINE];
    return PRESENCE_KEYS[presence];
}

static json_object *tagJson(UserId user) {
    char tag[ACCOUNT_TAG_SIZE];
    accountsFormatTag(user, tag);
    return json_object_new_string(tag);
}

/* Chỉ đưa thông tin công khai vào danh sách bạn, xếp hạng và hồ sơ. */
static void addIdentity(json_object *object, UserId user, const char *name,
                         const char *avatar, int elo) {
    json_object_object_add(object, "userId", jsonUserId(user));
    json_object_object_add(object, "tag", tagJson(user));
    json_object_object_add(object, "name", json_object_new_string(name));
    json_object_object_add(object, "avatar", json_object_new_string(avatar));
    json_object_object_add(object, "elo", json_object_new_int(elo));
}

static json_object *friendRowJson(App *app, const FriendRow *row) {
    json_object *object = json_object_new_object();
    bool pending = row->link != FRIEND_ACCEPTED;
    bool incoming = row->link == FRIEND_PENDING_IN;
    /* Chỉ bạn bè đã chấp nhận mới thấy trạng thái hiện diện. */
    Presence presence = pending ? PRESENCE_OFFLINE : socialPresenceOf(app, row->userId);
    addIdentity(object, row->userId, row->name, row->avatar, row->elo);
    json_object_object_add(object, "presence",
                           json_object_new_string(socialPresenceKey(presence)));
    json_object_object_add(object, "online",
                           json_object_new_boolean(presence != PRESENCE_OFFLINE));
    json_object_object_add(object, "pending", json_object_new_boolean(pending));
    json_object_object_add(object, "incoming", json_object_new_boolean(incoming));
    /* Chỉ người nhận cần requestId để phản hồi lời mời kết bạn. */
    if (incoming) json_object_object_add(object, "requestId", jsonUserId(row->userId));
    return object;
}

static json_object *friendsArrayJson(App *app, const FriendRow rows[], size_t count) {
    json_object *friends = json_object_new_array();
    for (size_t index = 0; index < count; index++) {
        json_object_array_add(friends, friendRowJson(app, &rows[index]));
    }
    return friends;
}

Status socialFriendStateJson(App *app, UserId user, json_object **outJson) {
    FriendRow rows[STORE_FRIEND_MAX];
    size_t count = 0;
    Status status = storeFriendList(app->store, user, rows, &count);
    if (status != OK) return status;
    *outJson = json_object_new_object();
    json_object_object_add(*outJson, "friends", friendsArrayJson(app, rows, count));
    return OK;
}

static json_object *leaderboardEntryJson(const LeaderboardEntry *entry) {
    json_object *object = json_object_new_object();
    addIdentity(object, entry->userId, entry->name, entry->avatar, entry->elo);
    json_object_object_add(object, "rank",
                           json_object_new_string(ratingRankKey(ratingRank(entry->elo))));
    return object;
}

Status socialLeaderboardJson(App *app, json_object **outJson) {
    LeaderboardEntry entries[STORE_LEADERBOARD_MAX];
    size_t count = 0;
    Status status = storeLeaderboard(app->store, entries, &count);
    if (status != OK) return status;
    *outJson = json_object_new_array();
    for (size_t index = 0; index < count; index++) {
        json_object_array_add(*outJson, leaderboardEntryJson(&entries[index]));
    }
    return OK;
}

static json_object *statsJson(const ProfileStats *stats) {
    json_object *object = json_object_new_object();
    json_object_object_add(object, "matches", json_object_new_int64(stats->matches));
    json_object_object_add(object, "wins", json_object_new_int64(stats->wins));
    json_object_object_add(object, "teamWins", json_object_new_int64(stats->teamWins));
    json_object_object_add(object, "plus4", json_object_new_int64(stats->plus4));
    json_object_object_add(object, "unoCalls", json_object_new_int64(stats->unoCalls));
    json_object_object_add(object, "streak", json_object_new_int(stats->streak));
    json_object_object_add(object, "bestStreak", json_object_new_int64(stats->bestStreak));
    json_object_object_add(object, "peakElo", json_object_new_int(stats->peakElo));
    return object;
}

json_object *socialBadgesJson(uint32_t badges) {
    json_object *keys = json_object_new_array();
    size_t badgeCount = sizeof BADGE_KEYS / sizeof BADGE_KEYS[0];
    for (size_t index = 0; index < badgeCount; index++) {
        if (badges & BADGE_KEYS[index].bit) {
            json_object_array_add(keys, json_object_new_string(BADGE_KEYS[index].key));
        }
    }
    return keys;
}

static json_object *modesJson(const Profile *profile) {
    json_object *modes = json_object_new_array();
    for (size_t mode = 0; mode < STORE_MODE_COUNT; mode++) {
        json_object *object = json_object_new_object();
        json_object_object_add(object, "key", json_object_new_string(MODE_KEYS[mode]));
        json_object_object_add(object, "matches",
                               json_object_new_int64(profile->modes[mode].matches));
        json_object_object_add(object, "wins", json_object_new_int64(profile->modes[mode].wins));
        json_object_array_add(modes, object);
    }
    return modes;
}

static const char *modeKey(Mode mode) {
    return (size_t)mode < STORE_MODE_COUNT ? MODE_KEYS[mode] : MODE_KEYS[CLASSIC];
}

static json_object *historyJson(const Profile *profile) {
    json_object *history = json_object_new_array();
    for (size_t index = 0; index < profile->historyCount; index++) {
        const HistoryRow *row = &profile->history[index];
        json_object *object = json_object_new_object();
        json_object_object_add(object, "matchId", json_object_new_string(row->matchId));
        json_object_object_add(object, "mode", json_object_new_string(modeKey(row->mode)));
        json_object_object_add(object, "ranked", json_object_new_boolean(row->ranked));
        json_object_object_add(object, "won", json_object_new_boolean(row->won));
        json_object_object_add(object, "delta", json_object_new_int(row->eloDelta));
        /* SQLite lưu giây Unix, giao thức dùng mili giây. */
        json_object_object_add(object, "when",
                               json_object_new_int64(row->endedAt * MS_PER_SECOND));
        json_object_array_add(history, object);
    }
    return history;
}

static json_object *profileJson(const Profile *profile) {
    json_object *object = json_object_new_object();
    addIdentity(object, profile->userId, profile->name, profile->avatar, profile->elo);
    json_object_object_add(object, "rank",
                           json_object_new_string(ratingRankKey(ratingRank(profile->elo))));
    json_object_object_add(object, "stats", statsJson(&profile->stats));
    json_object_object_add(object, "badges", socialBadgesJson(profile->badges));
    json_object_object_add(object, "modes", modesJson(profile));
    json_object_object_add(object, "history", historyJson(profile));
    return object;
}

void socialPushFriendState(App *app, UserId user) {
    /* Người đã ngắt kết nối sẽ nhận lại danh sách ở lần đăng nhập sau. */
    if (socialPresenceOf(app, user) == PRESENCE_OFFLINE) return;
    json_object *state = NULL;
    if (socialFriendStateJson(app, user, &state) != OK) return;
    (void)appPush(app, user, "FRIEND_STATE", state);
    json_object_put(state);
}

void socialPresence(App *app, UserId user) {
    if (!app || !app->store || user == 0) return;
    FriendRow rows[STORE_FRIEND_MAX];
    size_t count = 0;
    if (storeFriendList(app->store, user, rows, &count) != OK) return;

    json_object *own = json_object_new_object();
    json_object_object_add(own, "friends", friendsArrayJson(app, rows, count));
    /* Dù tài khoản vừa mất kết nối, vẫn gửi cập nhật cho bạn bè. */
    (void)appPush(app, user, "FRIEND_STATE", own);
    json_object_put(own);

    /* Client thay cả danh sách khi nhận FRIEND_STATE, nên gửi bản đầy đủ. */
    for (size_t index = 0; index < count; index++) {
        if (rows[index].link == FRIEND_ACCEPTED) socialPushFriendState(app, rows[index].userId);
    }
}

Status socialProfileJson(App *app, UserId user, json_object **outJson) {
    Profile profile;
    Status status = storeProfileGet(app->store, user, &profile);
    if (status != OK) return status;
    *outJson = profileJson(&profile);
    return OK;
}
