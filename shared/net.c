#include "net.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

enum {
    /* Số byte tối đa đọc mỗi lần trước khi chuyển sang ghép frame. */
    RECEIVE_BUFFER_SIZE = 16384
};

Status connInit(Conn *connection, int fd, uint32_t slot, uint32_t generation) {
    if (!connection) return BAD_REQUEST;
    connection->fd = fd;
    connection->slot = slot;
    connection->generation = generation;
    connection->outLen = 0;
    connection->outPos = 0;
    connection->closing = false;
    frameReaderReset(&connection->reader);

    /* Vòng poll dùng chung một luồng, nên I/O chặn sẽ làm chậm mọi client. */
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
            perror("fcntl O_NONBLOCK");
            return BAD_REQUEST;
        }
    }
    return OK;
}

Status connRead(Conn *connection, FrameCallback onFrame, void *context) {
    if (!connection || connection->fd < 0 || !onFrame) return BAD_REQUEST;
    /* Kết nối đang đóng không nhận thêm yêu cầu. */
    if (connection->closing) return RATE_LIMITED;

    uint8_t receiveBuffer[RECEIVE_BUFFER_SIZE];
    while (1) {
        ssize_t bytesReceived = recv(connection->fd, receiveBuffer, sizeof(receiveBuffer), 0);
        if (bytesReceived < 0) {
            /* Tín hiệu ngắt recv() trước khi có dữ liệu. Thử lại. */
            if (errno == EINTR) continue;
            /* Đã đọc hết dữ liệu có sẵn. Chờ POLLIN tiếp theo. */
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return OK;
            }
            connection->closing = true;
            return BAD_REQUEST;
        }
        if (bytesReceived == 0) {
            /* recv() trả 0 khi phía bên kia đóng chiều gửi. */
            connection->closing = true;
            return BAD_REQUEST;
        }
        Status status = frameAssemble(&connection->reader, receiveBuffer, (size_t)bytesReceived,
                                   onFrame, context);
        if (status != OK) {
            connection->closing = true;
            return status;
        }
    }
}

Status connQueue(Conn *connection, const Envelope *envelope) {
    if (!connection || connection->fd < 0 || !envelope) return BAD_REQUEST;
    if (connection->closing) return RATE_LIMITED;

    /* Dời phần chưa gửi về đầu để chỗ trống nằm liền nhau. */
    if (connection->outPos > 0) {
        if (connection->outLen > connection->outPos) {
            memmove(connection->outBuf, connection->outBuf + connection->outPos,
                    connection->outLen - connection->outPos);
            connection->outLen -= connection->outPos;
        } else {
            connection->outLen = 0;
        }
        connection->outPos = 0;
    }

    uint8_t frameBuffer[FRAME_CAPACITY];
    size_t frameLength = 0;
    Status status = frameEncode(envelope, frameBuffer, sizeof(frameBuffer), &frameLength);
    if (status != OK) return status;

    /* Giới hạn đệm để client không đọc thì bộ nhớ server vẫn hữu hạn. */
    if (connection->outLen + frameLength > CONN_OUT_BUF_SIZE) {
        connection->closing = true;
        return RATE_LIMITED;
    }

    memcpy(connection->outBuf + connection->outLen, frameBuffer, frameLength);
    connection->outLen += frameLength;
    return OK;
}

Status connFlush(Conn *connection) {
    if (!connection || connection->fd < 0) return BAD_REQUEST;

    while (connection->outLen > connection->outPos) {
        size_t bytesToSend = connection->outLen - connection->outPos;
        /* MSG_NOSIGNAL cho send() báo EPIPE mà không phát SIGPIPE. */
        ssize_t bytesSent = send(connection->fd, connection->outBuf + connection->outPos,
                                 bytesToSend, MSG_NOSIGNAL);
        if (bytesSent < 0) {
            if (errno == EINTR) continue;
            /* Đệm gửi của hệ điều hành đã đầy. Gửi tiếp khi có POLLOUT. */
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return OK;
            }
            connection->closing = true;
            return BAD_REQUEST;
        }
        if (bytesSent == 0) {
            connection->closing = true;
            return BAD_REQUEST;
        }
        /* TCP có thể chỉ gửi một phần, nên ghi lại vị trí để tiếp tục. */
        connection->outPos += (size_t)bytesSent;
    }

    connection->outPos = 0;
    connection->outLen = 0;
    return OK;
}

void connClose(Conn *connection) {
    if (!connection) return;
    if (connection->fd >= 0) {
        close(connection->fd);
        connection->fd = -1;
    }
    connection->outLen = 0;
    connection->outPos = 0;
    connection->closing = false;
    connection->slot = 0;
    connection->generation = 0;
    frameReaderReset(&connection->reader);
}
