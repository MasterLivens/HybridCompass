/* Minimal esp_http_server stand-in for host_test/ only: declarations so the Web
 * handlers type-check natively. No server, no sockets. */
#pragma once
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <stdbool.h>

typedef void *httpd_handle_t;
typedef struct httpd_req {
    void *user_ctx;
    const char *uri;
    size_t content_len;
} httpd_req_t;

typedef enum { HTTP_GET = 0, HTTP_POST, HTTP_PUT, HTTP_DELETE, HTTP_HEAD, HTTP_OPTIONS } httpd_method_t;

typedef struct {
    int method;
    const char *uri;
    esp_err_t (*handler)(httpd_req_t *r);
    void *user_ctx;
    bool is_websocket;
} httpd_uri_t;

typedef struct {
    uint16_t server_port;
    size_t   stack_size;
    int      max_uri_handlers;
    int      max_open_sockets;
} httpd_config_t;

#define HTTPD_DEFAULT_CONFIG() ((httpd_config_t){ .server_port = 80, .stack_size = 4096, \
                                                  .max_uri_handlers = 16, .max_open_sockets = 4 })
#define HTTPD_RESP_USE_STRLEN -1

typedef enum { HTTPD_500_INTERNAL_SERVER_ERROR = 0, HTTPD_404_NOT_FOUND = 1,
               HTTPD_400_BAD_REQUEST = 2 } httpd_err_code_t;

esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config);
esp_err_t httpd_stop(httpd_handle_t handle);
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri);
esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *req, const char *key, const char *val);
esp_err_t httpd_resp_send(httpd_req_t *req, const char *buf, ssize_t len);
esp_err_t httpd_resp_sendstr(httpd_req_t *req, const char *str);
esp_err_t httpd_resp_send_err(httpd_req_t *req, httpd_err_code_t code, const char *msg);
size_t httpd_req_get_url_query_len(httpd_req_t *req);
esp_err_t httpd_req_get_url_query_str(httpd_req_t *req, char *buf, size_t length);

/* --- WebSocket surface (CONFIG_HTTPD_WS_SUPPORT) --- */
typedef enum {
    HTTPD_WS_TYPE_CONTINUE = 0x0, HTTPD_WS_TYPE_TEXT = 0x1, HTTPD_WS_TYPE_BINARY = 0x2,
    HTTPD_WS_TYPE_CLOSE = 0x8, HTTPD_WS_TYPE_PING = 0x9, HTTPD_WS_TYPE_PONG = 0xA
} httpd_ws_type_t;
typedef enum { HTTPD_WS_CLIENT_INVALID = 0, HTTPD_WS_CLIENT_HTTP,
               HTTPD_WS_CLIENT_WEBSOCKET } httpd_ws_client_status_t;
typedef struct {
    uint8_t *payload; size_t len;
    unsigned final : 1; unsigned type : 4;
    unsigned rsv1 : 1; unsigned rsv2 : 1; unsigned rsv3 : 1;
} httpd_ws_frame_t;
void httpd_get_client_list(httpd_handle_t server, size_t *num_socks, int *sock_fds);
httpd_ws_client_status_t httpd_ws_get_fd_info(httpd_handle_t server, int fd);
esp_err_t httpd_ws_send_frame_async(httpd_handle_t handle, int fd, httpd_ws_frame_t *pkt);

#define HTTPD_SOCK_ERR_TIMEOUT (-3)
int httpd_req_recv(httpd_req_t *req, char *buf, size_t len);
