#ifndef UNO_APP_INTERNAL_H
#define UNO_APP_INTERNAL_H

#include "server/app.h"

/* Gắn generation để loại frame thuộc socket cũ đã nhường ô kết nối. */
typedef struct {
    App *app;
    uint32_t slotIndex;
    uint32_t generation;
} AppFrameContext;

/**
 * @brief Cài handler SIGINT/SIGTERM để vòng poll dừng an toàn, và bỏ qua SIGPIPE.
 */
void appInstallSignals(void);

/**
 * @brief Mở kho dữ liệu và tạo bộ điều phối trận trước khi chạy vòng poll.
 * @param[in,out] app Máy chủ đã qua appInit.
 * @return true nếu sẵn sàng chạy. Lỗi đã được in ra stderr.
 */
bool appPrepareRuntime(App *app);

/**
 * @brief Xử lý một frame đầy đủ từ connRead. Định nghĩa ở dispatch.c.
 * @param[in] envelope Frame đã giải mã, chỉ hợp lệ trong lúc hàm chạy.
 * @param[in] context  AppFrameContext của socket đang đọc.
 * @return OK để đọc tiếp. Mã khác OK khiến vòng lặp đóng kết nối.
 */
Status appOnFrame(const Envelope *envelope, void *context);

/**
 * @brief Gửi phản hồi OK và trả lỗi gửi cho nơi gọi.
 *
 * HELLO và PING cần biết lỗi gửi để vòng đọc đóng socket hỏng ngay.
 *
 * @param[in] app     Máy chủ.
 * @param[in] conn    Kết nối nhận phản hồi.
 * @param[in] id      id của yêu cầu.
 * @param[in] payload Nội dung OK, nơi gọi vẫn sở hữu. NULL tạo payload {}.
 * @return OK, NOT_FOUND nếu socket đã đóng, hoặc lỗi của connQueue/connFlush.
 */
Status appSendOk(App *app, ConnId conn, int32_t id, json_object *payload);

#endif
