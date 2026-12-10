#ifndef UNO_QUEUE_H
#define UNO_QUEUE_H

#include "shared/contracts.h"
#include "shared/protocol.h"

enum {
    QUEUE_MATCH_SEATS = 4,
    QUEUE_ENTRY_MAX_USERS = 2,
    QUEUE_MAX_ENTRIES = 64, /* Tối đa một lượt cho mỗi kết nối còn hoạt động. */
    QUEUE_RETRY_MS = 500   /* Chờ trước khi thử lại nếu chưa mở được trận. */
};

typedef struct {
    UserId users[QUEUE_ENTRY_MAX_USERS];
    size_t count; /* 1 người chơi đơn, 2 người cùng party. */
} QueueEntry;

/**
 * @brief Tạo hàng chờ rỗng cho mọi mode.
 * @param[out] outQueue Hàng chờ mới, giải phóng bằng queueDestroy.
 * @return OK, BAD_REQUEST nếu outQueue là NULL, STORAGE_ERROR nếu thiếu bộ nhớ.
 */
Status queueInit(Queue **outQueue);

/**
 * @brief Giải phóng hàng chờ.
 * @param[in] queue Hàng chờ, có thể là NULL.
 */
void queueDestroy(Queue *queue);

/**
 * @brief Thêm một lượt vào cuối FIFO của mode.
 * @param[in,out] queue Hàng chờ.
 * @param[in]     mode  Mode muốn chơi.
 * @param[in]     entry Lượt gồm 1 người, hoặc 2 người cùng party (chỉ cho mode đội).
 * @return OK, BAD_REQUEST nếu lượt sai, INVALID_ACTION nếu party chọn mode đơn,
 *         BUSY nếu có người đã đang chờ, SERVER_FULL nếu hàng đầy.
 */
Status queueAdd(Queue *queue, Mode mode, const QueueEntry *entry);

/**
 * @brief Kiểm tra người chơi có đang chờ ở mode nào không.
 * @return true nếu user nằm trong một lượt chờ.
 */
bool queueContains(const Queue *queue, UserId user);

/**
 * @brief Xóa cả lượt chứa người chơi.
 * @param[in,out] queue   Hàng chờ.
 * @param[in]     user    Tài khoản cần rút.
 * @param[out]    outMode Mode của lượt bị xóa, có thể là NULL.
 * @param[out]    removed Bản sao lượt bị xóa, có thể là NULL.
 * @return true nếu tìm thấy và đã xóa.
 */
bool queueRemove(Queue *queue, UserId user, Mode *outMode, QueueEntry *removed);

/**
 * @brief Chọn tập lượt đến sớm nhất có đúng bốn người.
 *
 * Party luôn được xếp chung một đội. Hàm chỉ đọc, gọi queueTake để xóa sau khi mở trận.
 *
 * @param[in]  queue         Hàng chờ.
 * @param[in]  mode          Mode cần ghép.
 * @param[out] outSeats      Tài khoản cho bốn ghế.
 * @param[out] outIndexes    Chỉ số các lượt đã chọn.
 * @param[out] outEntryCount Số lượt đã chọn.
 * @return true nếu ghép đủ bốn người. Đầu ra chỉ hợp lệ khi trả true.
 */
bool queuePick(const Queue *queue, Mode mode, UserId outSeats[QUEUE_MATCH_SEATS],
               size_t outIndexes[QUEUE_MATCH_SEATS], size_t *outEntryCount);

/**
 * @brief Xóa các lượt đã chọn bởi queuePick.
 * @param[in,out] queue   Hàng chờ.
 * @param[in]     mode    Mode của các lượt.
 * @param[in]     indexes Chỉ số trả về từ queuePick. Chỉ số ngoài mảng bị bỏ qua.
 * @param[in]     count   Số phần tử của indexes.
 */
void queueTake(Queue *queue, Mode mode, const size_t indexes[], size_t count);

/**
 * @brief Xử lý QUEUE_JOIN và QUEUE_LEAVE.
 *
 * QUEUE_JOIN trả trạng thái xếp hàng trước, rồi mới thử ghép trận.
 *
 * @param[in] app      Máy chủ đang chạy.
 * @param[in] conn     Kết nối gửi lệnh.
 * @param[in] user     Tài khoản đã xác thực bởi appOnFrame.
 * @param[in] envelope Lệnh cần xử lý.
 * @return OK. Lỗi của lệnh được gửi cho client qua ERROR.
 */
Status queueHandle(App *app, ConnId conn, UserId user, const Envelope *envelope);

/**
 * @brief Rút cả lượt chứa người chơi và báo cho mọi người cùng lượt.
 * @param[in] app  Máy chủ đang chạy.
 * @param[in] user Tài khoản rời hàng hoặc mất kết nối.
 */
void queueUserGone(App *app, UserId user);

/**
 * @brief Gửi lại QUEUE_STATE cho socket mới của người đang chờ.
 * @param[in] app  Máy chủ đang chạy.
 * @param[in] user Tài khoản vừa LOGIN hoặc RESUME.
 */
void queueSyncUser(App *app, UserId user);

/**
 * @brief Dọn lượt đã ngắt phiên và thử ghép lại các mode đến hạn.
 * @param[in] app   Máy chủ đang chạy.
 * @param[in] nowMs Thời điểm theo đồng hồ đơn điệu.
 */
void queueTick(App *app, uint64_t nowMs);

#endif
