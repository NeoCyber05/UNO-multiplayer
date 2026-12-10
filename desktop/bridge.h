#ifndef UNO_BRIDGE_H
#define UNO_BRIDGE_H

#include "desktop/net_session.h"
#include "desktop/tcp_client.h"
#include "shared/contracts.h"
#include "shared/protocol.h"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <stddef.h>

typedef void (*BridgeDoneCallback)(void *context);
typedef void (*BridgeDisconnectCallback)(void *context);

/**
 * @brief Sao chép đường dẫn dùng cho uno://app/.
 *
 * Bỏ qua NULL hoặc chuỗi rỗng.
 */
void bridgeSetAssetsDir(const char *assetsDir);

/**
 * @brief Trả về đường dẫn hiện tại, mặc định là "./client/dist".
 */
const char *bridgeGetAssetsDir(void);

/**
 * @brief SPIKE_DONE gọi callback.
 *
 * Nếu callback là NULL thì thoát vòng lặp GTK.
 */
void bridgeSetDoneCallback(BridgeDoneCallback callback, void *context);

/**
 * @brief Gọi khi gửi thất bại và kết nối đã hỏng, kể cả khi đệm gửi đầy.
 *
 * Callback có thể giải phóng client. Lỗi mã hóa frame không gọi callback.
 */
void bridgeSetDisconnectCallback(BridgeDisconnectCallback callback, void *context);

/**
 * @brief Đăng ký URI và nhận yêu cầu JS qua WebView.
 *
 * Bridge mượn session và clientSlot. clientSlot trỏ đến biến do nơi gọi giữ, có thể đổi client khi
 * kết nối lại. Yêu cầu bị từ chối với ID dương nhận ERROR ngay, không xếp hàng để gửi lại.
 */
Status bridgeInit(WebKitWebView *webView, NetSession *session, Client **clientSlot);

/**
 * @brief Đổi ID của JS sang ID trên TCP.
 *
 * SPIKE_DONE xử lý tại chỗ và JS không được gửi RESUME. Khi client là NULL, chỉ kiểm tra và đăng
 * ký yêu cầu. jsonText dài đúng length byte. Ghi ID đọc được vào outJsId (nếu có) để nơi gọi trả
 * lỗi. Callback có thể giải phóng client. BAD_REQUEST nếu thông điệp không hợp lệ, BUSY khi phiên
 * bận. Lỗi gửi trả nguyên mã.
 */
Status bridgeDispatch(NetSession *session, Client *client, const char *jsonText, size_t length,
                       int32_t *outJsId);

/**
 * @brief Phát envelope cho JS dưới dạng sự kiện "uno:message".
 */
void bridgeEmit(WebKitWebView *webView, const Envelope *envelope);

/**
 * @brief Bỏ trường token trước khi tạo script, kể cả trong phản hồi LOGIN.
 *
 * Nơi gọi giải phóng script bằng g_free. Trả NULL nếu không tạo được.
 */
char *bridgeFormatEmitScript(const Envelope *envelope);

/**
 * @brief Giải mã URI dưới thư mục asset.
 *
 * Chặn NUL, dấu gạch ngược, đường dẫn tuyệt đối và "..". Đường dẫn rỗng mở index.html. Trả
 * BAD_REQUEST nếu URI bị từ chối hoặc outPath quá nhỏ.
 */
Status bridgeResolvePath(const char *assetsDir, const char *uri, char *outPath, size_t maxLength);

/**
 * @brief Trả MIME theo đuôi file, mặc định application/octet-stream.
 */
const char *bridgeMimeType(const char *path);

/**
 * @brief Đăng ký uno:// một lần.
 *
 * context là NULL thì dùng WebContext mặc định. assetsDir giữ trong chữ ký để tương thích. Đọc
 * đường dẫn từ bridgeGetAssetsDir.
 */
void bridgeRegisterUriScheme(WebKitWebContext *context, const char *assetsDir);

#endif
