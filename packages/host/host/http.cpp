// SPDX-License-Identifier: Apache-2.0
// This library TU provides only the platform/transport parts of the http
// facade (register_handler, runRequests, platform_listen). The gea_cpp_value
// reply-parsing `create_server` is header-inline and compiled in the geatsc app
// TU, where the full runtime value type exists. The native test harness defines
// GEA_CPP_VALUE_AVAILABLE globally, so disable it here (matching
// host/fetch.cpp) to keep that value-dependent block out of this TU, which
// lacks the type.
#ifdef GEA_CPP_VALUE_AVAILABLE
#define GEA_HTTP_RESTORE_CPP_VALUE_AVAILABLE 1
#undef GEA_CPP_VALUE_AVAILABLE
#endif
#include "host/event_loop.h"
#include "host/http.h"
#ifdef GEA_HTTP_RESTORE_CPP_VALUE_AVAILABLE
#define GEA_CPP_VALUE_AVAILABLE 1
#undef GEA_HTTP_RESTORE_CPP_VALUE_AVAILABLE
#endif

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace gea::host::http {

namespace {

// A request handed from a server worker task to the frame task and back. The
// worker fills `req`, posts it, and waits on `done`; the frame task runs the
// handler, fills `reply`, and sets `done`.
struct PendingRequest {
  NativeHttpServerHandle server = 0;
  HttpRequest req;
  HttpReply reply;
  std::atomic<bool> done{false};
};

std::mutex &queueMutex() {
  static std::mutex m;
  return m;
}

std::vector<std::shared_ptr<PendingRequest>> &requestQueue() {
  static std::vector<std::shared_ptr<PendingRequest>> q;
  return q;
}

std::mutex &handlerMutex() {
  static std::mutex m;
  return m;
}

NativeHttpServerHandle nextHandle() {
  static std::atomic<NativeHttpServerHandle> id{1};
  return id++;
}

// Post a request and block until the frame task has produced a reply (or the
// deadline passes). Returns the filled reply. Called on the server worker task.
HttpReply dispatchAndWait(NativeHttpServerHandle server, HttpRequest req,
                          int timeoutMs, int pollMs,
                          const std::function<void(int)> &sleep) {
  auto pending = std::make_shared<PendingRequest>();
  pending->server = server;
  pending->req = std::move(req);
  {
    std::lock_guard<std::mutex> lock(queueMutex());
    requestQueue().push_back(pending);
    gea::host::wakeApplication();
  }
  int waited = 0;
  while (!pending->done.load(std::memory_order_acquire)) {
    if (waited >= timeoutMs) {
      HttpReply timeout;
      timeout.status = 504;
      timeout.contentType = "text/plain";
      timeout.body = "Gateway Timeout";
      // The frame task may still resolve `pending` later; it just won't be
      // read. The shared_ptr keeps it alive until both sides drop it.
      return timeout;
    }
    sleep(pollMs);
    waited += pollMs;
  }
  return pending->reply;
}

} // namespace

std::unordered_map<NativeHttpServerHandle, RequestHandler> &handlerTable() {
  static std::unordered_map<NativeHttpServerHandle, RequestHandler> table;
  return table;
}

NativeHttpServerHandle register_handler(RequestHandler handler) {
  const NativeHttpServerHandle handle = nextHandle();
  std::lock_guard<std::mutex> lock(handlerMutex());
  handlerTable()[handle] = std::move(handler);
  return handle;
}

void unregister_handler(NativeHttpServerHandle handle) {
  std::lock_guard<std::mutex> lock(handlerMutex());
  handlerTable().erase(handle);
}

void runRequests() {
  std::vector<std::shared_ptr<PendingRequest>> drained;
  {
    std::lock_guard<std::mutex> lock(queueMutex());
    if (requestQueue().empty())
      return;
    drained.swap(requestQueue());
  }
  for (const auto &pending : drained) {
    RequestHandler handler;
    {
      std::lock_guard<std::mutex> lock(handlerMutex());
      auto it = handlerTable().find(pending->server);
      if (it != handlerTable().end())
        handler = it->second;
    }
    if (handler) {
      pending->reply = handler(pending->req);
    } else {
      pending->reply.status = 404;
      pending->reply.contentType = "text/plain";
      pending->reply.body = "Not found";
    }
    pending->done.store(true, std::memory_order_release);
  }
}

namespace {

std::mutex &bundleMutex() {
  static std::mutex m;
  return m;
}

std::vector<const HttpEmbeddedBundle *> &bundleTable() {
  static std::vector<const HttpEmbeddedBundle *> table;
  return table;
}

const HttpEmbeddedAsset *findAsset(const HttpEmbeddedBundle &bundle,
                                   std::string_view path) {
  for (std::size_t i = 0; i < bundle.count; ++i) {
    if (bundle.assets[i].path && path == bundle.assets[i].path)
      return &bundle.assets[i];
  }
  return nullptr;
}

// RFC 9110 If-None-Match: "*" or a comma-separated list of entity tags; weak
// comparison, so W/"x" matches "x".
bool etagMatches(std::string_view header, std::string_view etag) {
  if (etag.empty() || header.empty())
    return false;
  std::size_t begin = 0;
  while (begin < header.size()) {
    auto end = header.find(',', begin);
    if (end == std::string_view::npos)
      end = header.size();
    auto tag = header.substr(begin, end - begin);
    while (!tag.empty() && (tag.front() == ' ' || tag.front() == '\t'))
      tag.remove_prefix(1);
    while (!tag.empty() && (tag.back() == ' ' || tag.back() == '\t'))
      tag.remove_suffix(1);
    if (tag == "*")
      return true;
    if (tag.substr(0, 2) == "W/")
      tag.remove_prefix(2);
    if (tag == etag)
      return true;
    begin = end + 1;
  }
  return false;
}

} // namespace

bool register_embedded_bundle(const HttpEmbeddedBundle *bundle) {
  if (!bundle || !bundle->name)
    return false;
  std::lock_guard<std::mutex> lock(bundleMutex());
  for (auto &entry : bundleTable()) {
    if (std::string_view(entry->name) == bundle->name) {
      entry = bundle;
      return true;
    }
  }
  bundleTable().push_back(bundle);
  return true;
}

const HttpEmbeddedBundle *find_embedded_bundle(std::string_view name) {
  std::lock_guard<std::mutex> lock(bundleMutex());
  for (const auto *bundle : bundleTable()) {
    if (name == bundle->name)
      return bundle;
  }
  return nullptr;
}

EmbeddedAssetResponse resolve_embedded_asset(std::string_view file,
                                             std::string_view ifNoneMatch) {
  EmbeddedAssetResponse response;
  if (!is_embedded_asset_file(file))
    return response;
  auto rest = file.substr(kEmbeddedAssetScheme.size());
  const auto slash = rest.find('/');
  const auto name = rest.substr(0, slash);
  std::string_view path =
      slash == std::string_view::npos ? std::string_view("/")
                                      : rest.substr(slash);
  const HttpEmbeddedBundle *bundle = find_embedded_bundle(name);
  if (!bundle)
    return response;
  if (path.empty() || path == "/")
    path = "/index.html";
  const HttpEmbeddedAsset *asset = findAsset(*bundle, path);
  if (!asset && bundle->fallback) {
    const auto lastSlash = path.rfind('/');
    const auto segment =
        lastSlash == std::string_view::npos ? path : path.substr(lastSlash + 1);
    // A route ("/apps", "/settings/wifi") reloads the app; a missing file
    // ("/assets/old-1a2b.js", "/favicon.ico") stays a 404, so a stale hashed
    // name never comes back as HTML parsed as script.
    if (segment.find('.') == std::string_view::npos)
      asset = findAsset(*bundle, bundle->fallback);
  }
  if (!asset)
    return response;

  response.asset = asset;
  response.contentType =
      asset->contentType ? asset->contentType : "application/octet-stream";
  if (asset->gzip)
    response.headers.push_back({"Content-Encoding", "gzip"});
  response.headers.push_back({"Vary", "Accept-Encoding"});
  response.headers.push_back(
      {"Cache-Control", asset->immutable ? "public, max-age=31536000, immutable"
                                         : "no-cache"});
  if (asset->etag && *asset->etag)
    response.headers.push_back({"ETag", asset->etag});
  response.status =
      asset->etag && etagMatches(ifNoneMatch, asset->etag) ? 304 : 200;
  return response;
}

const char *status_reason(int status) {
  switch (status) {
  case 200: return "OK";
  case 201: return "Created";
  case 202: return "Accepted";
  case 204: return "No Content";
  case 206: return "Partial Content";
  case 301: return "Moved Permanently";
  case 302: return "Found";
  case 303: return "See Other";
  case 304: return "Not Modified";
  case 307: return "Temporary Redirect";
  case 308: return "Permanent Redirect";
  case 400: return "Bad Request";
  case 401: return "Unauthorized";
  case 403: return "Forbidden";
  case 404: return "Not Found";
  case 405: return "Method Not Allowed";
  case 409: return "Conflict";
  case 410: return "Gone";
  case 413: return "Content Too Large";
  case 415: return "Unsupported Media Type";
  case 422: return "Unprocessable Content";
  case 423: return "Locked";
  case 429: return "Too Many Requests";
  case 500: return "Internal Server Error";
  case 501: return "Not Implemented";
  case 502: return "Bad Gateway";
  case 503: return "Service Unavailable";
  case 504: return "Gateway Timeout";
  default: return "";
  }
}

HttpReply test_dispatch(NativeHttpServerHandle handle,
                        const std::string &method, const std::string &path,
                        const std::string &query) {
  RequestHandler handler;
  {
    std::lock_guard<std::mutex> lock(handlerMutex());
    auto it = handlerTable().find(handle);
    if (it != handlerTable().end())
      handler = it->second;
  }
  HttpReply reply;
  if (!handler) {
    reply.status = 404;
    reply.body = "Not found";
    return reply;
  }
  HttpRequest req;
  req.method = method;
  req.path = path;
  req.query = query;

  return handler(req);
}

} // namespace gea::host::http

