#ifndef UNO_QUEUE_INTERNAL_H
#define UNO_QUEUE_INTERNAL_H

#include "queue.h"

enum { QUEUE_MODE_COUNT = DRAFT + 1 };

typedef struct {
    QueueEntry entries[QUEUE_MAX_ENTRIES]; /* FIFO: lượt cũ nhất ở đầu mảng. */
    size_t count;
    uint64_t revision; /* Client dựa vào revision để bỏ QUEUE_STATE đã cũ. */
    bool retryPending;
    uint64_t retryAtMs;
} ModeQueue;

struct Queue {
    ModeQueue modes[QUEUE_MODE_COUNT];
};

/**
 * @brief Kiểm tra một lượt chờ có chứa người chơi hay không.
 * @param[in] entry Lượt chờ gồm 1 hoặc 2 người.
 * @param[in] user  Tài khoản cần tìm.
 * @return true nếu user thuộc lượt này.
 */
bool queueEntryHas(const QueueEntry *entry, UserId user);

#endif
