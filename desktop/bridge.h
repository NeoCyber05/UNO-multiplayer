#ifndef UNO_BRIDGE_H
#define UNO_BRIDGE_H

/*
 * Cầu nối giữa JS trong WebView và phần native: nhận thông điệp JS, kiểm tra rồi
 * gửi lên server; nhận frame từ server rồi phát cho JS dưới dạng sự kiện
 * "uno:message". Đồng thời phục vụ file giao diện qua scheme uno://app/.
 */

#include "desktop/net_session.h"
#include "desktop/tcp_client.h"
#include "shared/contracts.h"
#include "shared/protocol.h"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <stddef.h>

typedef void (*BridgeDoneCallback)(void *context);
typedef void (*BridgeDisconnectCallback)(void *context);

/** @brief Thư mục được phục vụ dưới uno://app/ (hàm chép chuỗi); NULL hoặc rỗng bị bỏ qua. */
void bridgeSetAssetsDir(const char *assetsDir);

/** @brief Thư mục giao diện hiện tại; mặc định "./client/dist" cho tới khi được đặt. */
const char *bridgeGetAssetsDir(void);

/**
 * @brief Đặt hàm xử lý thông điệp SPIKE_DONE (dùng cho desktop-smoke).
 * @param[in] callback Hàm được gọi, hoặc NULL để thoát vòng lặp GTK.
 * @param[in] context Chuyển nguyên cho @p callback.
 */
void bridgeSetDoneCallback(BridgeDoneCallback callback, void *context);

/**
 * @brief Đặt hàm được báo khi việc gửi một request của JS làm hỏng kết nối.
 *
 * bridgeDispatch gọi hàm này khi clientSend lỗi và client không dùng được nữa
 * (đầu kia đã đóng, lỗi ghi, tràn bộ đệm gửi), để chương trình chính bỏ kết nối
 * và kết nối lại ngay. Hàm này được phép đóng và giải phóng client. Frame chỉ
 * mã hóa lỗi (kết nối vẫn tốt) không kích hoạt hàm này.
 * @param[in] callback Hàm được gọi, hoặc NULL để tắt.
 * @param[in] context Chuyển nguyên cho @p callback.
 */
void bridgeSetDisconnectCallback(BridgeDisconnectCallback callback, void *context);

/**
 * @brief Đăng ký scheme uno:// và bộ nhận thông điệp script tên "uno".
 *
 * Request của JS được đổi id qua @p session và gửi trên client mà @p clientSlot
 * đang trỏ tới lúc thông điệp đến, nhờ đó chương trình chính đổi client khi kết
 * nối lại mà không phải đăng ký lại. Request không gửi được vì phiên chưa kết nối
 * được trả lời ngay bằng
 * {v:1,id:<js id>,type:"ERROR",payload:{code:"DISCONNECTED",message}};
 * request không bao giờ được xếp hàng, nên sau khi kết nối lại không có gì bị gửi
 * lại. Mọi lý do từ chối khác của request có id dương cũng được trả lời như vậy,
 * với code là tên Status (ví dụ "BAD_REQUEST") và một message cố định.
 * @param[in] webView View có JS nói chuyện với native; phải sống lâu hơn bridge.
 * @param[in] session Phiên dùng để đổi id; phải sống lâu hơn @p webView.
 * @param[in] clientSlot Địa chỉ biến client hiện tại của chương trình chính
 *            (biến đó có thể là NULL khi đang mất kết nối).
 * @return OK khi đã đăng ký; BAD_REQUEST khi một đối số là NULL.
 */
Status bridgeInit(WebKitWebView *webView, NetSession *session, Client **clientSlot);

/**
 * @brief Kiểm tra một thông điệp JS rồi gửi nó lên server.
 *
 * Id của JS được thay bằng wire id riêng của kết nối (nsOutgoing); phản hồi được
 * đổi ngược lại bởi nsIncoming. SPIKE_DONE (desktop-smoke) được xử lý tại chỗ,
 * không gửi đi. RESUME từ JS bị từ chối vì JS không bao giờ thấy token.
 * @param[in,out] session Phiên cấp wire id.
 * @param[in] client Kết nối dùng để gửi; NULL thì bỏ qua bước gửi (dùng trong test).
 * @param[in] jsonText Nội dung thông điệp từ JS, không nhất thiết kết thúc bằng NUL.
 * @param[in] length Độ dài @p jsonText tính bằng byte.
 * @param[out] outJsId Nhận id của JS ngay khi đọc được (ngược lại 0), để bên gọi
 *             trả lời request bằng ERROR. Được phép NULL.
 * @return OK khi đã gửi (hoặc đã xử lý tại chỗ);
 *         BAD_REQUEST khi thông điệp sai dạng, type không được phép từ JS, id
 *         không dương, hoặc @p session là NULL;
 *         BUSY khi phiên chưa kết nối (hoặc đang RESUME) hay hết chỗ cho request;
 *         Status khác là lỗi gửi từ clientSend (nếu nó làm hỏng kết nối thì
 *         callback mất kết nối đã chạy và @p client có thể đã bị giải phóng).
 */
Status bridgeDispatch(NetSession *session, Client *client, const char *jsonText, size_t length,
                       int32_t *outJsId);

/** @brief Phát @p envelope cho JS dưới dạng sự kiện "uno:message"; xem bridgeFormatEmitScript. */
void bridgeEmit(WebKitWebView *webView, const Envelope *envelope);

/**
 * @brief Dựng đoạn JS phát @p envelope thành sự kiện "uno:message".
 *
 * Khóa "token" trong payload bị xóa trước: token phiên không bao giờ tới JS,
 * kể cả trong phản hồi LOGIN.
 *
 * @return Chuỗi script cấp bằng g_malloc, bên gọi giải phóng bằng g_free; NULL khi lỗi.
 */
char *bridgeFormatEmitScript(const Envelope *envelope);

/**
 * @brief Đổi một URI uno:// thành đường dẫn file nằm dưới @p assetsDir.
 *
 * Đường dẫn được giải mã %XX trước, rồi bị từ chối nếu chứa "..", dấu '\',
 * byte NUL hoặc bắt đầu bằng '/', nên trang web không bao giờ đọc được file nằm
 * ngoài thư mục giao diện. Đường dẫn rỗng trả về index.html.
 *
 * @param[out] outPath Bộ đệm @p maxLength byte nhận "<assetsDir>/<path>".
 * @return OK, hoặc BAD_REQUEST khi URI bị từ chối hay đường dẫn không vừa bộ đệm.
 */
Status bridgeResolvePath(const char *assetsDir, const char *uri, char *outPath, size_t maxLength);

/** @brief Content type theo đuôi file; application/octet-stream khi không biết. */
const char *bridgeMimeType(const char *path);

/**
 * @brief Phục vụ uno:// từ thư mục giao diện; gọi nhiều lần vẫn an toàn.
 * @param[in] context Web context, hoặc NULL để dùng context mặc định.
 * @param[in] assetsDir Không dùng; thư mục được đọc qua bridgeGetAssetsDir.
 */
void bridgeRegisterUriScheme(WebKitWebContext *context, const char *assetsDir);

#endif
