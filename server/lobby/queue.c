/*
 * Hàng chờ ghép trận: lưu ai đang chờ và chọn bốn người có ELO gần nhau.
 *
 *   queueAdd             thêm một lượt vào cuối hàng
 *   queuePickPlayers     chọn bốn người, chia đội và xếp ghế
 *   queueWidenEloRange   chờ càng lâu thì chấp nhận chênh lệch ELO càng lớn
 *   queueRemove          rút một lượt khỏi hàng
 *
 * Mỗi chế độ chơi có một hàng riêng. Một lượt là một người chơi đơn, hoặc cả party hai người.
 * File này chỉ xử lý dữ liệu. Phần nhận lệnh và gửi tin cho client nằm ở queue_runtime.c.
 */
#include "queue_internal.h"
#include <stdlib.h>
#include <string.h>

/* Hai chế độ này chia đội nên nhận party và cần cân bằng ELO giữa hai đội. */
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

Status queueAdd(Queue *queue, Mode mode, const QueueEntry *entry) {
    if (!queue || !entry || (unsigned)mode >= QUEUE_MODE_COUNT) return BAD_REQUEST;
    if (entry->count < 1 || entry->count > QUEUE_ENTRY_MAX_USERS) return BAD_REQUEST;
    bool isParty = entry->count == 2;
    if (isParty && entry->users[0] == entry->users[1]) return BAD_REQUEST;
    /* Party phải được chơi cùng đội, nên không vào được chế độ chơi đơn. */
    if (isParty && !isTeamMode(mode)) return INVALID_ACTION;
    for (size_t index = 0; index < entry->count; index++) {
        if (entry->users[index] == 0) return BAD_REQUEST;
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

bool queueRemove(Queue *queue, UserId user, Mode *outMode, QueueEntry *removed) {
    if (!queue || user == 0) return false;
    for (int mode = 0; mode < QUEUE_MODE_COUNT; mode++) {
        ModeQueue *modeQueue = &queue->modes[mode];
        for (size_t index = 0; index < modeQueue->count; index++) {
            if (!queueEntryHas(&modeQueue->entries[index], user)) continue;
            if (outMode) *outMode = (Mode)mode;
            if (removed) *removed = modeQueue->entries[index];
            /* Dồn mảng để các lượt còn lại giữ nguyên thứ tự đến. */
            size_t tail = modeQueue->count - index - 1;
            memmove(&modeQueue->entries[index], &modeQueue->entries[index + 1],
                    tail * sizeof modeQueue->entries[0]);
            modeQueue->count--;
            modeQueue->revision++;
            return true;
        }
    }
    return false;
}

bool queueWidenEloRange(Queue *queue, Mode mode, uint64_t nowMs,
                        bool outChanged[QUEUE_MAX_ENTRIES]) {
    ModeQueue *modeQueue = &queue->modes[mode];
    bool widened = false;
    for (size_t index = 0; index < modeQueue->count; index++) {
        QueueEntry *entry = &modeQueue->entries[index];
        uint64_t waitedMs = nowMs > entry->joinedMs ? nowMs - entry->joinedMs : 0;
        /* Bắt đầu ở 100 điểm, mỗi 5 giây nới thêm 50. Chờ đủ 30 giây thì ghép với mọi mức ELO. */
        int range = QUEUE_RANGE_ANY;
        if (waitedMs < QUEUE_ANYONE_MS) {
            range = QUEUE_RANGE_START + (int)(waitedMs / QUEUE_RANGE_STEP_MS) * QUEUE_RANGE_STEP;
        }
        outChanged[index] = range > entry->range;
        if (!outChanged[index]) continue;
        entry->range = range;
        widened = true;
    }
    if (widened) modeQueue->revision++;
    return widened;
}

bool queuePickPlayers(const Queue *queue, Mode mode, UserId outSeats[QUEUE_MATCH_SEATS]) {
    const ModeQueue *modeQueue = &queue->modes[mode];
    /* Ưu tiên người chờ lâu nhất. Nếu quanh họ chưa đủ người thì thử người chờ lâu thứ hai... */
    for (size_t oldest = 0; oldest < modeQueue->count; oldest++) {
        const QueueEntry *anchor = &modeQueue->entries[oldest];
        const QueueEntry *picked[QUEUE_MATCH_SEATS] = {anchor};
        bool taken[QUEUE_MAX_ENTRIES] = {false};
        size_t pickedCount = 1;
        size_t needed = QUEUE_MATCH_SEATS / anchor->count; /* Bốn người đơn hoặc hai party. */

        /* Bước 1. Mỗi lần lấy thêm một lượt có ELO gần anchor nhất, đến khi đủ. Người đơn chỉ
         * ghép với người đơn, party chỉ ghép với party. */
        while (pickedCount < needed) {
            size_t closest = modeQueue->count;
            int closestGap = 0;
            for (size_t index = oldest + 1; index < modeQueue->count; index++) {
                const QueueEntry *entry = &modeQueue->entries[index];
                int gap = abs(entry->elo - anchor->elo);
                if (taken[index] || entry->count != anchor->count || gap > anchor->range) continue;
                /* Khi chênh lệch bằng nhau thì người vào hàng trước được chọn. */
                if (closest == modeQueue->count || gap < closestGap) {
                    closest = index;
                    closestGap = gap;
                }
            }
            if (closest == modeQueue->count) break; /* Không còn ai phù hợp. */
            taken[closest] = true;
            picked[pickedCount++] = &modeQueue->entries[closest];
        }
        if (pickedCount < needed) continue;

        /* Bước 2. Chia đội cho bốn người đơn: xếp ELO từ cao xuống thấp, rồi cho người mạnh nhất
         * đi với người yếu nhất. Đây là cách chia có tổng ELO hai đội gần nhau nhất. */
        if (isTeamMode(mode) && needed == QUEUE_MATCH_SEATS) {
            for (size_t i = 0; i < needed; i++) {
                for (size_t j = i + 1; j < needed; j++) {
                    if (picked[j]->elo <= picked[i]->elo) continue;
                    const QueueEntry *held = picked[i];
                    picked[i] = picked[j];
                    picked[j] = held;
                }
            }
            const QueueEntry *weakest = picked[3];
            picked[3] = picked[2];
            picked[2] = picked[1];
            picked[1] = weakest;
        }

        /* Bước 3. Xếp ghế. Ở chế độ đội, hai người đầu là đội một, hai người sau là đội hai.
         * 2 vs 2 cho đồng đội ngồi đối diện, Side to Side cho đồng đội ngồi cạnh nhau. */
        static const Seat TWO_V_TWO_SEATS[QUEUE_MATCH_SEATS] = {0, 2, 1, 3};
        size_t player = 0;
        for (size_t pick = 0; pick < needed; pick++) {
            for (size_t member = 0; member < picked[pick]->count; member++, player++) {
                size_t seat = mode == TWO_V_TWO ? TWO_V_TWO_SEATS[player] : player;
                outSeats[seat] = picked[pick]->users[member];
            }
        }
        return true;
    }
    return false;
}
