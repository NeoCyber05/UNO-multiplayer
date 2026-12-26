#include "queue_internal.h"
#include <stdlib.h>
#include <string.h>

enum { TEAM_COUNT = 2, TEAM_SIZE = 2 };

/* 2v2 xếp đồng đội xen kẽ, còn side giữ họ ngồi cạnh nhau. */
static const Seat TWO_V_TWO_TEAMS[TEAM_COUNT][TEAM_SIZE] = {{0, 2}, {1, 3}};
static const Seat SIDE_TEAMS[TEAM_COUNT][TEAM_SIZE] = {{0, 1}, {2, 3}};

typedef struct {
    UserId user;
    int elo;
} QueueSeat;

static bool validMode(Mode mode) {
    return (unsigned)mode < QUEUE_MODE_COUNT;
}

static bool isTeamMode(Mode mode) {
    return mode == TWO_V_TWO || mode == SIDE;
}

bool queueEntryHas(const QueueEntry *entry, UserId user) {
    for (size_t index = 0; index < entry->count; index++) {
        if (entry->users[index] == user) return true;
    }
    return false;
}

Status queueInit(Queue **outQueue) {
    if (!outQueue) return BAD_REQUEST;
    *outQueue = calloc(1, sizeof(Queue));
    return *outQueue ? OK : STORAGE_ERROR;
}

void queueDestroy(Queue *queue) {
    free(queue);
}

bool queueContains(const Queue *queue, UserId user) {
    if (!queue || user == 0) return false;
    for (int mode = 0; mode < QUEUE_MODE_COUNT; mode++) {
        const ModeQueue *modeQueue = &queue->modes[mode];
        for (size_t index = 0; index < modeQueue->count; index++) {
            if (queueEntryHas(&modeQueue->entries[index], user)) return true;
        }
    }
    return false;
}

static Status validateEntry(Mode mode, const QueueEntry *entry) {
    if (entry->count < 1 || entry->count > QUEUE_ENTRY_MAX_USERS) return BAD_REQUEST;
    for (size_t index = 0; index < entry->count; index++) {
        if (entry->users[index] == 0) return BAD_REQUEST;
    }
    if (entry->count == TEAM_SIZE && entry->users[0] == entry->users[1]) return BAD_REQUEST;
    /* Party cần cùng đội, vì vậy không ghép vào mode chơi đơn. */
    if (entry->count == TEAM_SIZE && !isTeamMode(mode)) return INVALID_ACTION;
    return OK;
}

Status queueAdd(Queue *queue, Mode mode, const QueueEntry *entry) {
    if (!queue || !entry || !validMode(mode)) return BAD_REQUEST;
    Status status = validateEntry(mode, entry);
    if (status != OK) return status;
    for (size_t index = 0; index < entry->count; index++) {
        if (queueContains(queue, entry->users[index])) return BUSY;
    }
    ModeQueue *modeQueue = &queue->modes[mode];
    if (modeQueue->count >= QUEUE_MAX_ENTRIES) return SERVER_FULL;
    QueueEntry *added = &modeQueue->entries[modeQueue->count++];
    *added = *entry;
    added->range = QUEUE_RANGE_START;
    modeQueue->revision++;
    return OK;
}

/* Dồn mảng để các lượt còn lại giữ nguyên thứ tự đến. */
static void eraseAt(ModeQueue *modeQueue, size_t index) {
    size_t tail = modeQueue->count - index - 1;
    memmove(&modeQueue->entries[index], &modeQueue->entries[index + 1],
            tail * sizeof modeQueue->entries[0]);
    modeQueue->count--;
    modeQueue->revision++;
}

bool queueRemove(Queue *queue, UserId user, Mode *outMode, QueueEntry *removed) {
    if (!queue || user == 0) return false;
    for (int mode = 0; mode < QUEUE_MODE_COUNT; mode++) {
        ModeQueue *modeQueue = &queue->modes[mode];
        for (size_t index = 0; index < modeQueue->count; index++) {
            if (!queueEntryHas(&modeQueue->entries[index], user)) continue;
            if (outMode) *outMode = (Mode)mode;
            if (removed) *removed = modeQueue->entries[index];
            eraseAt(modeQueue, index);
            return true;
        }
    }
    return false;
}

static void swapSeats(QueueSeat seats[], Seat first, Seat second) {
    QueueSeat held = seats[first];
    seats[first] = seats[second];
    seats[second] = held;
}

static int teamGap(const QueueSeat seats[], const Seat (*teams)[TEAM_SIZE]) {
    return abs(seats[teams[0][0]].elo + seats[teams[0][1]].elo -
               seats[teams[1][0]].elo - seats[teams[1][1]].elo);
}

/* Người ở ghế đầu có ba lựa chọn đồng đội, giữ cách chia có hai đội gần ELO nhất. */
static void balanceTeams(QueueSeat seats[], const Seat (*teams)[TEAM_SIZE]) {
    Seat partner = teams[0][1];
    Seat best = partner;
    int bestGap = teamGap(seats, teams);
    for (size_t member = 0; member < TEAM_SIZE; member++) {
        Seat other = teams[1][member];
        swapSeats(seats, partner, other);
        int gap = teamGap(seats, teams);
        swapSeats(seats, partner, other);
        if (gap < bestGap) {
            bestGap = gap;
            best = other;
        }
    }
    swapSeats(seats, partner, best);
}

