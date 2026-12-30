#ifndef UNO_APP_H
#define UNO_APP_H

/*
 * App giữ toàn bộ trạng thái của server và được truyền cho mọi module.
 *
 * Phần cài đặt nằm trong server/core/:
 *   app.c       khởi động, dọn dẹp, nối các module
 *   app_loop.c  socket và vòng lặp poll
 *   dispatch.c  chuyển lệnh của client tới module xử lý
 *   reply.c     gửi tin về client
 *   util.c      thời gian, số ngẫu nhiên, JSON, nhật ký (khai báo ở util.h)
 */

#include "server/lobby/rooms.h"
#include "shared/contracts.h"
#include "shared/net.h"

enum {
    APP_MAX_CONNS = 64,
    /* Client gửi PING mỗi 5 giây. Sau 15 giây không nhận frame mới, máy chủ đóng kết nối. */
    APP_DEFAULT_HEARTBEAT_MS = 15000
};

/* Một ô kết nối. Số ô cố định, mỗi client đang kết nối chiếm một ô. */
typedef struct {
    Conn conn;
    bool active;
    /* Phân biệt các kết nối từng dùng chung một ô, kể cả khi fd bị tái sử dụng. */
    uint32_t generation;
    uint64_t lastFrameMs;  /* Thời điểm đơn điệu của frame được chấp nhận gần nhất. */
} AppConnSlot;

typedef struct Sessions Sessions;

struct App {
    int listenFd;
    uint16_t boundPort;
    /* false khi chưa khởi động xong hoặc đang tắt, để không gửi cập nhật hiện diện lúc đó. */
    bool running;
    Store *store;
    AppConnSlot slots[APP_MAX_CONNS];
    Sessions *sessions;
    Rooms *rooms;
    Queue *queue;
    Matches *matches;
    int heartbeatMs;
    /* Chỉ có giá trị khi appUserLeave chạy để callback hủy trận bỏ qua
     * thông báo trùng cho tài khoản sắp ngắt phiên. */
    UserId leavingUser;
};

/* Dữ liệu kèm theo mỗi frame. conn có generation nên frame của socket cũ đã nhường ô sẽ bị loại. */
typedef struct {
    App *app;
    ConnId conn;
} AppFrameContext;

/**
 * @brief Khởi tạo mọi module, mở cổng lắng nghe và mở kho dữ liệu.
 *
 * @param[out] app    Máy chủ cần khởi tạo. Gọi appCleanup để thu hồi, kể cả khi lỗi.
 * @param[in]  bindIp Địa chỉ IPv4 dạng số, NULL nghĩa là "0.0.0.0".
 * @param[in]  port   Cổng lắng nghe. 0 để hệ điều hành chọn cổng trống.
 * @param[in]  dbPath Đường dẫn SQLite, NULL nghĩa là "uno.db".
 * @return OK, BAD_REQUEST nếu bindIp sai, BUSY nếu socket/bind/listen lỗi hay thiếu bộ nhớ,
 *         hoặc lỗi mở kho dữ liệu.
 */
Status appInit(App *app, const char *bindIp, uint16_t port, const char *dbPath);

/**
 * @brief Chạy máy chủ đến khi nhận SIGINT hoặc SIGTERM.
 *
 * In "PORT <số cổng>" ra stdout khi sẵn sàng để script kiểm thử biết cổng thật.
 *
 * @param[in] bindIp      Địa chỉ lắng nghe, xem appInit.
 * @param[in] port        Cổng lắng nghe, xem appInit.
 * @param[in] dbPath      Đường dẫn SQLite, xem appInit.
 * @param[in] heartbeatMs Thời gian im lặng tối đa trước khi đóng kết nối. <= 0 dùng mặc định.
 * @return 0 khi vòng lặp kết thúc bình thường, 1 khi khởi tạo lỗi.
 */
int appRun(const char *bindIp, uint16_t port, const char *dbPath, int heartbeatMs);

/** @brief Cho biết đã nhận SIGINT hoặc SIGTERM hay chưa. */
bool appStopRequested(void);

/**
 * @brief Mở cổng: socket(), đặt SO_REUSEADDR và O_NONBLOCK, bind() rồi listen().
 *
 * Lưu socket vào app->listenFd và cổng thật vào app->boundPort. Tham số và mã lỗi xem appInit.
 */
Status appListen(App *app, const char *bindIp, uint16_t port);

/**
 * @brief Phục vụ mọi client cho đến khi appStopRequested() trả true.
 * @param[in,out] app Máy chủ đã qua appInit.
 */
void appPollLoop(App *app);

