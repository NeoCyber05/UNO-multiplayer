#ifndef UNO_ACCOUNTS_H
#define UNO_ACCOUNTS_H

#include "server/app.h"
#include "shared/contracts.h"
#include "shared/protocol.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Kiểm tra email đăng ký và đăng nhập.
 * @param[in] email Chuỗi do client gửi, có thể là NULL.
 * @return true nếu là ASCII chữ thường dài 3–254 byte và có đúng một '@' ngăn hai phần.
 */
bool accountsValidateEmail(const char *email);

/**
 * @brief Kiểm tra độ dài mật khẩu.
 * @param[in] password Chuỗi do client gửi, có thể là NULL.
 * @return true nếu mật khẩu dài 6–128 byte.
 */
bool accountsValidatePassword(const char *password);

/**
 * @brief Kiểm tra tên hiển thị mới theo quy tắc ASCII.
 * @param[in] name Chuỗi kết thúc bằng NUL.
 * @return true nếu tên dài 1–16 ký tự ASCII in được và có ký tự khác dấu cách.
 */
bool accountsValidateName(const char *name);

/**
 * @brief Đọc trường "name" từ payload.
 * @param[in] payload Payload của REGISTER hoặc PROFILE_UPDATE.
 * @return Chuỗi mượn từ payload, hoặc NULL nếu sai kiểu hay có byte NUL giữa chuỗi.
 */
const char *accountsReadName(json_object *payload);

/**
 * @brief Kiểm tra mã avatar.
 * @param[in] avatar Mã do client gửi, có thể là NULL.
 * @return true nếu mã nằm trong danh sách avatar được hỗ trợ.
 */
bool accountsValidateAvatar(const char *avatar);

enum {
    SESSION_TOKEN_SIZE = 65, /* 64 ký tự hex và byte NUL. */
    ACCOUNT_TAG_SIZE = 32    /* "UNO#" và tối đa 20 chữ số của uint64_t. */
};

/**
 * @brief Tạo token phiên từ 32 byte ngẫu nhiên.
 * @param[out] outToken 64 ký tự hex, kết thúc bằng NUL.
 */
void accountsGenerateToken(char outToken[SESSION_TOKEN_SIZE]);

/**
 * @brief Tạo mã kết bạn công khai dạng "UNO#<userId>".
 * @param[in]  userId Mã tài khoản.
 * @param[out] outTag Chuỗi kết quả, kết thúc bằng NUL.
 */
void accountsFormatTag(UserId userId, char outTag[ACCOUNT_TAG_SIZE]);

/* Bảng phiên lớn hơn APP_MAX_CONNS để giữ được phiên đã ngắt chờ RESUME. */
#define MAX_SESSIONS 256

/* Phiên còn tồn tại khi socket đã ngắt, để RESUME trong vòng 24 giờ từ LOGIN. */
typedef struct {
    bool inUse;
    UserId userId;
    char token[SESSION_TOKEN_SIZE];
    ConnId connId;
    bool connected;
    uint64_t createdAtMs;
} SessionEntry;

struct Sessions {
    SessionEntry entries[MAX_SESSIONS];
};

/**
 * @brief Cấp bảng phiên rỗng cho máy chủ.
 * @param[in,out] app Máy chủ. Gọi lại khi đã có bảng thì giữ nguyên bảng cũ.
 * @return OK, BAD_REQUEST nếu app là NULL, STORAGE_ERROR nếu thiếu bộ nhớ.
 */
Status sessionsInit(App *app);

/**
 * @brief Giải phóng bảng phiên. Gọi nhiều lần vẫn an toàn.
 * @param[in,out] app Máy chủ, có thể là NULL.
 */
void sessionsCleanup(App *app);

/**
 * @brief Gắn tài khoản và token mới vào kết nối sau LOGIN.
 *
 * Ưu tiên ghi đè phiên cũ của cùng tài khoản, sau đó ô trống,
 * cuối cùng là phiên đã ngắt được tạo sớm nhất.
 *
 * @param[in,out] app    Máy chủ.
 * @param[in]     connId Kết nối vừa đăng nhập.
 * @param[in]     userId Tài khoản.
 * @param[in]     token  Token 64 ký tự hex, được sao chép vào bảng.
 * @return OK, BAD_REQUEST nếu đối số sai, BUSY nếu mọi phiên đều đang kết nối.
 */
Status sessionsBind(App *app, ConnId connId, UserId userId, const char *token);

/**
 * @brief Lấy tài khoản đang đăng nhập trên kết nối.
 * @param[in]  app       Máy chủ.
 * @param[in]  connId    Kết nối cần tra.
 * @param[out] outUserId Tài khoản, chỉ ghi khi trả OK.
 * @return OK, hoặc UNAUTHENTICATED nếu slot đã đóng, đã tái sử dụng hay chưa gắn phiên.
 */
Status sessionsUser(App *app, ConnId connId, UserId *outUserId);

/**
 * @brief Tìm kết nối đang mở của một tài khoản.
 * @param[in]  app     Máy chủ.
 * @param[in]  userId  Tài khoản cần tra.
 * @param[out] outConn Kết nối, chỉ ghi khi trả OK.
 * @return OK, hoặc NOT_FOUND khi tài khoản không có phiên đang kết nối.
 */
Status sessionsFindConn(App *app, UserId userId, ConnId *outConn);

/**
 * @brief Chuyển phiên có token sang socket mới (RESUME sau khi rớt mạng).
 * @param[in,out] app    Máy chủ.
 * @param[in]     connId Kết nối mới.
 * @param[in]     token  Token nhận từ LOGIN.
 * @return OK, hoặc UNAUTHENTICATED nếu token sai, hết hạn hay slot đã đóng.
 */
Status sessionsResume(App *app, ConnId connId, const char *token);

/**
 * @brief Đánh dấu phiên của kết nối là đã ngắt, vẫn giữ token để RESUME.
 * @param[in,out] app    Máy chủ.
 * @param[in]     connId Kết nối vừa đóng.
 */
void sessionsDisconnect(App *app, ConnId connId);

/**
 * @brief Xóa hẳn phiên của kết nối, kể cả token.
 *
 * Dùng khi LOGOUT hoặc khi đăng nhập tài khoản khác trên cùng socket.
 *
 * @param[in,out] app    Máy chủ.
 * @param[in]     connId Kết nối cần xóa phiên.
 */
void sessionsLogout(App *app, ConnId connId);

/**
 * @brief Xử lý REGISTER, LOGIN, RESUME và LOGOUT.
 *
 * Token chỉ xuất hiện trong phản hồi LOGIN.
 *
 * @param[in] app      Máy chủ.
 * @param[in] connId   Kết nối gửi lệnh.
 * @param[in] envelope Lệnh cần xử lý.
 * @return OK. Lỗi của lệnh được gửi cho client qua ERROR.
 */
Status accountsHandle(App *app, ConnId connId, const Envelope *envelope);

#endif