/* Các lượt đã chọn luôn cùng cỡ: bốn người đơn hoặc hai party. */
static void placeSeats(const ModeQueue *modeQueue, Mode mode, const size_t picked[],
                       size_t pickedCount, UserId outSeats[QUEUE_MATCH_SEATS]) {
    QueueSeat seats[QUEUE_MATCH_SEATS] = {{0, 0}};
    const Seat (*teams)[TEAM_SIZE] = mode == SIDE ? SIDE_TEAMS : TWO_V_TWO_TEAMS;
    for (size_t pick = 0; pick < pickedCount; pick++) {
        const QueueEntry *entry = &modeQueue->entries[picked[pick]];
        for (size_t member = 0; member < entry->count; member++) {
            size_t seat = entry->count == TEAM_SIZE ? teams[pick][member] : pick;
            seats[seat] = (QueueSeat){entry->users[member], entry->elo};
        }
    }
    if (isTeamMode(mode) && pickedCount == QUEUE_MATCH_SEATS) balanceTeams(seats, teams);
    for (size_t seat = 0; seat < QUEUE_MATCH_SEATS; seat++) outSeats[seat] = seats[seat].user;
}

int queueRange(uint64_t waitedMs) {
    if (waitedMs >= QUEUE_ANYONE_MS) return QUEUE_RANGE_ANY;
    return QUEUE_RANGE_START + (int)(waitedMs / QUEUE_RANGE_STEP_MS) * QUEUE_RANGE_STEP;
}

bool queueWiden(Queue *queue, Mode mode, uint64_t nowMs, bool outChanged[QUEUE_MAX_ENTRIES]) {
    if (!queue || !validMode(mode) || !outChanged) return false;
    ModeQueue *modeQueue = &queue->modes[mode];
    bool widened = false;
    for (size_t index = 0; index < modeQueue->count; index++) {
        QueueEntry *entry = &modeQueue->entries[index];
        int range = queueRange(nowMs > entry->joinedMs ? nowMs - entry->joinedMs : 0);
        outChanged[index] = range > entry->range;
        if (!outChanged[index]) continue;
        entry->range = range;
        widened = true;
    }
    if (widened) modeQueue->revision++;
    return widened;
}

/* Tìm lượt cùng cỡ, chưa được chọn và gần ELO của gốc nhất. Khi bằng nhau, lượt đến trước
 * được giữ. Trả modeQueue->count nếu không còn lượt nào phù hợp. */
static size_t findClosest(const ModeQueue *modeQueue, size_t anchorIndex, const bool taken[]) {
    const QueueEntry *anchor = &modeQueue->entries[anchorIndex];
    size_t closest = modeQueue->count;
    int closestGap = 0;
    for (size_t index = anchorIndex + 1; index < modeQueue->count; index++) {
        const QueueEntry *entry = &modeQueue->entries[index];
        int gap = abs(entry->elo - anchor->elo);
        if (taken[index] || entry->count != anchor->count || gap > anchor->range) continue;
        if (closest == modeQueue->count || gap < closestGap) {
            closest = index;
            closestGap = gap;
        }
    }
    return closest;
}

bool queuePick(const Queue *queue, Mode mode, UserId outSeats[QUEUE_MATCH_SEATS],
               size_t outIndexes[QUEUE_MATCH_SEATS], size_t *outEntryCount) {
    if (!queue || !validMode(mode) || !outSeats || !outIndexes || !outEntryCount) return false;
    const ModeQueue *modeQueue = &queue->modes[mode];
    *outEntryCount = 0;
    for (size_t oldest = 0; oldest < modeQueue->count; oldest++) {
        size_t needed = QUEUE_MATCH_SEATS / modeQueue->entries[oldest].count;
        bool taken[QUEUE_MAX_ENTRIES] = {false};
        size_t count = 0;
        for (size_t next = oldest; next < modeQueue->count;
             next = findClosest(modeQueue, oldest, taken)) {
            taken[next] = true;
            outIndexes[count++] = next;
            if (count < needed) continue;
            *outEntryCount = count;
            placeSeats(modeQueue, mode, outIndexes, count, outSeats);
            return true;
        }
    }
    return false;
}

void queueTake(Queue *queue, Mode mode, const size_t indexes[], size_t count) {
    if (!queue || !validMode(mode) || !indexes) return;
    ModeQueue *modeQueue = &queue->modes[mode];
    bool drop[QUEUE_MAX_ENTRIES] = {false};
    for (size_t index = 0; index < count; index++) {
        if (indexes[index] < modeQueue->count) drop[indexes[index]] = true;
    }
    size_t kept = 0;
    for (size_t index = 0; index < modeQueue->count; index++) {
        if (!drop[index]) modeQueue->entries[kept++] = modeQueue->entries[index];
    }
    if (kept != modeQueue->count) modeQueue->revision++;
    modeQueue->count = kept;
}
