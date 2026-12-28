#include "profile.h"
#include "server/storage/store.h"

#include <string.h>

enum {
    FIRST_WIN_GOAL = 1,
    TOTAL_WINS_GOAL = 100,
    WIN_STREAK_GOAL = 10,
    PLUS_FOUR_GOAL = 50,
    UNO_CALLS_GOAL = 300,
    TEAM_WINS_GOAL = 50,
    MATCHES_GOAL = 500,
    DIAMOND_ELO = 1800
};

static uint32_t earnedBadges(const ProfileStats *stats) {
    uint32_t badges = 0;
    if (stats->wins >= FIRST_WIN_GOAL) badges |= BADGE_FIRST_WIN;
    if (stats->wins >= TOTAL_WINS_GOAL) badges |= BADGE_WIN_100;
    if (stats->bestStreak >= WIN_STREAK_GOAL) badges |= BADGE_STREAK_10;
    if (stats->plus4 >= PLUS_FOUR_GOAL) badges |= BADGE_PLUS4;
    if (stats->unoCalls >= UNO_CALLS_GOAL) badges |= BADGE_UNO_MASTER;
    if (stats->teamWins >= TEAM_WINS_GOAL) badges |= BADGE_TEAM;
    if (stats->matches >= MATCHES_GOAL) badges |= BADGE_MATCHES;
    if (stats->peakElo >= DIAMOND_ELO) badges |= BADGE_DIAMOND;
    return badges;
}

/* Chặn tràn số để bộ đếm đã đạt tối đa không quay về 0. */
static uint32_t addCount(uint32_t base, uint32_t increment) {
    return increment > UINT32_MAX - base ? UINT32_MAX : base + increment;
}

static void updateCompetitiveStats(ProfileStats *stats, const PlayerResult *player,
                                   bool won, bool teamMode) {
    stats->wins = addCount(stats->wins, won);
    stats->teamWins = addCount(stats->teamWins, won && teamMode);
    stats->plus4 = addCount(stats->plus4, player->stats.plus4);
    stats->unoCalls = addCount(stats->unoCalls, player->stats.unoCalls);
    if (won) {
        stats->streak = stats->streak < 0            ? 1
                       : stats->streak == INT32_MAX ? INT32_MAX
                                                    : stats->streak + 1;
        if ((uint32_t)stats->streak > stats->bestStreak) {
            stats->bestStreak = (uint32_t)stats->streak;
        }
    } else {
        stats->streak = stats->streak > 0            ? -1
                       : stats->streak == INT32_MIN ? INT32_MIN
                                                    : stats->streak - 1;
    }
    if (player->eloAfter > stats->peakElo) stats->peakElo = player->eloAfter;
}

static Status computeSeat(Store *store, const MatchResult *result, Seat seat, ProfileDelta *out) {
    const PlayerResult *player = &result->players[seat];
    /* Ghế bot ban đầu có userId bằng 0. Người rời trận vẫn giữ userId. */
    int humanCount = 0;
    for (Seat other = 0; other < PROFILE_SEAT_COUNT; other++) {
        if (result->players[other].userId) humanCount++;
    }
    /* Đấu một mình với bot chỉ là luyện tập, nếu tính thì có thể cày thành tựu. */
    bool practice = humanCount < 2;
    ProfileStats before;
    Status status = storeProfileStats(store, player->userId, &before);
    if (status != OK) return status;

    ProfileStats after = before;
    after.matches = addCount(before.matches, 1);
    /* Các mốc này được ghi theo giá trị tuyệt đối, nên trận luyện tập giữ số liệu cũ. */
    if (!practice) {
        bool teamMode = result->mode == TWO_V_TWO || result->mode == SIDE;
        bool won = !player->left && (teamMode ? player->team == result->winnerTeam
                                              : seat == result->winnerSeat);
        updateCompetitiveStats(&after, player, won, teamMode);
    }
    *out = (ProfileDelta){.add = {.matches = after.matches - before.matches,
                                  .wins = after.wins - before.wins,
                                  .teamWins = after.teamWins - before.teamWins,
                                  .plus4 = after.plus4 - before.plus4,
                                  .unoCalls = after.unoCalls - before.unoCalls},
                          .streak = after.streak,
                          .bestStreak = after.bestStreak,
                          .peakElo = after.peakElo,
                          .unlocked = earnedBadges(&after) & ~earnedBadges(&before)};
    return OK;
}

Status profileForfeit(Store *store, const MatchResult *result, Seat seat, ProfileDelta *out) {
    if (!store || !result || !out || seat >= PROFILE_SEAT_COUNT) return BAD_REQUEST;
    if (!result->players[seat].left) return BAD_REQUEST;
    return computeSeat(store, result, seat, out);
}

Status profileCompute(Store *store, const MatchResult *result,
                      ProfileDelta out[PROFILE_SEAT_COUNT]) {
    if (!store || !result || !out || result->status == MATCH_ACTIVE) return BAD_REQUEST;
    ProfileDelta deltas[PROFILE_SEAT_COUNT] = {0};
    if (result->status == MATCH_FINALIZED) {
        for (Seat seat = 0; seat < PROFILE_SEAT_COUNT; seat++) {
            if (!result->players[seat].userId || result->players[seat].left) continue;
            Status status = computeSeat(store, result, seat, &deltas[seat]);
            if (status != OK) return status;
        }
    }
    memcpy(out, deltas, sizeof deltas);
    return OK;
}
