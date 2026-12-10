#ifndef UNO_NET_H
#define UNO_NET_H

#include "shared/protocol.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    /* Giới hạn dữ liệu chưa gửi để một client đọc chậm không chiếm hết bộ nhớ. */
    CONN_OUT_BUF_SIZE = 262144 /* 256 KiB */
};

/* Kết nối TCP không chặn, giữ frame nhận dở và các byte chưa gửi. */
typedef struct {
    int fd;
    uint32_t slot;
    uint32_t generation;
    FrameReader reader;
    uint8_t outBuf[CONN_OUT_BUF_SIZE];
    size_t outLen;
    size_t outPos;
    bool closing;
} Conn;

/**
 * @brief Nhận quyền đóng socket và bật chế độ không chặn.
 *
 * fd bằng -1 để giữ chỗ. slot là chỉ số trong bảng, generation phân biệt các lần tái sử dụng slot.
 */
Status connInit(Conn *connection, int fd, uint32_t slot, uint32_t generation);

/**
 * @brief Đọc và chuyển từng frame đầy đủ cho callback, dừng ở EAGAIN/EWOULDBLOCK.
 *
 * EOF, lỗi socket, lỗi frame hoặc callback trả lỗi sẽ đánh dấu closing. Kết nối đã closing trả
 * RATE_LIMITED. Đối số sai hoặc fd đã đóng trả BAD_REQUEST.
 */
Status connRead(Conn *connection, FrameCallback onFrame, void *context);

/**
 * @brief Mã hóa và xếp frame, vẫn để nơi gọi sở hữu payload.
 *
 * Gửi bằng connFlush hoặc khi có POLLOUT. Nếu vượt giới hạn đệm thì trả RATE_LIMITED và đánh dấu
 * closing.
 */
Status connQueue(Conn *connection, const Envelope *envelope);

/**
 * @brief Gửi tới khi hết đệm hoặc socket tạm đầy.
 *
 * outLen > outPos thì vẫn cần chờ POLLOUT. Lỗi socket trả BAD_REQUEST và đánh dấu closing.
 */
Status connFlush(Conn *connection);

/**
 * @brief Đóng fd và đặt lại kết nối.
 *
 * Có thể gọi hai lần.
 */
void connClose(Conn *connection);

#endif
