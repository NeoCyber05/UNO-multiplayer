#define _POSIX_C_SOURCE 200809L
#include "bridge.h"
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static char gAssetsDir[512] = "./client/dist";
static bool gSchemeRegistered = false;

void bridgeSetAssetsDir(const char *assetsDir) {
    if (assetsDir && *assetsDir) {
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

    const char *cursor = uri;
    if (strncmp(cursor, "uno://app/", 10) == 0) {
        cursor += 10;
    } else if (strncmp(cursor, "uno://app", 9) == 0) {
        cursor += 9;
        if (*cursor == '/') cursor++;
    } else if (strncmp(cursor, "uno:", 4) == 0) {
        cursor += 4;
        while (*cursor == '/') cursor++;
    } else if (*cursor == '/') {
        while (*cursor == '/') cursor++;
    }

    /* URI có mã %xx sai hoặc giải ra byte NUL sẽ bị từ chối. */
    char *decoded = g_uri_unescape_string(cursor, NULL);
    if (!decoded) return BAD_REQUEST;

    /* Chặn đường dẫn tuyệt đối, dấu gạch ngược và ".." sau khi giải mã. */
    Status status = OK;
    if (strchr(decoded, '\\') || decoded[0] == '/' || strstr(decoded, "..")) {
        status = BAD_REQUEST;
    } else {
        const char *relativePath = decoded[0] ? decoded : "index.html";
        int pathLength = snprintf(outPath, maxLength, "%s/%s", assetsDir, relativePath);
        if (pathLength < 0 || (size_t)pathLength >= maxLength) status = BAD_REQUEST;
    }
    g_free(decoded);
    return status;
}

const char *bridgeMimeType(const char *path) {
    if (!path) return "application/octet-stream";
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

    GFileInfo *info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
                                        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    gint64 size = info ? g_file_info_get_size(info) : -1;
    if (info) g_object_unref(info);

    const char *mimeType = bridgeMimeType(filePath);
    webkit_uri_scheme_request_finish(request, G_INPUT_STREAM(stream), size, mimeType);

    g_object_unref(stream);
    g_object_unref(file);
}

void bridgeRegisterUriScheme(WebKitWebContext *context, const char *assetsDir) {
    (void)assetsDir;
    if (gSchemeRegistered) return;
    if (!context) context = webkit_web_context_get_default();
    webkit_web_context_register_uri_scheme(context, "uno",
                                           onUriSchemeRequest,
                                           (gpointer)bridgeGetAssetsDir(), NULL);
    gSchemeRegistered = true;
}
