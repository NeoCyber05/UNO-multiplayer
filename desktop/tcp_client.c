#define _DEFAULT_SOURCE /* inet_aton, gethostbyname */
#include "tcp_client.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

Status clientResolve(const char *host, uint16_t port, ClientAddress *out) {
    if (!host || port == 0 || !out) return BAD_REQUEST;

    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    out->sin_port = htons(port);
    /* Địa chỉ IPv4 dạng số không cần phân giải DNS. */
    if (inet_aton(host, &out->sin_addr)) return OK;
    struct hostent *entry = gethostbyname(host);
    if (!entry || entry->h_addrtype != AF_INET || !entry->h_addr_list[0]) return NOT_FOUND;
    memcpy(&out->sin_addr, entry->h_addr_list[0], sizeof(out->sin_addr));
    return OK;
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
