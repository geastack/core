// SPDX-License-Identifier: Apache-2.0
// Test-only stand-in for what fetch's ESP32 path calls: esp_http_client with an
// in-process server behind it, FreeRTOS tasks and queues on threads, and the
// platform's Wi-Fi and allocator.
//
// The client follows ESP-IDF 6.0's esp_http_client.c in what a handle keeps
// between requests: the header list, the body POINTER and its length, the URL's
// credentials, the auth type and the redirect counter all stay until a caller
// changes them, and perform() sends whatever the handle holds. Notably
// set_post_field() stores the pointer without copying, header names lose their
// outer spaces when stored but not when looked up, delete_all_headers() also
// takes Host, set_url() writes Host again only when the host changes, and the
// status code stays the last answer's until the client starts to read the next.

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "fake_idf_http.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "memory.h"
#include "wifi.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

namespace fake_idf {

std::function<Response(const Request &)> server;
bool reachable = true;
bool basic_auth = false;
int tasks_available = 1000;

namespace {
std::mutex g_mutex;
std::vector<Request> g_requests;
std::set<esp_http_client *> g_clients;
int g_next_client = 0;
int g_next_connection = 0;
std::atomic<std::int64_t> g_now_us{1};
}  // namespace

std::vector<Request> takeRequests() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<Request> taken;
  taken.swap(g_requests);
  return taken;
}

void advance(std::int64_t us) { g_now_us += us; }

}  // namespace fake_idf

std::int64_t esp_timer_get_time() { return fake_idf::g_now_us; }

const char *esp_err_to_name(esp_err_t) { return "esp_err"; }

// ---- esp_http_client -------------------------------------------------------

namespace {

constexpr int kMaxRedirects = 10;

struct Header {
  char *key;
  char *value;
};

bool sameName(const char *a, const char *b) {
  for (; *a && *b; ++a, ++b) {
    if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b))) return false;
  }
  return *a == *b;
}

char *copy(const std::string &text) {
  char *out = static_cast<char *>(std::malloc(text.size() + 1));
  std::memcpy(out, text.c_str(), text.size() + 1);
  return out;
}

std::string trimmed(const std::string &text) {
  const std::size_t first = text.find_first_not_of(" \t");
  return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

std::string base64(const std::string &in) {
  static const char *digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (std::size_t i = 0; i < in.size(); i += 3) {
    unsigned bits = static_cast<unsigned char>(in[i]) << 16;
    if (i + 1 < in.size()) bits |= static_cast<unsigned char>(in[i + 1]) << 8;
    if (i + 2 < in.size()) bits |= static_cast<unsigned char>(in[i + 2]);
    out += digits[bits >> 18 & 63];
    out += digits[bits >> 12 & 63];
    out += i + 1 < in.size() ? digits[bits >> 6 & 63] : '=';
    out += i + 2 < in.size() ? digits[bits & 63] : '=';
  }
  return out;
}

}  // namespace

struct esp_http_client {
  int id = 0;
  std::string scheme, host, path = "/", query, username, password;
  bool has_username = false;
  int port = 80;
  esp_http_client_method_t method = HTTP_METHOD_GET;
  esp_http_client_auth_type_t auth_type = HTTP_AUTH_TYPE_NONE;
  std::vector<Header> headers;
  const char *post_data = nullptr;
  int post_len = 0;
  int redirect_counter = 0;
  int timeout_ms = 0;
  int status = 0;
  int connection = 0;  // 0: closed
  bool save_session = false;
  bool session_saved = false;
  bool offered_session = false;
  http_event_handle_cb handler = nullptr;
  void *user_data = nullptr;

  ~esp_http_client() { clearHeaders(); }

  void clearHeaders() {
    for (auto &header : headers) {
      std::free(header.key);
      std::free(header.value);
    }
    headers.clear();
  }

  std::string hostHeader() const {
    return port == 80 || port == 443 ? host : host + ":" + std::to_string(port);
  }

  void dispatch(esp_http_client_event_id_t id, const std::string &data = {}, const std::string &key = {},
                const std::string &value = {}) {
    if (!handler) return;
    std::string mutable_data = data, mutable_key = key, mutable_value = value;
    esp_http_client_event_t event = {};
    event.event_id = id;
    event.client = this;
    event.data = mutable_data.data();
    event.data_len = static_cast<int>(mutable_data.size());
    event.user_data = user_data;
    event.header_key = mutable_key.data();
    event.header_value = mutable_value.data();
    handler(&event);
  }

