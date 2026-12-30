#include "profile.h"
#include "badges.h"
#include "server/storage/store.h"

#include <string.h>

/* Chặn tràn số để bộ đếm đã đạt tối đa không quay về 0. */
static uint32_t addCount(uint32_t base, uint32_t increment) {
    return increment > UINT32_MAX - base ? UINT32_MAX : base + increment;
}

static Status computeProfileDelta(Store *store, const MatchResult *result, Seat seat,
                                  ProfileDelta *out) {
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
        after.wins = addCount(after.wins, won);
        after.teamWins = addCount(after.teamWins, won && teamMode);
        after.plus4 = addCount(after.plus4, player->stats.plus4);
        after.unoCalls = addCount(after.unoCalls, player->stats.unoCalls);
        if (won) {
            after.streak = after.streak < 0            ? 1
                           : after.streak == INT32_MAX ? INT32_MAX
                                                       : after.streak + 1;
            if ((uint32_t)after.streak > after.bestStreak) {
                after.bestStreak = (uint32_t)after.streak;
            }
        } else {
            after.streak = after.streak > 0            ? -1
                           : after.streak == INT32_MIN ? INT32_MIN
                                                       : after.streak - 1;
        }
        if (player->eloAfter > after.peakElo) after.peakElo = player->eloAfter;
    }
    *out = (ProfileDelta){.add = {.matches = after.matches - before.matches,
                                  .wins = after.wins - before.wins,
                                  .teamWins = after.teamWins - before.teamWins,
                                  .plus4 = after.plus4 - before.plus4,
                                  .unoCalls = after.unoCalls - before.unoCalls},
                          .streak = after.streak,
                          .bestStreak = after.bestStreak,
                          .peakElo = after.peakElo,
                          .unlocked = badgesEarned(&after) & ~badgesEarned(&before)};
    return OK;
}

Status profileForfeit(Store *store, const MatchResult *result, Seat seat, ProfileDelta *out) {
    if (!store || !result || !out || seat >= PROFILE_SEAT_COUNT) return BAD_REQUEST;
    if (!result->players[seat].left) return BAD_REQUEST;
    return computeProfileDelta(store, result, seat, out);
}

Status profileCompute(Store *store, const MatchResult *result,
                      ProfileDelta out[PROFILE_SEAT_COUNT]) {
    if (!store || !result || !out || result->status == MATCH_ACTIVE) return BAD_REQUEST;
    ProfileDelta deltas[PROFILE_SEAT_COUNT] = {0};
    if (result->status == MATCH_FINALIZED) {
        for (Seat seat = 0; seat < PROFILE_SEAT_COUNT; seat++) {
            if (!result->players[seat].userId || result->players[seat].left) continue;
            Status status = computeProfileDelta(store, result, seat, &deltas[seat]);
            if (status != OK) return status;
        }
    }
    memcpy(out, deltas, sizeof deltas);
    return OK;
}
