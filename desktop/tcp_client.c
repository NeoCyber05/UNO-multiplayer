#define _POSIX_C_SOURCE 200809L
#include "tcp_client.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

Status clientResolve(const char *host, uint16_t port, struct sockaddr_in *outAddress) {
    if (!host || port == 0 || !outAddress) return BAD_REQUEST;
    memset(outAddress, 0, sizeof(*outAddress));
    outAddress->sin_family = AF_INET;
    outAddress->sin_port = htons(port);

    // Cách 1. host là IP dạng "a.b.c.d": inet_pton đổi sang nhị phân, không cần DNS.
    if (inet_pton(AF_INET, host, &outAddress->sin_addr) == 1) return OK;

    // Cách 2. host là tên máy: hỏi getaddrinfo, chỉ lấy địa chỉ IPv4 đầu tiên.
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *results = NULL;
    if (getaddrinfo(host, NULL, &hints, &results) != 0 || !results) return NOT_FOUND;
    const struct sockaddr_in *first = (const struct sockaddr_in *)results->ai_addr;
    outAddress->sin_addr = first->sin_addr;
    freeaddrinfo(results);
    return OK;
}

Status clientConnectStart(const struct sockaddr_in *serverAddress, int *outFd,
                          bool *outInProgress) {
    if (!serverAddress || !outFd || !outInProgress) return BAD_REQUEST;
    *outFd = -1;
    *outInProgress = false;
    if (serverAddress->sin_family != AF_INET) return BAD_REQUEST;

    // Bước 1. Tạo socket TCP/IPv4.
    int connectionSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (connectionSocket < 0) return BUSY;

    // Bước 2. Chuyển sang non-blocking TRƯỚC connect() để connect() trả về ngay
    // thay vì chờ bắt tay ba bước (slide Lec07).
    if (!netSetNonBlocking(connectionSocket)) {
        close(connectionSocket);
        return BUSY;
    }

    // Bước 3. connect(): xong ngay (hiếm, thường với loopback) hoặc EINPROGRESS.
    if (connect(connectionSocket, (const struct sockaddr *)serverAddress,
                sizeof(*serverAddress)) == 0) {
        *outFd = connectionSocket;
        return OK;
    }
    /* EINPROGRESS: bắt tay vẫn chạy nền. EINTR với socket non-blocking cũng vậy. */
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

    /* Kết quả của connect đang chờ chỉ đọc được qua SO_ERROR (0 là thành công). */
    int socketError = 0;
    socklen_t length = sizeof(socketError);
    if (getsockopt(connectionSocket, SOL_SOCKET, SO_ERROR, &socketError, &length) != 0 ||
        socketError != 0) {
        close(connectionSocket);
        return BAD_REQUEST;
    }

    Client *client = calloc(1, sizeof(Client));
    if (!client) {
        close(connectionSocket);
        return BUSY;
    }
    if (connInit(&client->conn, connectionSocket, 0, 0) != OK) {
        close(connectionSocket);
        free(client);
        return BAD_REQUEST;
    }
    client->connected = true;
    *out = client;
    return OK;
}

void clientConnectAbort(int connectionSocket) {
    if (connectionSocket >= 0) {
        close(connectionSocket);
    }
}

Status clientSend(Client *client, const Envelope *envelope) {
    if (!client || !client->connected || client->conn.fd < 0 || !envelope) return BAD_REQUEST;
    Status status = connQueue(&client->conn, envelope);
    if (status != OK) return status;
    Status flushStatus = connFlush(&client->conn);
    if (client->onPendingCb) {
        client->onPendingCb(client->pendingCtx, client->conn.outLen > client->conn.outPos);
    }
    return flushStatus;
}

Status clientFlush(Client *client) {
    if (!client || !client->connected || client->conn.fd < 0) return BAD_REQUEST;
    Status status = connFlush(&client->conn);
    if (client->onPendingCb) {
        client->onPendingCb(client->pendingCtx, client->conn.outLen > client->conn.outPos);
    }
    return status;
}

void clientSetPendingCallback(Client *client, ClientPendingCallback callback, void *context) {
    if (!client) return;
    client->onPendingCb = callback;
    client->pendingCtx = context;
}

Status clientRead(Client *client, FrameCallback callback, void *context) {
    if (!client || !client->connected || client->conn.fd < 0) return BAD_REQUEST;
    return connRead(&client->conn, callback, context);
}

int clientFd(const Client *client) {
    return (client && client->connected) ? client->conn.fd : -1;
}

void clientClose(Client *client) {
    if (!client) return;
    connClose(&client->conn);
    client->connected = false;
    free(client);
}
