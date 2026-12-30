#ifndef UNO_STORE_INTERNAL_H
#define UNO_STORE_INTERNAL_H

#include "store.h"

/**
 * @brief Biên dịch một câu SQL.
 *
 * Khi lỗi, hàm trả NULL. Các hàm sqlite3_bind_* và sqlite3_step nhận NULL sẽ trả
 * SQLITE_MISUSE, nên nơi gọi chỉ cần xử lý lỗi một lần ở bước step.
 *
 * @param[in] store Kho dữ liệu đang mở.
 * @param[in] sql   Câu SQL có tham số dạng "?".
 * @return Statement nơi gọi phải finalize, hoặc NULL nếu lỗi.
 */
sqlite3_stmt *storePrepare(Store *store, const char *sql);

/**
 * @brief Chạy statement một bước rồi giải phóng nó.
 * @param[in] stmt Statement từ storePrepare, có thể là NULL.
 * @return Mã kết quả của sqlite3_step, ví dụ SQLITE_DONE hoặc SQLITE_CONSTRAINT.
 */
int storeStepAndFinalize(sqlite3_stmt *stmt);

/**
 * @brief Sao chép cột văn bản vào bộ đệm, cắt bớt nếu quá dài.
 * @param[out] dest   Bộ đệm đích, luôn kết thúc bằng NUL.
 * @param[in]  size   Kích thước bộ đệm.
 * @param[in]  stmt   Statement đang ở một dòng kết quả.
 * @param[in]  column Chỉ số cột. Giá trị NULL trong SQL được ghi thành chuỗi rỗng.
 */
void storeCopyColumn(char *dest, size_t size, sqlite3_stmt *stmt, int column);

/**
 * @brief Mở giao dịch ghi (BEGIN IMMEDIATE) để giữ khóa ghi ngay từ đầu.
 * @return OK, hoặc STORAGE_ERROR nếu SQLite đang bận hay lỗi.
 */
Status storeBegin(Store *store);

/**
 * @brief Hủy giao dịch và trả lại mã lỗi đã cho.
 *
 * Gọi được cả khi SQLite đã tự hủy giao dịch sau lỗi.
 *
 * @param[in] store  Kho dữ liệu.
 * @param[in] status Mã lỗi muốn trả cho nơi gọi.
 * @return Đúng giá trị status.
 */
Status storeRollback(Store *store, Status status);

/**
 * @brief Ghi giao dịch. Nếu COMMIT lỗi thì rollback.
 * @return OK, hoặc STORAGE_ERROR.
 */
Status storeCommit(Store *store);

/**
 * @brief Lưu các thành tựu vừa mở, bỏ qua thành tựu đã có. Gọi trong một giao dịch đang mở.
 * @param[in] store   Kho dữ liệu.
 * @param[in] userId  Người mở thành tựu.
 * @param[in] badges  Các bit BadgeBit.
 * @param[in] matchId Trận mở thành tựu, chuỗi rỗng nếu không phải do trận đấu.
 * @return OK, hoặc STORAGE_ERROR.
 */
Status storeBadgesUnlock(Store *store, UserId userId, uint32_t badges, const char *matchId);

#endif