#if defined(ESP_PLATFORM) && !defined(GEA_EMBEDDED_WIFI_DISABLED)

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_idf_version.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace gea::host::http {

namespace {

constexpr const char *kTag = "gea::host::http";
// The frame task drains requests every frame; e-paper frames can be ~1s, so
// allow generous slack before declaring a gateway timeout.
constexpr int kRendezvousTimeoutMs = 8000;
constexpr int kRendezvousPollMs = 10;
constexpr std::size_t kStreamChunkBytes = 4096;

std::unordered_map<NativeHttpServerHandle, httpd_handle_t> &espServers() {
  static std::unordered_map<NativeHttpServerHandle, httpd_handle_t> map;
  return map;
}

std::string methodName(int method) {
  switch (method) {
  case HTTP_POST:
    return "POST";
  case HTTP_PUT:
    return "PUT";
  case HTTP_DELETE:
    return "DELETE";
  case HTTP_HEAD:
    return "HEAD";
  case HTTP_PATCH:
    return "PATCH";
  default:
    return "GET";
  }
}

// "404 Not Found". httpd_resp_set_status keeps the pointer until the reply
// is sent, so the caller holds the returned string for the whole send. Every
// status the app returns goes out as itself: an unknown code is still sent
// with its own number (an API 401/409/429 must never leave as "200 OK").
std::string statusLine(int status) {
  if (status < 100 || status > 999)
    status = 500;
  const char *reason = status_reason(status);
  std::string line = std::to_string(status);
  line += ' ';
  line += *reason ? reason : "Status";
  return line;
}

bool sameHeaderName(const std::string &a, const char *b) {
  const std::size_t n = std::strlen(b);
  if (a.size() != n)
    return false;
  for (std::size_t i = 0; i < n; ++i) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z')
      x = static_cast<char>(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z')
      y = static_cast<char>(y - 'A' + 'a');
    if (x != y)
      return false;
  }
  return true;
}

// Serve a compiled-in bundle file straight out of flash .rodata. Content-Type,
// encoding and caching come from the bundle; the app's own headers are added
// unless they name one of those.
esp_err_t sendEmbedded(httpd_req_t *r, const HttpRequest &req,
                       const HttpReply &reply) {
  const EmbeddedAssetResponse resolved = resolve_embedded_asset(
      reply.file, find_header(req.headers, "If-None-Match"));
  const std::string status = statusLine(resolved.status);
  httpd_resp_set_status(r, status.c_str());
  if (!resolved.asset) {
    httpd_resp_set_type(r, "text/plain");
    return httpd_resp_sendstr(r, "Not found");
  }
  httpd_resp_set_type(r, resolved.contentType.c_str());
  for (const auto &header : resolved.headers)
    httpd_resp_set_hdr(r, header.name.c_str(), header.value.c_str());
  for (const auto &header : reply.headers) {
    if (!validHttpHeader(header))
      continue;
    bool owned = sameHeaderName(header.name, "Content-Type");
    for (const auto &mine : resolved.headers)
      owned = owned || sameHeaderName(header.name, mine.name.c_str());
    if (!owned)
      httpd_resp_set_hdr(r, header.name.c_str(), header.value.c_str());
  }
  if (resolved.status == 304 || req.method == "HEAD")
    return httpd_resp_send(r, nullptr, 0);
  return httpd_resp_send(
      r, reinterpret_cast<const char *>(resolved.asset->data),
      static_cast<ssize_t>(resolved.asset->size));
}

// Stream a file from disk to the client in chunks, so multi-MB recordings never
// have to fit in RAM.
esp_err_t sendFile(httpd_req_t *r, const HttpReply &reply) {
  FILE *f = std::fopen(reply.file.c_str(), "rb");
  if (!f) {
    httpd_resp_set_status(r, "404 Not Found");
    httpd_resp_set_type(r, "text/plain");
    httpd_resp_sendstr(r, "File not found");
    return ESP_OK;
  }
  const std::string status = statusLine(reply.status);
  httpd_resp_set_status(r, status.c_str());
  httpd_resp_set_type(r, reply.contentType.c_str());
  for (const auto &header : reply.headers) {
    if (validHttpHeader(header))
      httpd_resp_set_hdr(r, header.name.c_str(), header.value.c_str());
  }
  const std::string disposition =
      reply.download.empty()
          ? std::string()
          : "attachment; filename=\"" + reply.download + "\"";
  if (!disposition.empty())
    httpd_resp_set_hdr(r, "Content-Disposition", disposition.c_str());
  auto *buffer = static_cast<char *>(std::malloc(kStreamChunkBytes));
  if (!buffer) {
    std::fclose(f);
    httpd_resp_send_chunk(r, nullptr, 0);
    return ESP_FAIL;
  }
  esp_err_t result = ESP_OK;
  for (;;) {
    const std::size_t read = std::fread(buffer, 1, kStreamChunkBytes, f);
    if (read > 0 && httpd_resp_send_chunk(r, buffer, read) != ESP_OK) {
      result = ESP_FAIL;
      break;
    }
    if (read < kStreamChunkBytes)
      break; // EOF (short read)
  }
  std::free(buffer);
  std::fclose(f);
  if (result == ESP_OK)
    httpd_resp_send_chunk(r, nullptr, 0); // terminate
  return result;
}

esp_err_t wildcardHandler(httpd_req_t *r) {
  const auto server = static_cast<NativeHttpServerHandle>(
      reinterpret_cast<std::uintptr_t>(r->user_ctx));

  // r->uri is a fixed char array (never null); construct directly to avoid a
  // -Werror=address "address will never be NULL" warning.
  std::string uri =
      (r->uri[0] != '\0') ? std::string(r->uri) : std::string("/");
  std::string path = uri;
  std::string query;
  const std::size_t q = uri.find('?');
  if (q != std::string::npos) {
    path = uri.substr(0, q);
    query = uri.substr(q + 1);
  }

  HttpRequest req;
  req.method = methodName(r->method);
  req.path = path;
  req.query = query;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  const auto rawLength = httpd_get_raw_req_data_len(r);
  std::string raw(rawLength, '\0');
  if (rawLength && httpd_get_raw_req_data(r, raw.data(), rawLength) == ESP_OK) {
    req.headers = parseHttpHeaders(raw);
  }
#else
  // Older IDF does not expose header enumeration; retain the standard fields
  // needed by device upload handlers without using private httpd structures.
  for (const char *name :
       {"Host", "Content-Type", "Content-Length", "X-File-Name",
        "Authorization", "Origin", "If-None-Match", "Accept-Encoding"}) {
    const auto length = httpd_req_get_hdr_value_len(r, name);
    if (!length)
      continue;
    std::string value(length + 1, '\0');
    if (httpd_req_get_hdr_value_str(r, name, value.data(), value.size()) ==
        ESP_OK) {
      value.resize(length);
      req.headers.push_back({name, std::move(value)});
    }
  }
#endif

  constexpr int maxBodyBytes = 2 * 1024 * 1024;
  if (r->content_len > maxBodyBytes) {
    httpd_resp_set_status(r, "413 Content Too Large");
    return httpd_resp_sendstr(r, "Request body exceeds 2 MiB");
  }
  req.body.resize(static_cast<std::size_t>(r->content_len));
  std::size_t received = 0;
  while (received < req.body.size()) {
    const int count =
        httpd_req_recv(r, reinterpret_cast<char *>(req.body.data() + received),
                       req.body.size() - received);
    if (count <= 0)
      return ESP_FAIL;
    received += static_cast<std::size_t>(count);
  }

  // The embedded-asset path needs the request's validators after the
  // rendezvous; keep the method and headers, the body has been consumed.
  HttpRequest meta;
  meta.method = req.method;
  meta.headers = req.headers;

  const HttpReply reply = dispatchAndWait(
      server, std::move(req), kRendezvousTimeoutMs, kRendezvousPollMs,
      [](int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); });

  if (is_embedded_asset_file(reply.file))
    return sendEmbedded(r, meta, reply);
  if (!reply.file.empty())
    return sendFile(r, reply);

  const std::string status = statusLine(reply.status);
  httpd_resp_set_status(r, status.c_str());
  httpd_resp_set_type(r, reply.contentType.c_str());
  for (const auto &header : reply.headers) {
    if (validHttpHeader(header))
      httpd_resp_set_hdr(r, header.name.c_str(), header.value.c_str());
  }
  const std::string disposition =
      reply.download.empty()
          ? std::string()
          : "attachment; filename=\"" + reply.download + "\"";
  if (!disposition.empty())
    httpd_resp_set_hdr(r, "Content-Disposition", disposition.c_str());
  httpd_resp_send(r, reply.body.data(), reply.body.size());
  return ESP_OK;
}

} // namespace

