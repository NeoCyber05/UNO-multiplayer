#ifndef UNO_APP_H
#define UNO_APP_H

#include "server/lobby/rooms.h"
#include "shared/contracts.h"
#include "shared/net.h"

enum {
    APP_MAX_CONNS = 64,
    /* Client gửi PING mỗi 5 giây. Sau 15 giây không nhận frame mới, máy chủ đóng kết nối. */
    APP_DEFAULT_HEARTBEAT_MS = 15000,
    /* Dự phòng nhiều bản ghi hơn giới hạn 16 trận chạy đồng thời. */
    APP_MATCH_RECORDS = 32,
    APP_BIND_IP_SIZE = 64,   /* Chuỗi IPv4 dạng số, dư chỗ. */
    APP_DB_PATH_SIZE = 256
};

/* Callback kết thúc chỉ mang mã phòng. Giữ danh sách tài khoản ở đây để
 * biết cần cập nhật trạng thái hiện diện của ai sau trận. */
typedef struct {
    bool active;
    char roomId[ROOM_CODE_SIZE];
    UserId users[ROOM_MAX_SEATS]; /* Ghế bot có mã tài khoản bằng 0. */
} AppMatchRecord;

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
    char bindIp[APP_BIND_IP_SIZE];
    char dbPath[APP_DB_PATH_SIZE];
    bool running;
    Store *store;
    AppConnSlot slots[APP_MAX_CONNS];
    Sessions *sessions;
    Rooms *rooms;
    Queue *queue;
    Matches *matches;
    int heartbeatMs;
    AppMatchRecord matchRecords[APP_MATCH_RECORDS];
    /* Chỉ có giá trị khi appUserLeave chạy để callback hủy trận bỏ qua
     * thông báo trùng cho tài khoản sắp ngắt phiên. */
    UserId leavingUser;
};

/**
 * @brief Khởi tạo phiên, phòng, hàng chờ và mở socket lắng nghe.
 *
 * Thứ tự socket(): tạo socket TCP, đặt SO_REUSEADDR và O_NONBLOCK, bind() rồi listen().
 *
 * @param[out] app    Máy chủ cần khởi tạo. Gọi appCleanup để thu hồi, kể cả khi lỗi.
 * @param[in]  bindIp Địa chỉ IPv4 dạng số, NULL nghĩa là "0.0.0.0".
 * @param[in]  port   Cổng lắng nghe. 0 để hệ điều hành chọn cổng trống.
 * @param[in]  dbPath Đường dẫn SQLite, NULL nghĩa là "uno.db".
 * @return OK, BAD_REQUEST nếu bindIp sai, BUSY nếu socket/bind/listen lỗi.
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

/**
 * @brief Yêu cầu vòng lặp dừng ở lượt kiểm tra tiếp theo.
 * @param[in,out] app Máy chủ, có thể là NULL.
 */
void appStop(App *app);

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
 * @brief Đọc byte ngẫu nhiên từ /dev/urandom.
 *
 * Token và mã phòng cần khó đoán, nên dừng máy chủ nếu nguồn ngẫu nhiên lỗi.
 *
 * @param[out] buffer Bộ đệm nhận dữ liệu.
 * @param[in]  length Số byte cần đọc.
 */
void appRandomBytes(void *buffer, size_t length);

/**
 * @brief Tạo chuỗi hex ngẫu nhiên.
 * @param[out] out       Bộ đệm cần ít nhất 2 * byteCount + 1 byte.
 * @param[in]  byteCount Số byte ngẫu nhiên, tối đa 64.
 */
void appRandomHex(char *out, size_t byteCount);

/**
 * @brief Lấy thời gian đơn điệu theo mili giây.
 *
 * Dùng CLOCK_MONOTONIC nên việc chỉnh giờ hệ thống không làm sai timeout.
 *
 * @return Số mili giây tính từ một mốc cố định của hệ điều hành.
 */
uint64_t appNowMs(void);

/**
 * @brief Tìm ô của một kết nối còn sống.
 *
 * So cả generation để kết quả xử lý muộn không gửi nhầm cho socket mới dùng lại ô.
 *
 * @param[in] app  Máy chủ, có thể là NULL.
 * @param[in] conn Định danh kết nối.
 * @return Ô kết nối, hoặc NULL nếu ô đã đóng hay đã cấp cho socket khác.
 */
AppConnSlot *appLiveSlot(App *app, ConnId conn);

/**
 * @brief Gửi thông báo chủ động (id 0) cho tài khoản đang kết nối.
 * @param[in] app     Máy chủ.
 * @param[in] user    Tài khoản nhận.
 * @param[in] type    Loại thông báo, ví dụ "ROOM_STATE".
 * @param[in] payload Nội dung, nơi gọi vẫn sở hữu.
 * @return OK, NOT_FOUND nếu tài khoản không có kết nối, hoặc lỗi gửi.
 */
Status appPush(App *app, UserId user, const char *type, json_object *payload);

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
void appSendRoomFrame(App *app, ConnId conn, const Envelope *envelope);

#endif
