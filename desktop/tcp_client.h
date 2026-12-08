#ifndef UNO_TCP_CLIENT_H
#define UNO_TCP_CLIENT_H

#include "shared/contracts.h"
#include "shared/net.h"
#include <netinet/in.h>

/* Được gọi sau mỗi lần gửi/flush để báo còn byte chờ gửi hay không, nhờ đó GUI
 * chỉ theo dõi sự kiện "ghi được" của socket khi thật sự có dữ liệu cần gửi. */
typedef void (*ClientPendingCallback)(void *context, bool hasPending);

/* Kết nối duy nhất từ desktop tới server. */
typedef struct Client {
    Conn conn;
    bool connected;
    ClientPendingCallback onPendingCb;
    void *pendingCtx;
} Client;

/**
 * @brief Đổi host + cổng thành địa chỉ IPv4 một lần, để các lần kết nối lại
 *        không phải tra DNS nữa.
 *
 * IP dạng "a.b.c.d" được đọc bằng inet_pton, không chạm DNS. Tên máy dùng
 * getaddrinfo (chỉ lấy IPv4) và có thể chặn; chỉ gọi một lần lúc khởi động,
 * không gọi trong đường kết nối lại vì DNS chậm sẽ làm treo giao diện.
 * @param[in] host IP dạng chấm thập phân hoặc tên máy.
 * @param[in] port Cổng TCP (> 0), theo thứ tự byte của máy; được lưu bằng htons.
 * @param[out] outAddress Địa chỉ server khi thành công.
 * @return OK khi phân giải được; BAD_REQUEST khi đối số NULL hoặc cổng 0;
 *         NOT_FOUND khi không có địa chỉ IPv4 cho @p host (kể cả IP dạng IPv6).
 */
Status clientResolve(const char *host, uint16_t port, struct sockaddr_in *outAddress);

/**
 * @brief Bắt đầu kết nối mà không bao giờ chặn luồng gọi.
 *
 * Socket được chuyển sang non-blocking trước connect(), nên connect() trả về
 * ngay với EINPROGRESS trong lúc bắt tay ba bước chạy nền. Bên gọi chờ socket
 * "ghi được" (slide Lec06) rồi gọi clientConnectFinish để biết kết quả.
 * @param[in] serverAddress Địa chỉ lấy từ clientResolve.
 * @param[out] outFd Socket non-blocking của lần thử; bên gọi giữ nó cho tới khi
 *             gọi clientConnectFinish hoặc clientConnectAbort.
 * @param[out] outInProgress true khi kết quả còn chờ; false khi đã kết nối xong.
 * @return OK khi đang kết nối hoặc đã xong; BAD_REQUEST khi đối số sai hoặc
 *         connect() lỗi ngay (ví dụ bị từ chối; không để lại fd nào);
 *         BUSY khi không tạo được socket.
 */
Status clientConnectStart(const struct sockaddr_in *serverAddress, int *outFd,
                          bool *outInProgress);

/**
 * @brief Hoàn tất lần kết nối do clientConnectStart bắt đầu.
 *
 * Socket "ghi được" chỉ cho biết bắt tay đã kết thúc; thành công hay thất bại
 * phải đọc bằng getsockopt(SO_ERROR).
 * @param[in] connectionSocket Socket từ clientConnectStart; hàm này nhận quyền sở
 *            hữu (socket nằm trong Client hoặc bị đóng).
 * @param[out] out Client đã kết nối khi OK, ngược lại NULL.
 * @return OK khi đã kết nối; BAD_REQUEST khi @p connectionSocket âm, @p out NULL
 *         hoặc kết nối thất bại; BUSY khi hết bộ nhớ.
 */
Status clientConnectFinish(int connectionSocket, Client **out);

/**
 * @brief Hủy lần kết nối đang chờ (hết giờ hoặc thoát) và đóng fd của nó.
 * @param[in] connectionSocket Socket từ clientConnectStart; giá trị âm bị bỏ qua.
 */
void clientConnectAbort(int connectionSocket);

/**
 * @brief Xếp một envelope vào hàng chờ và thử gửi ngay.
 *
 * Phần kernel chưa nhận vẫn nằm trong hàng chờ; gọi clientFlush khi socket ghi
 * được. Callback báo hàng chờ cho biết rơi vào trường hợp nào.
 * @return OK, lỗi mã hóa/xếp hàng, hoặc BAD_REQUEST khi chưa kết nối hay socket
 *         đã hỏng (client chuyển sang `closing`).
 */
Status clientSend(Client *client, const Envelope *envelope);

/**
 * @brief Đọc hết dữ liệu đang có và giải mã các frame đã đủ; không bao giờ chặn.
 * @return OK, hoặc lỗi sau đó nên bỏ kết nối (BAD_REQUEST khi EOF hay lỗi
 *         socket); xem connRead.
 */
Status clientRead(Client *client, FrameCallback callback, void *context);

/** @brief Gửi phần còn tồn tới khi hết hoặc socket báo sẽ chặn; xem connFlush. */
Status clientFlush(Client *client);

/** @brief Đăng ký callback báo còn byte chờ gửi hay không. */
void clientSetPendingCallback(Client *client, ClientPendingCallback callback, void *context);

/** @brief Socket của client đã kết nối, dùng cho poll/GIO watch; -1 khi chưa kết nối. */
int clientFd(const Client *client);

/** @brief Đóng socket và giải phóng client; NULL được bỏ qua. */
void clientClose(Client *client);

#endif
