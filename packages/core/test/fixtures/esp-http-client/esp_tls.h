#pragma once
// The esp-tls names fetch.cpp compiles against. The streamed upload is the only
// caller, and no test here runs it: its connects all fail.
#include <cstddef>
#include <cstdint>
#include <sys/types.h>

#include "esp_err.h"
#if defined(_WIN32) && !defined(_SSIZE_T_DEFINED)
using ssize_t = std::ptrdiff_t;
#endif

constexpr esp_err_t ESP_ERR_ESP_TLS_BASE = 0x8000;
constexpr esp_err_t ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME = ESP_ERR_ESP_TLS_BASE + 0x01;
constexpr esp_err_t ESP_ERR_ESP_TLS_CANNOT_CREATE_SOCKET = ESP_ERR_ESP_TLS_BASE + 0x02;
constexpr esp_err_t ESP_ERR_ESP_TLS_UNSUPPORTED_PROTOCOL_FAMILY = ESP_ERR_ESP_TLS_BASE + 0x03;
constexpr esp_err_t ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST = ESP_ERR_ESP_TLS_BASE + 0x04;
constexpr esp_err_t ESP_ERR_ESP_TLS_SOCKET_SETOPT_FAILED = ESP_ERR_ESP_TLS_BASE + 0x05;
constexpr esp_err_t ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT = ESP_ERR_ESP_TLS_BASE + 0x06;
constexpr int ESP_TLS_ERR_SSL_WANT_READ = -0x6900;
constexpr int ESP_TLS_ERR_SSL_WANT_WRITE = -0x6880;

struct esp_tls_t;
struct esp_tls_client_session_t;
using esp_tls_error_handle_t = void *;
struct esp_tls_cfg_t {
  bool is_plain_tcp;
  esp_err_t (*crt_bundle_attach)(void *conf);
  esp_tls_client_session_t *client_session;
  int timeout_ms;
};

inline esp_tls_t *esp_tls_init() { return nullptr; }
inline int esp_tls_conn_new_sync(const char *, int, int, const esp_tls_cfg_t *, esp_tls_t *) { return -1; }
inline int esp_tls_conn_destroy(esp_tls_t *) { return 0; }
inline ssize_t esp_tls_conn_write(esp_tls_t *, const void *, std::size_t) { return -1; }
inline ssize_t esp_tls_conn_read(esp_tls_t *, void *, std::size_t) { return -1; }
inline esp_err_t esp_tls_get_error_handle(esp_tls_t *, esp_tls_error_handle_t *) { return ESP_FAIL; }
inline esp_err_t esp_tls_get_and_clear_last_error(esp_tls_error_handle_t, int *, int *) { return ESP_OK; }
inline esp_tls_client_session_t *esp_tls_get_client_session(esp_tls_t *) { return nullptr; }
inline void esp_tls_free_client_session(esp_tls_client_session_t *) {}