bool platform_listen(NativeHttpServerHandle handle, int port) {
  if (espServers().count(handle))
    return true; // already listening

  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = static_cast<std::uint16_t>(port);
  // Every esp_http_server instance defaults to the SAME internal control-socket
  // port (32768); a second instance (the diagnostics server already owns the
  // default) then fails httpd_start with ESP_FAIL. Derive a unique ctrl port
  // from the listen port so the portal coexists with diagnostics/OTA servers.
  config.ctrl_port = static_cast<std::uint16_t>(32768 + (port % 1000) + 1);
  config.stack_size =
      4096; // esp_http_server default; 8192 risked NO_MEM post-WiFi
  config.max_uri_handlers = 6;
  // A personal portal serves a page + an audio stream; a few sockets is plenty.
  // The default (7) competes with the diagnostics/OTA servers for the limited
  // LWIP socket pool, so keep this small.
  config.max_open_sockets = 4;
  config.lru_purge_enable = true;
  config.uri_match_fn = httpd_uri_match_wildcard;
  // Worker tasks block on the frame-task rendezvous; the recv/send timeouts
  // must exceed it so a slow frame doesn't drop the socket mid-request.
  config.recv_wait_timeout = 15;
  config.send_wait_timeout = 15;

  ESP_LOGI(
      kTag,
      "httpd_start :%d heap int8[free=%u largest=%u] dma[free=%u largest=%u]",
      port,
      static_cast<unsigned>(
          heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
      static_cast<unsigned>(heap_caps_get_largest_free_block(
          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
      static_cast<unsigned>(
          heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
      static_cast<unsigned>(heap_caps_get_largest_free_block(
          MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)));
  httpd_handle_t server = nullptr;
  const esp_err_t startErr = httpd_start(&server, &config);
  if (startErr != ESP_OK) {
    ESP_LOGE(kTag, "httpd_start failed on port %d: %s", port,
             esp_err_to_name(startErr));
    return false;
  }

  httpd_uri_t wildcard = {};
  wildcard.uri = "/*";
  wildcard.handler = wildcardHandler;
  wildcard.user_ctx =
      reinterpret_cast<void *>(static_cast<std::uintptr_t>(handle));
  for (const auto method :
       {HTTP_GET, HTTP_POST, HTTP_PUT, HTTP_DELETE, HTTP_HEAD, HTTP_PATCH}) {
    wildcard.method = method;
    if (httpd_register_uri_handler(server, &wildcard) != ESP_OK) {
      httpd_stop(server);
      return false;
    }
  }

  espServers()[handle] = server;
  ESP_LOGI(kTag, "listening on :%d (handle %u)", port,
           static_cast<unsigned>(handle));
  return true;
}

void platform_close(NativeHttpServerHandle handle) {
  auto it = espServers().find(handle);
  if (it == espServers().end())
    return;
  if (it->second)
    httpd_stop(it->second);
  espServers().erase(it);
  ESP_LOGI(kTag, "stopped (handle %u)", static_cast<unsigned>(handle));
}

} // namespace gea::host::http

#else // no ESP network capability

namespace gea::host::http {

// Off-device (host tools, simulator, unit tests): no real socket. listen/close
// are no-ops; tests drive handlers through test_dispatch(). Weak so a platform
// can override with a real implementation.
__attribute__((weak)) bool platform_listen(NativeHttpServerHandle, int) {
  return false;
}
__attribute__((weak)) void platform_close(NativeHttpServerHandle) {}

} // namespace gea::host::http

#endif // ESP_PLATFORM && network capability