  fake_idf::Request compose() {
    static const char *const methods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD"};
    const bool length_required =
        method != HTTP_METHOD_GET && method != HTTP_METHOD_HEAD && method != HTTP_METHOD_DELETE;
    if (post_len != 0 || length_required) {
      esp_http_client_set_header(this, "Content-Length", std::to_string(post_len).c_str());
    } else {
      esp_http_client_delete_header(this, "Content-Length");
    }
    fake_idf::Request request;
    request.client = id;
    request.connection = connection;
    request.offered_session = offered_session;
    request.timeout_ms = timeout_ms;
    request.raw = std::string(methods[method]) + " " + path + (query.empty() ? "" : "?" + query) + " HTTP/1.1\r\n";
    for (const auto &header : headers) request.raw += std::string(header.key) + ": " + header.value + "\r\n";
    request.raw += "\r\n";
    // Reads the caller's memory now, as the real client does.
    if (post_data && post_len) request.raw.append(post_data, static_cast<std::size_t>(post_len));
    return request;
  }
};

int fake_idf::handlesHoldingBody() {
  std::lock_guard<std::mutex> lock(g_mutex);
  int holding = 0;
  for (const auto *client : g_clients) holding += client->post_len != 0;
  return holding;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) {
  auto *client = new esp_http_client;
  client->method = config->method;
  client->timeout_ms = config->timeout_ms ? config->timeout_ms : 5000;
  client->handler = config->event_handler;
  client->user_data = config->user_data;
  client->save_session = config->save_client_session;
  if (esp_http_client_set_url(client, config->url) != ESP_OK) {
    delete client;
    return nullptr;
  }
  esp_http_client_set_header(client, "User-Agent", "ESP32 HTTP Client/1.0");
  esp_http_client_set_header(client, "Host", client->hostHeader().c_str());
  std::lock_guard<std::mutex> lock(fake_idf::g_mutex);
  client->id = ++fake_idf::g_next_client;
  fake_idf::g_clients.insert(client);
  return client;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client) {
  if (!client) return ESP_FAIL;
  {
    std::lock_guard<std::mutex> lock(fake_idf::g_mutex);
    fake_idf::g_clients.erase(client);
  }
  delete client;
  return ESP_OK;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t client) {
  client->connection = 0;
  return ESP_OK;
}

esp_err_t esp_http_client_set_url(esp_http_client_handle_t client, const char *text) {
  const std::string url = text;
  const std::size_t scheme_end = url.find("://");
  if (scheme_end == std::string::npos || url.find(' ') != std::string::npos) return ESP_ERR_INVALID_ARG;
  const std::string scheme = url.substr(0, scheme_end);
  const std::size_t start = scheme_end + 3;
  const std::size_t end = url.find_first_of("/?#", start);
  std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
  std::string rest = end == std::string::npos ? "" : url.substr(end, url.find('#', end) - end);
  // Credentials the URL names replace the handle's; a URL without any leaves
  // them, and one with only a user name leaves the password.
  const std::size_t at = authority.rfind('@');
  if (at != std::string::npos) {
    const std::string user = authority.substr(0, at);
    const std::size_t split = user.find(':');
    if (split != std::string::npos) client->password = user.substr(split + 1);
    client->username = user.substr(0, split);
    client->has_username = true;
    authority = authority.substr(at + 1);
  }
  const std::size_t colon = authority.rfind(':');
  const std::string host = authority.substr(0, colon);
  int port = scheme == "https" ? 443 : 80;
  if (colon != std::string::npos) port = std::atoi(authority.c_str() + colon + 1);
  if (!client->host.empty() && client->host != host) {
    esp_http_client_set_header(client, "Host", host.c_str());
    esp_http_client_close(client);
  }
  if (client->port != port) esp_http_client_close(client);
  client->scheme = scheme;
  client->host = host;
  client->port = port;
  const std::size_t question = rest.find('?');
  client->path = rest.substr(0, question);
  if (client->path.empty()) client->path = "/";
  client->query = question == std::string::npos ? "" : rest.substr(question + 1);
  return ESP_OK;
}

