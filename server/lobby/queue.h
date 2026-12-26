#ifndef UNO_QUEUE_H
#define UNO_QUEUE_H

#include "shared/contracts.h"
#include "shared/protocol.h"

#include <limits.h>

enum {
    QUEUE_MATCH_SEATS = 4,
    QUEUE_ENTRY_MAX_USERS = 2,
    QUEUE_MAX_ENTRIES = 64, /* Tối đa một lượt cho mỗi kết nối còn hoạt động. */
    QUEUE_RETRY_MS = 500,  /* Chờ trước khi thử lại nếu chưa mở được trận. */
    QUEUE_RANGE_START = 100,    /* Chênh lệch ELO chấp nhận khi vừa vào hàng. */
    QUEUE_RANGE_STEP = 50,      /* Mức nới thêm sau mỗi QUEUE_RANGE_STEP_MS. */
    QUEUE_RANGE_STEP_MS = 5000,
    QUEUE_ANYONE_MS = 30000,    /* Chờ đến đây thì ghép với mọi mức ELO. */
    QUEUE_RANGE_ANY = INT_MAX
};

typedef struct {
    UserId users[QUEUE_ENTRY_MAX_USERS];
    size_t count; /* 1 người chơi đơn, 2 người cùng party. */
    int elo;      /* ELO của người chơi, hoặc trung bình của party. */
    int range;    /* Chênh lệch ELO đang chấp nhận, do hàng chờ tự đặt. */
    uint64_t joinedMs;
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
 * @brief Tính chênh lệch ELO chấp nhận được sau một thời gian chờ.
 * @param[in] waitedMs Thời gian đã chờ.
 * @return Chênh lệch tối đa, hoặc QUEUE_RANGE_ANY khi đã chờ đủ lâu.
 */
int queueRange(uint64_t waitedMs);

/**
 * @brief Nới khoảng ELO của các lượt đã chờ thêm đủ lâu.
 * @param[in,out] queue      Hàng chờ.
 * @param[in]     mode       Mode cần cập nhật.
 * @param[in]     nowMs      Thời điểm theo đồng hồ đơn điệu.
 * @param[out]    outChanged Đánh dấu các lượt vừa được nới.
 * @return true nếu có ít nhất một lượt được nới.
 */
bool queueWiden(Queue *queue, Mode mode, uint64_t nowMs, bool outChanged[QUEUE_MAX_ENTRIES]);

/**
 * @brief Chọn đúng bốn người có ELO gần nhau, ưu tiên lượt chờ lâu nhất.
 *
 * Lượt chờ lâu nhất làm gốc, sau đó lấy các lượt cùng cỡ gần ELO của gốc nhất trong khoảng cho
 * phép: gốc là người đơn thì thêm ba người đơn, gốc là party thì thêm một party. Nếu chưa đủ
 * người thì xét gốc kế tiếp. Bốn người chơi đơn được chia sao cho hai đội cân bằng nhất.
 * Hàm chỉ đọc, gọi queueTake để xóa sau khi mở trận.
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
 * @brief Dọn lượt đã ngắt phiên, nới khoảng ELO và thử ghép lại các mode đến hạn.
 * @param[in] app   Máy chủ đang chạy.
 * @param[in] nowMs Thời điểm theo đồng hồ đơn điệu.
 */
void queueTick(App *app, uint64_t nowMs);

#endif
