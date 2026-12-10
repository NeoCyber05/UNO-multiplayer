#ifndef UNO_NET_SESSION_H
#define UNO_NET_SESSION_H

#include "shared/contracts.h"
#include "shared/protocol.h"
#include <json-c/json.h>
#include <stdbool.h>
#include <stdint.h>

/* Phiên desktop tự giữ token và đổi ID giữa JS và TCP. */

enum {
    NS_MAX_PENDING = 256 /* Yêu cầu đang chờ phản hồi. */
};

typedef enum { NS_DISCONNECTED, NS_CONNECTING, NS_RESUMING, NS_CONNECTED } NsState;
typedef enum { NS_FORWARD, NS_DROP } NsVerdict;
typedef struct NetSession NetSession;

/**
 * @brief Tạo phiên ở NS_DISCONNECTED.
 *
 * Trả NULL khi hết bộ nhớ.
 */
NetSession *nsCreate(void);

/**
 * @brief Xóa token trước khi giải phóng phiên.
 *
 * Bỏ qua NULL.
 */
void nsDestroy(NetSession *session);

/**
 * @brief Bỏ yêu cầu cũ và cấp lại ID TCP từ 1 khi có kết nối mới.
 *
 * Nếu còn token, chuyển sang NS_RESUMING để gửi RESUME qua nsInternal.
 */
void nsOnConnected(NetSession *session);

/**
 * @brief Bỏ yêu cầu đang chờ nhưng giữ token để nối lại phiên.
 */
void nsOnDisconnected(NetSession *session);

/**
 * @brief Trả NS_DISCONNECTED nếu session là NULL.
 */
NsState nsState(const NetSession *session);

/**
 * @brief Ghi ID TCP để ghép lại ID của JS khi nhận phản hồi.
 *
 * BAD_REQUEST với ID <= 0, đối số NULL hoặc RESUME. BUSY khi chưa kết nối hoặc hết chỗ/ID.
 */
Status nsOutgoing(NetSession *session, int32_t jsId, const char *type, int32_t *wireId);

/**
 * @brief Cấp ID dương cho PING hoặc RESUME gửi từ mã C.
 *
 * Phản hồi không chuyển cho JS. Trả 0 khi mất kết nối, đối số NULL hoặc hết chỗ/ID.
 */
int32_t nsInternal(NetSession *session, const char *type);

/**
 * @brief NS_FORWARD cho push (ID 0) hoặc phản hồi JS đã ghép lại ID gốc.
 *
 * LOGIN thành công lưu token, LOGOUT thành công xóa token. Phản hồi nội bộ hoặc ID lạ bị bỏ. Phản
 * hồi RESUME chuyển sang NS_CONNECTED, đồng thời xóa token nếu bị từ chối. Nếu outConnState có
 * JSON mới ({status, me} hoặc {status, sessionExpired}), nơi gọi phát nó rồi giải phóng bằng
 * json_object_put. Envelope đầu vào chỉ được mượn.
 */
NsVerdict nsIncoming(NetSession *session, const Envelope *envelope, int32_t *jsId,
                      json_object **outConnState);

/**
 * @brief Phiên NULL hoặc chưa có token trả false.
 */
bool nsHasToken(const NetSession *session);

/**
 * @brief Mượn token cho RESUME.
 *
 * Giá trị có thể bị xóa/ghi đè sau LOGIN, LOGOUT hoặc RESUME thất bại. Trả NULL nếu chưa có token.
 * Bộ nhớ mất hiệu lực khi gọi nsDestroy.
 */
const char *nsToken(const NetSession *session);

#endif
