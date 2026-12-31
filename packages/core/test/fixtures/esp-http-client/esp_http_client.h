#pragma once
// Minimal host stand-in for the parts of ESP-IDF's esp_http_client that fetch
// uses. fake_idf_http_client.cpp implements it; firmware compiles against
// ESP-IDF's own header.
#include <cstdint>

#include "esp_err.h"

struct esp_http_client;
using esp_http_client_handle_t = esp_http_client *;

constexpr esp_err_t ESP_ERR_HTTP_BASE = 0x7000;
constexpr esp_err_t ESP_ERR_HTTP_MAX_REDIRECT = ESP_ERR_HTTP_BASE + 1;
constexpr esp_err_t ESP_ERR_HTTP_CONNECT = ESP_ERR_HTTP_BASE + 2;
constexpr esp_err_t ESP_ERR_HTTP_WRITE_DATA = ESP_ERR_HTTP_BASE + 3;
constexpr esp_err_t ESP_ERR_HTTP_FETCH_HEADER = ESP_ERR_HTTP_BASE + 4;

enum esp_http_client_method_t {
  HTTP_METHOD_GET = 0,
  HTTP_METHOD_POST,
  HTTP_METHOD_PUT,
  HTTP_METHOD_PATCH,
  HTTP_METHOD_DELETE,
  HTTP_METHOD_HEAD,
};

enum esp_http_client_auth_type_t {
  HTTP_AUTH_TYPE_NONE = 0,
  HTTP_AUTH_TYPE_BASIC,
  HTTP_AUTH_TYPE_DIGEST,
};

enum esp_http_client_event_id_t {
  HTTP_EVENT_ERROR = 0,
  HTTP_EVENT_ON_CONNECTED,
  HTTP_EVENT_HEADERS_SENT,
  HTTP_EVENT_ON_HEADER,
  HTTP_EVENT_ON_HEADERS_COMPLETE,
  HTTP_EVENT_ON_STATUS_CODE,
  HTTP_EVENT_ON_DATA,
  HTTP_EVENT_ON_FINISH,
  HTTP_EVENT_DISCONNECTED,
  HTTP_EVENT_REDIRECT,
};

struct esp_http_client_event_t {
  esp_http_client_event_id_t event_id;
  esp_http_client_handle_t client;
  void *data;
  int data_len;
  void *user_data;
  char *header_key;
  char *header_value;
};

using http_event_handle_cb = esp_err_t (*)(esp_http_client_event_t *evt);

struct esp_http_client_config_t {
  const char *url;
  int timeout_ms;
  esp_http_client_method_t method;
  bool keep_alive_enable;
  bool disable_auto_redirect;
  http_event_handle_cb event_handler;
  void *user_data;
  esp_err_t (*crt_bundle_attach)(void *conf);
  bool save_client_session;
};

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);
esp_err_t esp_http_client_perform(esp_http_client_handle_t client);
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int write_len);
std::int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client);
int esp_http_client_read(esp_http_client_handle_t client, char *buffer, int len);
esp_err_t esp_http_client_close(esp_http_client_handle_t client);
esp_err_t esp_http_client_set_url(esp_http_client_handle_t client, const char *url);
esp_err_t esp_http_client_set_method(esp_http_client_handle_t client, esp_http_client_method_t method);
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout_ms);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key, const char *value);
esp_err_t esp_http_client_get_header(esp_http_client_handle_t client, const char *key, char **value);
esp_err_t esp_http_client_delete_header(esp_http_client_handle_t client, const char *key);
esp_err_t esp_http_client_delete_all_headers(esp_http_client_handle_t client);
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int len);
int esp_http_client_get_post_field(esp_http_client_handle_t client, char **data);
esp_err_t esp_http_client_set_username(esp_http_client_handle_t client, const char *username);
esp_err_t esp_http_client_set_password(esp_http_client_handle_t client, const char *password);
esp_err_t esp_http_client_set_authtype(esp_http_client_handle_t client, esp_http_client_auth_type_t auth_type);
esp_err_t esp_http_client_reset_redirect_counter(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
esp_err_t esp_http_client_get_and_clear_last_tls_error(esp_http_client_handle_t client, int *code, int *flags);
