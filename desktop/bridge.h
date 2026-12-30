#ifndef UNO_BRIDGE_H
#define UNO_BRIDGE_H

/*
 * Cầu nối giữa giao diện JavaScript (trong WebView) và phần C.
 *
 *   JS -> C: window.webkit.messageHandlers.uno.postMessage(chuỗi JSON)
 *   C -> JS: sự kiện "uno:message" trên window
 *
 * Hai chiều đều dùng JSON dạng {id, type, payload}. Phản hồi mang id của yêu cầu, còn sự kiện do
 * server chủ động gửi có id = 0.
 */

#include "desktop/tcp_client.h"
#include "shared/contracts.h"
#include "shared/protocol.h"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <stddef.h>

/* Các callback giúp bridge báo tin cho main.c và connection.c mà không phụ thuộc vào chúng. */
typedef void (*BridgeDoneCallback)(void *context);
typedef void (*BridgeDisconnectCallback)(void *context);
typedef void (*BridgeReadyCallback)(void *context);

/** @brief Đặt thư mục chứa giao diện đã build. Bỏ qua NULL hoặc chuỗi rỗng. */
void bridgeSetAssetsDir(const char *assetsDir);
/** @brief Lấy thư mục giao diện. Chuỗi trả về thuộc bridge, không được free. */
const char *bridgeGetAssetsDir(void);
/** @brief Đặt hàm được gọi khi trang kiểm thử gửi SPIKE_DONE. */
void bridgeSetDoneCallback(BridgeDoneCallback callback, void *context);
/** @brief Đặt hàm được gọi khi gửi yêu cầu thất bại vì kết nối đã hỏng. */
void bridgeSetDisconnectCallback(BridgeDisconnectCallback callback, void *context);

/** @brief Đặt hàm được gọi khi giao diện gửi UI_READY, tức là đã lắng nghe sự kiện. */
void bridgeSetReadyCallback(BridgeReadyCallback callback, void *context);

/**
 * @brief Gắn bridge vào WebView: đăng ký uno:// và kênh nhận tin từ JS.
 *
 * @param[in] webView WebView cần gắn.
 * @param[in] clientSlot Địa chỉ của biến giữ client hiện tại, không phải bản thân client. Client
 *            thay đổi sau mỗi lần nối lại, nên bridge đọc lại biến này khi có tin mới. Biến phải
 *            tồn tại lâu hơn WebView.
 * @return OK, BAD_REQUEST nếu đầu vào là NULL.
 */
Status bridgeInit(WebKitWebView *webView, Client **clientSlot);
/**
 * @brief Kiểm tra một tin JSON từ JS rồi xử lý tại chỗ hoặc gửi lên server.
 *
 * Nếu gửi lỗi và kết nối đã hỏng, callback mất kết nối được gọi và client có thể đã bị giải phóng
 * khi hàm trả về.
 *
 * @param[in] client Kết nối hiện tại, NULL nếu chưa kết nối.
 * @param[out] outJsId Id của yêu cầu để báo lỗi về đúng chỗ, bằng 0 nếu tin không hợp lệ.
 * @return OK, BAD_REQUEST nếu tin sai, BUSY nếu chưa kết nối/thiếu bộ nhớ, hoặc lỗi của clientSend.
 */
Status bridgeHandleUiMessage(Client *client, const char *jsonText, size_t length, int32_t *outJsId);
/** @brief Gửi một tin tới JS. Bỏ qua khi webView hoặc envelope là NULL. */
void bridgeSendToUi(WebKitWebView *webView, const Envelope *envelope);
/**
 * @brief Tạo đoạn JavaScript phát sự kiện "uno:message".
 * @return Chuỗi mới, nơi gọi phải g_free. NULL nếu lỗi.
 */
char *bridgeFormatEmitScript(const Envelope *envelope);
/**
 * @brief Đổi địa chỉ uno://app/... sang đường dẫn file trong assetsDir.
 * @return OK, BAD_REQUEST nếu đầu vào sai hoặc outPath không đủ chỗ.
 */
Status bridgeResolvePath(const char *assetsDir, const char *uri, char *outPath, size_t maxLength);
/** @brief Đoán kiểu nội dung theo đuôi file để WebView biết cách xử lý. */
const char *bridgeMimeType(const char *path);
/** @brief Đăng ký uno:// với WebKit. Gọi nhiều lần vẫn chỉ đăng ký một lần. */
void bridgeRegisterUriScheme(WebKitWebContext *context, const char *assetsDir);

#endif