esp_err_t esp_http_client_set_method(esp_http_client_handle_t client, esp_http_client_method_t method) {
  client->method = method;
  return ESP_OK;
}

esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout_ms) {
  client->timeout_ms = timeout_ms;
  return ESP_OK;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key, const char *value) {
  if (!value) return esp_http_client_delete_header(client, key);
  for (auto &header : client->headers) {
    if (!sameName(header.key, key)) continue;
    std::free(header.value);
    header.value = copy(trimmed(value));
    return ESP_OK;
  }
  client->headers.push_back({copy(trimmed(key)), copy(trimmed(value))});
  return ESP_OK;
}

esp_err_t esp_http_client_get_header(esp_http_client_handle_t client, const char *key, char **value) {
  *value = nullptr;
  for (auto &header : client->headers) {
    if (!sameName(header.key, key)) continue;
    *value = header.value;
    return ESP_OK;
  }
  return ESP_ERR_NOT_FOUND;
}

esp_err_t esp_http_client_delete_header(esp_http_client_handle_t client, const char *key) {
  for (auto it = client->headers.begin(); it != client->headers.end(); ++it) {
    if (!sameName(it->key, key)) continue;
    std::free(it->key);
    std::free(it->value);
    client->headers.erase(it);
    return ESP_OK;
  }
  return ESP_ERR_NOT_FOUND;
}

esp_err_t esp_http_client_delete_all_headers(esp_http_client_handle_t client) {
  client->clearHeaders();
  return ESP_OK;
}

esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int len) {
  client->post_data = data;
  client->post_len = data ? len : 0;
  if (!data) return esp_http_client_set_header(client, "Content-Type", nullptr);
  char *type = nullptr;
  return esp_http_client_get_header(client, "Content-Type", &type);
}

int esp_http_client_get_post_field(esp_http_client_handle_t client, char **data) {
  if (!client->post_data) return 0;
  *data = const_cast<char *>(client->post_data);
  return client->post_len;
}

esp_err_t esp_http_client_set_username(esp_http_client_handle_t client, const char *username) {
  client->has_username = username != nullptr;
  client->username = username ? username : "";
  return ESP_OK;
}

esp_err_t esp_http_client_set_password(esp_http_client_handle_t client, const char *password) {
  client->password = password ? password : "";
  return ESP_OK;
}

esp_err_t esp_http_client_set_authtype(esp_http_client_handle_t client, esp_http_client_auth_type_t auth_type) {
  client->auth_type = auth_type;
  return ESP_OK;
}

esp_err_t esp_http_client_reset_redirect_counter(esp_http_client_handle_t client) {
  client->redirect_counter = 0;
  return ESP_OK;
}

int esp_http_client_get_status_code(esp_http_client_handle_t client) { return client->status; }

esp_err_t esp_http_client_get_and_clear_last_tls_error(esp_http_client_handle_t, int *, int *) { return ESP_OK; }

namespace {

// esp_http_client_prepare(): before a connect, and before the request a
// challenge makes the client send again.
void writeAuthorization(esp_http_client_handle_t client) {
  if (!client->has_username || client->auth_type != HTTP_AUTH_TYPE_BASIC) return;
  esp_http_client_set_header(client, "Authorization",
                             ("Basic " + base64(client->username + ":" + client->password)).c_str());
}

}  // namespace

