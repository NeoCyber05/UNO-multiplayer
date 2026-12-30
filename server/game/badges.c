/*
 * Thành tựu: điều kiện mở và tên gửi cho client.
 *
 *   Sau mỗi trận   profile.c cộng thống kê -> badgesEarned -> thành tựu mới được lưu cùng kết quả
 *   Khi kết bạn    storeFriendReply mở BADGE_FRIEND cho cả hai người
 *   Khi xem hồ sơ  đọc các thành tựu đã lưu -> badgesJson -> client
 *
 * Thêm thành tựu mới: thêm bit vào BadgeBit (contracts.h), tên và điều kiện ở đây, rồi phần
 * hiển thị vào BADGES (client/src/data/mockData.js).
 */
#include "badges.h"

static const struct { BadgeBit bit; const char *key; } BADGE_KEYS[] = {
    {BADGE_FIRST_WIN, "first-win"}, {BADGE_WIN_100, "win-100"},
    {BADGE_STREAK_10, "streak-10"}, {BADGE_PLUS4, "plus4"},
    {BADGE_UNO_MASTER, "uno-master"}, {BADGE_TEAM, "team"},
    {BADGE_MATCHES, "matches-500"}, {BADGE_DIAMOND, "diamond"},
    {BADGE_FRIEND, "first-friend"}
};

uint32_t badgesEarned(const ProfileStats *stats) {
    uint32_t badges = 0;
    if (stats->wins >= 1) badges |= BADGE_FIRST_WIN;
    if (stats->wins >= 100) badges |= BADGE_WIN_100;
    if (stats->bestStreak >= 10) badges |= BADGE_STREAK_10;
    if (stats->plus4 >= 50) badges |= BADGE_PLUS4;
    if (stats->unoCalls >= 300) badges |= BADGE_UNO_MASTER;
    if (stats->teamWins >= 50) badges |= BADGE_TEAM;
    if (stats->matches >= 500) badges |= BADGE_MATCHES;
    if (stats->peakElo >= 1800) badges |= BADGE_DIAMOND;
    return badges;
}

json_object *badgesJson(uint32_t badges) {
    json_object *keys = json_object_new_array();
    for (size_t index = 0; index < sizeof BADGE_KEYS / sizeof BADGE_KEYS[0]; index++) {
        if (badges & BADGE_KEYS[index].bit) {
            json_object_array_add(keys, json_object_new_string(BADGE_KEYS[index].key));
        }
    }
    return keys;
}