/**
 * @brief Nhận một frame đầy đủ từ connRead và chuyển tới module xử lý.
 * @param[in] envelope Frame đã giải mã, chỉ hợp lệ trong lúc hàm chạy.
 * @param[in] context  AppFrameContext của socket đang đọc.
 * @return OK để đọc tiếp. Mã khác OK khiến vòng lặp đóng kết nối.
 */
Status appHandleCommand(const Envelope *envelope, void *context);

/**
 * @brief Ngắt mọi phiên rồi giải phóng phòng, hàng chờ, trận và kho dữ liệu.
 * @param[in,out] app Máy chủ, có thể là NULL. Gọi nhiều lần vẫn an toàn.
 */
void appCleanup(App *app);

/**
 * @brief Đóng một kết nối và trả ô cho kết nối mới.
 *
 * Tài khoản trong ô được rút khỏi hàng chờ và phòng trước khi đóng socket.
 * generation tăng nên ConnId cũ không còn trỏ vào ô này.
 *
 * @param[in,out] app       Máy chủ.
 * @param[in]     slotIndex Chỉ số ô. Giá trị ngoài phạm vi bị bỏ qua.
 */
void appCloseSlot(App *app, int slotIndex);

/**
 * @brief Gửi ERROR SERVER_FULL rồi đóng socket khi không còn ô trống.
 * @param[in] connectionSocket Socket vừa accept(), hàm này nhận quyền đóng.
 * @return OK nếu gửi đủ frame, BAD_REQUEST nếu send() lỗi hoặc gửi thiếu.
 */
Status appRejectConnection(int connectionSocket);

/**
 * @brief Dọn trạng thái của tài khoản sắp ngắt phiên.
 *
 * Báo mất kết nối cho trận (ghế vẫn được giữ), rút khỏi hàng chờ và phòng chờ,
 * rồi mới ngắt phiên để bạn bè nhận trạng thái offline đúng lúc.
 *
 * @param[in,out] app  Máy chủ.
 * @param[in]     conn Kết nối đang gắn phiên.
 * @param[in]     user Tài khoản của phiên.
 */
void appUserLeave(App *app, ConnId conn, UserId user);

/**
 * @brief Tìm ô của một kết nối còn sống.
 *
 * So cả generation để kết quả xử lý muộn không gửi nhầm cho socket mới dùng lại ô.
 *
 * @param[in] app  Máy chủ, có thể là NULL.
 * @param[in] conn Định danh kết nối.
 * @return Ô kết nối, hoặc NULL nếu ô đã đóng hay đã cấp cho socket khác.
 */
AppConnSlot *appFindLiveSlot(App *app, ConnId conn);

/**
 * @brief Gửi thông báo chủ động (id 0) cho tài khoản đang kết nối.
 * @param[in] app     Máy chủ.
 * @param[in] user    Tài khoản nhận.
 * @param[in] type    Loại thông báo, ví dụ "ROOM_STATE".
 * @param[in] payload Nội dung, nơi gọi vẫn sở hữu.
 * @return OK, NOT_FOUND nếu tài khoản không có kết nối, hoặc lỗi gửi.
 */
Status appPushToUser(App *app, UserId user, const char *type, json_object *payload);

/**
 * @brief Trả OK với payload rỗng, hoặc ERROR kèm mã và thông báo mặc định.
 * @param[in] app    Máy chủ.
 * @param[in] conn   Kết nối nhận phản hồi.
 * @param[in] id     id của yêu cầu.
 * @param[in] status OK hoặc mã lỗi.
 */
void appReplyStatus(App *app, ConnId conn, int32_t id, Status status);

/**
 * @brief Gửi OK kèm payload.
 * @param[in] app     Máy chủ.
 * @param[in] conn    Kết nối nhận phản hồi.
 * @param[in] id      id của yêu cầu.
 * @param[in] payload Nội dung, nơi gọi vẫn sở hữu. NULL thì không gửi gì.
 */
void appReplyOk(App *app, ConnId conn, int32_t id, json_object *payload);

/**
 * @brief Gửi ERROR với thông báo riêng của từng lệnh sảnh.
 * @param[in] app     Máy chủ.
 * @param[in] conn    Kết nối nhận phản hồi.
 * @param[in] id      id của yêu cầu.
 * @param[in] status  Mã lỗi.
 * @param[in] message Thông báo hiển thị cho người dùng.
 */
void appReplyError(App *app, ConnId conn, int32_t id, Status status, const char *message);

/**
 * @brief Gửi một envelope đã dựng sẵn cho kết nối.
 *
 * Lỗi gửi chỉ bật cờ closing, vòng poll sẽ đóng socket sau.
 *
 * @param[in] app      Máy chủ.
 * @param[in] conn     Kết nối nhận.
 * @param[in] envelope Frame cần gửi, nơi gọi vẫn sở hữu payload.
 */
void appSendToConn(App *app, ConnId conn, const Envelope *envelope);

#endif
