#ifndef UNO_NET_SESSION_H
#define UNO_NET_SESSION_H

#include "shared/contracts.h"
#include "shared/protocol.h"
#include <json-c/json.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * Trạng thái phiên phía native của desktop, không phụ thuộc GTK để test được.
 * Nó giữ token phiên (không bao giờ đưa cho JS), đổi id request của JS sang wire
 * id riêng của từng kết nối, và tính thời gian chờ (backoff) trước khi kết nối lại.
 */

enum {
    NS_MAX_PENDING = 256 /* số request đang chờ phản hồi */
};

typedef enum { NS_DISCONNECTED, NS_CONNECTING, NS_RESUMING, NS_CONNECTED } NsState;
typedef enum { NS_FORWARD, NS_DROP } NsVerdict;
typedef struct NetSession NetSession;

/**
 * @brief Cấp một phiên ở trạng thái NS_DISCONNECTED, chưa có token.
 * @return Phiên mới (giải phóng bằng nsDestroy), hoặc NULL khi hết bộ nhớ.
 */
NetSession *nsCreate(void);

/**
 * @brief Xóa trắng token rồi giải phóng phiên.
 * @param[in] session Phiên cần giải phóng; NULL bị bỏ qua.
 */
void nsDestroy(NetSession *session);

/**
 * @brief Ghi nhận một kết nối TCP mới đã thông.
 *
 * Wire id bắt đầu lại từ 1 vì server đòi id tăng dần trong mỗi kết nối; các
 * request đang chờ của kết nối cũ bị quên. Trạng thái thành NS_RESUMING khi đang
 * giữ token (chương trình chính phải gửi RESUME qua nsInternal), ngược lại là
 * NS_CONNECTED. Backoff chỉ được đặt lại khi tới NS_CONNECTED; trong lúc RESUME
 * nó được giữ tới khi có trả lời (xem nsIncoming).
 * @param[in,out] session Phiên; NULL bị bỏ qua.
 */
void nsOnConnected(NetSession *session);

/**
 * @brief Ghi nhận kết nối TCP đã mất.
 *
 * Các request đang chờ bị quên (phản hồi của chúng không bao giờ tới); token được
 * giữ để kết nối sau RESUME được.
 * @param[in,out] session Phiên; NULL bị bỏ qua.
 */
void nsOnDisconnected(NetSession *session);

/**
 * @brief Trạng thái kết nối hiện tại.
 * @param[in] session Phiên.
 * @return Trạng thái; NS_DISCONNECTED khi @p session là NULL.
 */
NsState nsState(const NetSession *session);

/**
 * @brief Cấp wire id cho một request đến từ JS.
 * @param[in,out] session Phiên.
 * @param[in] jsId Id phía JS chọn (> 0); nsIncoming trả lại id này kèm phản hồi.
 * @param[in] type Loại request; phản hồi LOGIN/LOGOUT sẽ cập nhật token.
 * @param[out] wireId Id ghi vào envelope gửi đi.
 * @return OK khi đã ghi nhận request;
 *         BAD_REQUEST khi một đối số là NULL, @p jsId <= 0 (0 dành cho push)
 *         hoặc @p type là "RESUME" (chỉ native được RESUME vì JS không thấy token);
 *         BUSY khi trạng thái không phải NS_CONNECTED, cả NS_MAX_PENDING chỗ đều
 *         đang dùng, hoặc kết nối đã hết wire id.
 */
Status nsOutgoing(NetSession *session, int32_t jsId, const char *type, int32_t *wireId);

/**
 * @brief Cấp wire id cho request do chính native gửi.
 *
 * Phản hồi của id này được native tự đọc, không bao giờ chuyển cho JS.
 * @param[in,out] session Phiên.
 * @param[in] type "PING" hoặc "RESUME"; phản hồi RESUME kết thúc việc resume.
 * @return Wire id (> 0), hoặc 0 khi không được gửi gì: đối số NULL, đang
 *         NS_DISCONNECTED/NS_CONNECTING, bảng đầy, hoặc hết id.
 */
int32_t nsInternal(NetSession *session, const char *type);

/**
 * @brief Phân loại một envelope nhận từ server.
 *
 * Push (id 0) được chuyển tiếp với jsId 0. Phản hồi cho request của JS được
 * chuyển tiếp với id gốc của JS; LOGIN OK lưu payload.token còn LOGOUT OK xóa
 * token. Phản hồi cho request native hoặc id lạ bị bỏ. RESUME OK chuyển sang
 * NS_CONNECTED; RESUME lỗi cũng chuyển sang NS_CONNECTED nhưng xóa token vì
 * server không còn nhớ nó. Cả hai trường hợp đều đặt lại backoff.
 * @param[in,out] session Phiên.
 * @param[in] envelope Envelope vừa nhận; hàm không giữ lại.
 * @param[out] jsId Id JS dùng khi phát cho JS (0 với push và frame bị bỏ).
 * @param[out] outConnState Nhận một json_object mới do bên gọi sở hữu (giải phóng
 *             bằng json_object_put) khi chương trình chính phải phát sự kiện
 *             trạng thái kết nối: {status:"connected", me} sau RESUME OK,
 *             {status:"connected", sessionExpired:true} sau RESUME lỗi. Đặt NULL
 *             khi không có gì để phát. Được phép NULL.
 * @return NS_FORWARD khi phải phát @p envelope cho JS với @p jsId; NS_DROP khi không.
 */
NsVerdict nsIncoming(NetSession *session, const Envelope *envelope, int32_t *jsId,
                      json_object **outConnState);

/**
 * @brief Phiên có đang giữ token hay không.
 * @param[in] session Phiên.
 * @return true khi đang giữ token từ LOGIN; false khi không có hoặc @p session NULL.
 */
bool nsHasToken(const NetSession *session);

/**
 * @brief Token đang giữ, chỉ để dựng request RESUME phía native.
 * @param[in] session Phiên.
 * @return Chuỗi token do phiên sở hữu; vùng nhớ bị xóa trắng (không giải phóng)
 *         ở lần LOGIN/LOGOUT/RESUME lỗi tiếp theo và được giải phóng bởi
 *         nsDestroy. NULL khi không giữ token.
 */
const char *nsToken(const NetSession *session);

/**
 * @brief Thời gian chờ trước lần kết nối lại tiếp theo.
 *
 * Mỗi lần gọi gấp đôi để không dồn dập vào server đang chết, có trần để người
 * dùng không phải chờ lâu khi server sống lại. Đặt lại khi phiên tới NS_CONNECTED
 * (kết nối không có token, hoặc có trả lời RESUME).
 * @param[in,out] session Phiên.
 * @return 1000, 2000, 4000, 8000, 8000, ... mili giây; 0 khi @p session là NULL.
 */
uint32_t nsNextBackoffMs(NetSession *session);

#endif
