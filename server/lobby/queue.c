#include "queue_internal.h"
#include <stdlib.h>
#include <string.h>

enum { TEAM_COUNT = 2, TEAM_SIZE = 2 };

/* 2v2 xếp đồng đội xen kẽ, còn side giữ họ ngồi cạnh nhau. */
static const Seat TWO_V_TWO_TEAMS[TEAM_COUNT][TEAM_SIZE] = {{0, 2}, {1, 3}};
static const Seat SIDE_TEAMS[TEAM_COUNT][TEAM_SIZE] = {{0, 1}, {2, 3}};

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
    QueueEntry copy = {{0, 0}, entry->count};
    memcpy(copy.users, entry->users, entry->count * sizeof copy.users[0]);
    modeQueue->entries[modeQueue->count++] = copy;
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

static void placeSeats(const ModeQueue *modeQueue, Mode mode, const size_t picked[],
                        size_t pickedCount, UserId seats[QUEUE_MATCH_SEATS]) {
    bool taken[QUEUE_MATCH_SEATS] = {false};
    bool teamMode = isTeamMode(mode);
    const Seat (*teams)[TEAM_SIZE] = mode == SIDE ? SIDE_TEAMS : TWO_V_TWO_TEAMS;
    size_t nextTeam = 0;
    memset(seats, 0, QUEUE_MATCH_SEATS * sizeof seats[0]);
    /* Xếp party trước để mỗi nhóm nhận nguyên một đội, rồi điền người chơi đơn. */
    for (size_t pick = 0; teamMode && pick < pickedCount; pick++) {
        const QueueEntry *entry = &modeQueue->entries[picked[pick]];
        if (entry->count != TEAM_SIZE || nextTeam >= TEAM_COUNT) continue;
        for (size_t member = 0; member < TEAM_SIZE; member++) {
            Seat seat = teams[nextTeam][member];
            seats[seat] = entry->users[member];
            taken[seat] = true;
        }
        nextTeam++;
    }
    size_t nextSeat = 0;
    for (size_t pick = 0; pick < pickedCount; pick++) {
        const QueueEntry *entry = &modeQueue->entries[picked[pick]];
        if (teamMode && entry->count == TEAM_SIZE) continue;
        for (size_t member = 0; member < entry->count; member++) {
            while (nextSeat < QUEUE_MATCH_SEATS && taken[nextSeat]) nextSeat++;
            if (nextSeat >= QUEUE_MATCH_SEATS) return;
            seats[nextSeat] = entry->users[member];
            taken[nextSeat] = true;
        }
    }
}

/* Duyệt theo thứ tự đến và quay lui để chọn đúng bốn người.
 * Với [party, solo, party], bỏ qua lượt solo để ghép được hai party. */
static bool findEarliestSet(const ModeQueue *modeQueue, size_t start, size_t players,
                              size_t picked[QUEUE_MATCH_SEATS], size_t *pickedCount) {
    if (players == QUEUE_MATCH_SEATS) return true;
    for (size_t index = start; index < modeQueue->count; index++) {
        size_t entrySize = modeQueue->entries[index].count;
        if (players + entrySize > QUEUE_MATCH_SEATS) continue;
        picked[(*pickedCount)++] = index;
        if (findEarliestSet(modeQueue, index + 1, players + entrySize, picked, pickedCount)) {
            return true;
        }
        (*pickedCount)--;
    }
    return false;
}

bool queuePick(const Queue *queue, Mode mode, UserId outSeats[QUEUE_MATCH_SEATS],
                size_t outIndexes[QUEUE_MATCH_SEATS], size_t *outEntryCount) {
    if (!queue || !validMode(mode) || !outSeats || !outIndexes || !outEntryCount) return false;
    const ModeQueue *modeQueue = &queue->modes[mode];
    size_t pickedCount = 0;
    *outEntryCount = 0;
    if (!findEarliestSet(modeQueue, 0, 0, outIndexes, &pickedCount)) return false;
    *outEntryCount = pickedCount;
    placeSeats(modeQueue, mode, outIndexes, pickedCount, outSeats);
    return true;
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
