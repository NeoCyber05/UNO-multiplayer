#ifndef UNO_TCP_CLIENT_H
#define UNO_TCP_CLIENT_H

/*
 * Các thao tác socket TCP phía desktop. Phần này không biết gì về GTK, connection.c lo việc theo
 * dõi fd. Thứ tự gọi:
 *   clientConnectStart -> clientConnectFinish -> clientSend/clientRead -> clientClose.
 */

#include "shared/contracts.h"
#include "shared/net.h"
#include <netinet/in.h>

/* Gọi sau mỗi lần gửi để GUI cập nhật việc theo dõi ghi theo outLen/outPos. */
typedef void (*ClientPendingCallback)(void *context);

/* Client giữ một kết nối của desktop tới server. conn.fd = -1 nghĩa là đã đóng. */
typedef struct Client {
    Conn conn;
    ClientPendingCallback onPendingCb;
    void *pendingCtx;
} Client;

/* Địa chỉ IPv4 của server, dùng lại khi nối lại kết nối. */
typedef struct sockaddr_in ClientAddress;

/**
 * @brief Đổi địa chỉ IPv4 dạng chuỗi và port sang ClientAddress.
 *
 * Trả BAD_REQUEST nếu host không phải IPv4 hoặc port bằng 0.
 */
Status clientParseAddress(const char *host, uint16_t port, ClientAddress *out);

/**
 * @brief Bắt đầu kết nối không chặn.
 *
 * Khi OK, nơi gọi giữ fd đến khi Finish hoặc Abort. outInProgress là true thì chờ fd báo ghi được
 * hoặc báo lỗi rồi gọi Finish. BAD_REQUEST nếu đầu vào sai/kết nối lỗi ngay. BUSY nếu không tạo
 * được socket.
 */
Status clientConnectStart(const ClientAddress *address, int *outFd, bool *outInProgress);

/**
 * @brief Kiểm tra SO_ERROR và nhận quyền sở hữu fd.
 *
 * Thành công thì Client giữ fd, lỗi thì đóng fd. Trả BAD_REQUEST nếu kết nối thất bại/đầu vào sai,
 * BUSY nếu thiếu bộ nhớ.
 */
Status clientConnectFinish(int connectionSocket, Client **out);

/**
 * @brief Hủy lần kết nối đang chờ và đóng fd.
 *
 * Bỏ qua fd âm.
 */
void clientConnectAbort(int connectionSocket);

/**
 * @brief Xếp frame rồi gửi ngay phần có thể.
 *
 * Phần còn lại nằm trong đệm đến khi clientFlush. Trả lỗi mã hóa, lỗi đệm hoặc BAD_REQUEST khi
 * socket hỏng hay chưa kết nối.
 */
Status clientSend(Client *client, const Envelope *envelope);

/**
 * @brief Đọc không chặn và xử lý frame bằng callback.
 *
 * Xem connRead để biết các mã lỗi.
 */
Status clientRead(Client *client, FrameCallback callback, void *context);

/**
 * @brief Gửi phần đang chờ đến khi hết hoặc socket tạm đầy.
 */
Status clientFlush(Client *client);

/**
 * @brief Đặt callback để báo còn dữ liệu chờ gửi.
 */
void clientSetPendingCallback(Client *client, ClientPendingCallback callback, void *context);

/**
 * @brief Lấy fd để theo dõi bằng poll/GIO.
 *
 * Trả -1 khi chưa kết nối.
 */
int clientFd(const Client *client);

/**
 * @brief Đóng socket và giải phóng client.
 *
 * Bỏ qua NULL.
 */
void clientClose(Client *client);

#endif
