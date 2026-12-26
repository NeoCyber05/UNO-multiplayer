#ifndef UNO_DESKTOP_CONNECTION_H
#define UNO_DESKTOP_CONNECTION_H

#include "shared/contracts.h"
#include <webkit2/webkit2.h>

/**
 * @brief Kiểm tra và lưu địa chỉ máy chủ trước khi GTK chạy.
 *
 * @param[in] host Địa chỉ IPv4. Chuỗi phải tồn tại đến khi thoát.
 * @param[in] port Cổng TCP của máy chủ.
 * @return OK, BAD_REQUEST nếu đầu vào sai.
 */
Status connectionPrepare(const char *host, uint16_t port);

/**
 * @brief Tạo phiên, gắn bridge với WebView rồi bắt đầu kết nối không chặn.
 * @param[in] webView WebView do cửa sổ sở hữu.
 * @return OK, BUSY nếu thiếu bộ nhớ, hoặc lỗi khởi tạo bridge.
 */
Status connectionStart(WebKitWebView *webView);

/**
 * @brief Gửi lại trạng thái kết nối gần nhất cho trang vừa tải xong.
 *
 * Trang chưa tải xong thì không nhận được sự kiện, nên trạng thái được lưu để phát lại.
 */
void connectionReplayStatus(void);

/**
 * @brief Ngừng lên lịch kết nối lại và thôi mượn WebView trước khi thoát GTK.
 */
void connectionBeginShutdown(void);

/**
 * @brief Hủy callback, đóng socket và giải phóng phiên sau khi thoát vòng lặp GTK.
 */
void connectionShutdown(void);

#endif