esp_err_t esp_http_client_perform(esp_http_client_handle_t client) {
  for (bool again = false;; again = true) {
    if (again || !client->connection) writeAuthorization(client);
    if (!client->connection) {
      if (!fake_idf::reachable) return ESP_ERR_HTTP_CONNECT;
      {
        std::lock_guard<std::mutex> lock(fake_idf::g_mutex);
        client->connection = ++fake_idf::g_next_connection;
      }
      client->offered_session = client->session_saved;
      client->session_saved = client->save_session;
      client->dispatch(HTTP_EVENT_ON_CONNECTED);
    }
    const fake_idf::Request request = client->compose();
    {
      std::lock_guard<std::mutex> lock(fake_idf::g_mutex);
      fake_idf::g_requests.push_back(request);
    }
    const fake_idf::Response response = fake_idf::server ? fake_idf::server(request) : fake_idf::Response{};
    if (response.reset) return ESP_ERR_HTTP_WRITE_DATA;
    client->status = -1;
    if (response.dropped) return ESP_ERR_HTTP_FETCH_HEADER;
    std::string challenge;
    for (const auto &header : response.headers) {
      client->dispatch(HTTP_EVENT_ON_HEADER, {}, header.first, header.second);
      if (sameName(header.first.c_str(), "WWW-Authenticate")) challenge = header.second;
    }
    client->status = response.status;
    client->dispatch(HTTP_EVENT_ON_HEADERS_COMPLETE);
    // A body that came with the headers is delivered before the status is acted on.
    const bool body = !response.body.empty();
    if (body && !response.body_later) client->dispatch(HTTP_EVENT_ON_DATA, response.body);
    if (response.status >= 200 && response.status < 300) {
      client->redirect_counter = 0;
    } else if (client->redirect_counter >= kMaxRedirects) {
      return ESP_ERR_HTTP_MAX_REDIRECT;
    } else if (response.status == 401) {
      if (challenge.empty()) return ESP_ERR_NOT_SUPPORTED;
      client->redirect_counter++;
      if (!fake_idf::basic_auth || challenge.rfind("Basic", 0) != 0) {
        client->auth_type = HTTP_AUTH_TYPE_NONE;
        return ESP_ERR_NOT_SUPPORTED;
      }
      client->auth_type = HTTP_AUTH_TYPE_BASIC;
      continue;  // process_again
    }
    if (body && response.body_later) client->dispatch(HTTP_EVENT_ON_DATA, response.body);
    client->dispatch(HTTP_EVENT_ON_FINISH);
    return ESP_OK;
  }
}

// The streaming calls downloadFile() makes; no test here runs it.
esp_err_t esp_http_client_open(esp_http_client_handle_t, int) { return ESP_FAIL; }
std::int64_t esp_http_client_fetch_headers(esp_http_client_handle_t) { return -1; }
int esp_http_client_read(esp_http_client_handle_t, char *, int) { return -1; }

// ---- FreeRTOS --------------------------------------------------------------

struct QueueDefinition {
  std::mutex mutex;
  std::condition_variable arrived;
  std::deque<std::vector<std::uint8_t>> items;
  std::size_t length = 0;
  std::size_t item_size = 0;
};

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size) {
  auto *queue = new QueueDefinition;
  queue->length = length;
  queue->item_size = item_size;
  return queue;
}

void vQueueDelete(QueueHandle_t queue) { delete queue; }

BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t) {
  {
    std::lock_guard<std::mutex> lock(queue->mutex);
    if (queue->items.size() >= queue->length) return pdFALSE;
    const auto *bytes = static_cast<const std::uint8_t *>(item);
    queue->items.emplace_back(bytes, bytes + queue->item_size);
  }
  queue->arrived.notify_one();
  return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t) {
  std::unique_lock<std::mutex> lock(queue->mutex);
  queue->arrived.wait(lock, [queue] { return !queue->items.empty(); });
  std::memcpy(item, queue->items.front().data(), queue->item_size);
  queue->items.pop_front();
  return pdTRUE;
}

BaseType_t xTaskCreateWithCaps(TaskFunction_t code, const char *, std::uint32_t, void *parameters, UBaseType_t,
                               TaskHandle_t *, std::uint32_t) {
  if (fake_idf::tasks_available <= 0) return pdFALSE;
  --fake_idf::tasks_available;
  std::thread(code, parameters).detach();
  return pdPASS;
}

void vTaskDelay(TickType_t ticks) { std::this_thread::sleep_for(std::chrono::milliseconds(ticks)); }

// ---- the platform ----------------------------------------------------------

namespace gea::framework::network {
bool WifiAdapter::connected() const { return true; }
}  // namespace gea::framework::network

namespace gea::framework::memory {
void *Allocator::allocatePreferSpiram(std::size_t size, std::size_t) { return std::malloc(size); }
void *Allocator::reallocatePreferSpiram(void *ptr, std::size_t size) { return std::realloc(ptr, size); }
void Allocator::free(void *ptr) noexcept { std::free(ptr); }
}  // namespace gea::framework::memory
