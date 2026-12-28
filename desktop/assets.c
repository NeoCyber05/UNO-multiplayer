/*
 * Cung cấp file giao diện (HTML, JS, CSS, ảnh) cho WebView qua địa chỉ riêng uno://app/...
 *
 * Ví dụ: uno://app/index.html -> ./client/dist/index.html
 * Nhờ vậy ứng dụng đọc giao diện thẳng từ ổ đĩa, không cần chạy thêm web server.
 */

#define _POSIX_C_SOURCE 200809L
#include "bridge.h"
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static char gAssetsDir[512] = "./client/dist";
/* Mỗi scheme chỉ được đăng ký một lần trong một WebKitWebContext. */
static bool gSchemeRegistered = false;

void bridgeSetAssetsDir(const char *assetsDir) {
    if (assetsDir && *assetsDir) {
        /* strncpy không tự thêm ký tự kết thúc khi chuỗi nguồn quá dài, nên dòng sau tự thêm. */
        strncpy(gAssetsDir, assetsDir, sizeof(gAssetsDir) - 1);
        gAssetsDir[sizeof(gAssetsDir) - 1] = '\0';
    }
}

const char *bridgeGetAssetsDir(void) {
    return gAssetsDir;
}

Status bridgeResolvePath(const char *assetsDir, const char *uri, char *outPath,
                           size_t maxLength) {
    if (!assetsDir || !uri || !outPath || maxLength == 0) return BAD_REQUEST;

    /* Bỏ phần đầu "uno://app/" hoặc các dấu "/" để còn lại đường dẫn tương đối. */
    const char *cursor = uri;
    if (strncmp(cursor, "uno://app/", 10) == 0) {
        cursor += 10;
    } else if (strncmp(cursor, "uno://app", 9) == 0) {
        cursor += 9;
        if (*cursor == '/') cursor++;
    } else if (*cursor == '/') {
        while (*cursor == '/') cursor++;
    }

    /* Địa chỉ gốc không ghi tên file thì trả trang chính. */
    const char *relativePath = cursor[0] ? cursor : "index.html";
    int pathLength = snprintf(outPath, maxLength, "%s/%s", assetsDir, relativePath);
    /* snprintf trả độ dài cần có. Bằng hoặc vượt maxLength nghĩa là đường dẫn đã bị cắt. */
    return (pathLength >= 0 && (size_t)pathLength < maxLength) ? OK : BAD_REQUEST;
}

const char *bridgeMimeType(const char *path) {
    if (!path) return "application/octet-stream";
    /* Tìm dấu chấm cuối cùng để tên như app.min.js vẫn ra đuôi .js. */
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";

    if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) return "text/html";
    if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0) {
        return "application/javascript";
    }
    if (strcasecmp(dot, ".css") == 0) return "text/css";
    if (strcasecmp(dot, ".json") == 0) return "application/json";
    if (strcasecmp(dot, ".png") == 0) return "image/png";
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (strcasecmp(dot, ".svg") == 0) return "image/svg+xml";
    if (strcasecmp(dot, ".ico") == 0) return "image/x-icon";
    if (strcasecmp(dot, ".wasm") == 0) return "application/wasm";

    return "application/octet-stream";
}

/*
 * WebKit gọi hàm này mỗi khi trang cần một file uno://.
 * Mọi nhánh đều phải kết thúc request bằng finish hoặc finish_error, nếu không trang sẽ chờ mãi.
 */
static void onUriSchemeRequest(WebKitURISchemeRequest *request, gpointer userData) {
    const char *assetsDir = (const char *)userData;
    if (!assetsDir) assetsDir = bridgeGetAssetsDir();

    const char *uri = webkit_uri_scheme_request_get_uri(request);
    char filePath[512];
    Status status = bridgeResolvePath(assetsDir, uri, filePath, sizeof(filePath));
    if (status != OK) {
        GError *error = g_error_new_literal(G_FILE_ERROR, G_FILE_ERROR_NOENT,
                                            "Invalid URI or access denied");
        webkit_uri_scheme_request_finish_error(request, error);
        g_error_free(error);
        return;
    }

    GFile *file = g_file_new_for_path(filePath);
    GError *error = NULL;
    GFileInputStream *stream = g_file_read(file, NULL, &error);
    if (!stream) {
        GError *reply = error ? error
                              : g_error_new_literal(G_FILE_ERROR, G_FILE_ERROR_NOENT,
                                                    "File not found");
        webkit_uri_scheme_request_finish_error(request, reply);
        if (error) g_error_free(error);
        g_object_unref(file);
        return;
    }

    /* Không lấy được kích thước thì truyền -1, WebKit sẽ đọc đến hết file. */
    GFileInfo *info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
                                        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    gint64 size = info ? g_file_info_get_size(info) : -1;
    if (info) g_object_unref(info);

    const char *mimeType = bridgeMimeType(filePath);
    webkit_uri_scheme_request_finish(request, G_INPUT_STREAM(stream), size, mimeType);

    /* WebKit đã giữ tham chiếu riêng tới stream, ở đây chỉ bỏ tham chiếu của hàm này. */
    g_object_unref(stream);
    g_object_unref(file);
}

void bridgeRegisterUriScheme(WebKitWebContext *context, const char *assetsDir) {
    /* Thư mục thật được lấy từ bridgeGetAssetsDir(), tham số này không được dùng. */
    (void)assetsDir;
    if (gSchemeRegistered) return;
    if (!context) context = webkit_web_context_get_default();
    webkit_web_context_register_uri_scheme(context, "uno",
                                           onUriSchemeRequest,
                                           (gpointer)bridgeGetAssetsDir(), NULL);
    gSchemeRegistered = true;
}
