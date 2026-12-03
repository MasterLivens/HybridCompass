/* Minimal esp_http_server stand-in for host_test/ only: declarations so the Web
 * handlers type-check natively. No server, no sockets. */
#pragma once
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef void *httpd_handle_t;
typedef struct httpd_req {
    void *user_ctx;
    const char *uri;
    const char *query;
} httpd_req_t;

typedef enum { HTTP_GET = 0, HTTP_POST, HTTP_PUT, HTTP_DELETE, HTTP_HEAD, HTTP_OPTIONS } httpd_method_t;

typedef struct {
    int method;
    const char *uri;
    esp_err_t (*handler)(httpd_req_t *r);
    void *user_ctx;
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
