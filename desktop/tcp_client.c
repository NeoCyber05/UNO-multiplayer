/*
 * Socket TCP không chặn: thao tác nào chưa làm được ngay thì trả về liền thay vì đứng đợi.
 * Việc đóng gói frame và đệm dữ liệu do Conn trong shared/net.h đảm nhiệm.
 */

#define _POSIX_C_SOURCE 200809L
#include "tcp_client.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

Status clientParseAddress(const char *host, uint16_t port, ClientAddress *out) {
    if (!host || port == 0 || !out) return BAD_REQUEST;

    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    /* htons() đổi port sang thứ tự byte của mạng (big-endian). */
    out->sin_port = htons(port);
    /* inet_pton trả 1 khi hợp lệ, 0 khi chuỗi sai. Không hỗ trợ tên miền như "localhost". */
    return inet_pton(AF_INET, host, &out->sin_addr) == 1 ? OK : BAD_REQUEST;
}

Status clientConnectStart(const ClientAddress *address, int *outFd, bool *outInProgress) {
    if (!address || !outFd || !outInProgress) return BAD_REQUEST;
    *outFd = -1;
    *outInProgress = false;

    int connectionSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (connectionSocket < 0) {
        perror("socket");
        return BUSY;
    }

    /* Bật không chặn trước connect() để không đợi bắt tay TCP tại đây. */
    int flags = fcntl(connectionSocket, F_GETFL, 0);
    if (flags < 0 || fcntl(connectionSocket, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("fcntl");
        close(connectionSocket);
        return BUSY;
    }

    if (connect(connectionSocket, (const struct sockaddr *)address, sizeof(*address)) == 0) {
        *outFd = connectionSocket;
        return OK;
    }
    /* Kết nối không chặn vẫn có thể tiếp tục sau EINTR. */
    if (errno == EINPROGRESS || errno == EINTR) {
        *outFd = connectionSocket;
        *outInProgress = true;
        return OK;
    }
    close(connectionSocket);
    return BAD_REQUEST;
}

Status clientConnectFinish(int connectionSocket, Client **out) {
    if (out) *out = NULL;
    if (connectionSocket < 0 || !out) return BAD_REQUEST;

    /* fd ghi được chỉ báo quá trình đã xong. SO_ERROR mới cho biết kết quả. */
    int sockError = 0;
    socklen_t length = sizeof(sockError);
    if (getsockopt(connectionSocket, SOL_SOCKET, SO_ERROR, &sockError,
                   &length) != 0 || sockError != 0) {
        close(connectionSocket);
        return BAD_REQUEST;
    }

    Client *client = calloc(1, sizeof(Client));
    if (!client) {
        close(connectionSocket);
        return BUSY;
    }
    /* Client chỉ có một kết nối nên slot và generation, vốn dùng cho bảng của server, đều là 0. */
    if (connInit(&client->conn, connectionSocket, 0, 0) != OK) {
        close(connectionSocket);
        free(client);
        return BAD_REQUEST;
    }
    *out = client;
    return OK;
}

void clientConnectAbort(int connectionSocket) {
    if (connectionSocket >= 0) {
        close(connectionSocket);
    }
}

Status clientSend(Client *client, const Envelope *envelope) {
    if (!client || client->conn.fd < 0 || !envelope) return BAD_REQUEST;
    Status status = connQueue(&client->conn, envelope);
    if (status != OK) return status;
    return clientFlush(client);
}

Status clientFlush(Client *client) {
    if (!client || client->conn.fd < 0) return BAD_REQUEST;
    Status status = connFlush(&client->conn);
    /* GUI tự xem outLen/outPos để quyết định có chờ ghi tiếp hay không. */
    if (client->onPendingCb) client->onPendingCb(client->pendingCtx);
    return status;
}

void clientSetPendingCallback(Client *client, ClientPendingCallback callback, void *context) {
    if (!client) return;
    client->onPendingCb = callback;
    client->pendingCtx = context;
}

Status clientRead(Client *client, FrameCallback callback, void *context) {
    if (!client || client->conn.fd < 0) return BAD_REQUEST;
    return connRead(&client->conn, callback, context);
}

int clientFd(const Client *client) {
    return client ? client->conn.fd : -1;
}

void clientClose(Client *client) {
    if (!client) return;
    connClose(&client->conn);
    free(client);
}
