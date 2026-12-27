// SPDX-License-Identifier: Apache-2.0
#ifdef GEA_CPP_VALUE_AVAILABLE
#define GEA_FETCH_RESTORE_CPP_VALUE_AVAILABLE 1
#undef GEA_CPP_VALUE_AVAILABLE
#endif
#include "host/fetch.h"
#ifdef GEA_FETCH_RESTORE_CPP_VALUE_AVAILABLE
#define GEA_CPP_VALUE_AVAILABLE 1
#undef GEA_FETCH_RESTORE_CPP_VALUE_AVAILABLE
#endif

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>

#ifdef __EMSCRIPTEN__
#include <emscripten/em_js.h>
#endif

#if defined(ESP_PLATFORM) && !defined(GEA_EMBEDDED_WIFI_DISABLED)

#include "gea/embedded-host.h"
#include "host/fetch_tls.h"
#include "memory.h"
#include "ethernet.h"
#include "wifi.h"

#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#if GEA_EMBEDDED_ENABLE_HTTPS
#include "esp_crt_bundle.h"
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace gea::framework::host {

namespace {

// Keep-alive connection cache, ONE PER TASK (thread_local): each caller —
// the frame task, each async tile-loader worker — keeps its own
// esp_http_client, so sequential requests to the same scheme://host[:port]
// pay the TCP + TLS handshake once, while different tasks fetch fully in
// PARALLEL (no shared handle, no serializing mutex; esp_http_client handles
// are not thread-safe, which per-task ownership sidesteps entirely).
//
// With CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS the handle also holds the TLS
// session of its last connect and offers it on the next, which then skips the
// key exchange and the certificate checks. So the handle outlives its
// connection: only an origin change, a transport or TLS error, or the task's
// end frees it. It is only ever pointed at its own origin, so no other host is
// offered its session. Nothing else outlives a request:
// FetchResponseBuilder::prepare() starts each one from a clean handle.
thread_local esp_http_client_handle_t g_client = nullptr;
thread_local std::string g_client_origin;  // gea::host::fetch_tls::origin()
thread_local std::string g_client_host;    // the Host header it was made with
thread_local std::int64_t g_client_last_use_us = 0;
thread_local bool g_client_open = false;     // its connection may still be open
thread_local bool g_client_session = false;  // it holds a saved TLS session
// The response's Location header (esp_http_client_get_header reads request
// headers), for the redirects fetch follows itself.
thread_local std::string g_location;
// The response's status, 0 until its headers are in. The handle's own status
// code stays the last response's until it reads the next one, so after a
// request that got no answer it is another request's.
thread_local int g_status = 0;

std::string originOf(const std::string &url) {
  const std::size_t scheme = url.find("://");
  if (scheme == std::string::npos) return url;
  const std::size_t path = url.find('/', scheme + 3);
  return path == std::string::npos ? url : url.substr(0, path);
}

// "host:port" out of a fetch_tls::origin(), for the session log lines.
std::string hostPortOf(const std::string &origin) {
  const std::size_t scheme = origin.find("://");
  return scheme == std::string::npos ? origin : origin.substr(scheme + 3);
}

// Which async worker this task is: 1 and up on the gea_fetch workers, 0 on
// any other task that calls fetch.
thread_local int g_fetch_worker = 0;

// Frees this task's handle, its connection and the TLS session it held.
void dropCachedClient(const char *reason) {
  if (g_client) {
    if (g_client_session) {
      ESP_LOGI("gea::host::fetch", "tls session dropped host=%s kind=fetch worker=%d reason=%s",
               hostPortOf(g_client_origin).c_str(), g_fetch_worker, reason);
    }
    esp_http_client_cleanup(g_client);  // closes the socket + frees the handle
    g_client = nullptr;
  }
  g_client_origin.clear();
  g_client_host.clear();
  g_client_open = false;
  g_client_session = false;
}

// Closes this task's connection (the socket and its TLS context) and keeps the
// handle with its saved session, so the next request to the same origin
// reconnects with a resumed session.
void closeCachedClient() {
  if (g_client && g_client_open) esp_http_client_close(g_client);
  g_client_open = false;
}

// Whether a failed connect got as far as the TLS handshake. esp-tls's codes
// for the name lookup, the socket, the TCP connect and its overall timeout say
// it never did, so an offered session is not to blame. ESP_FAIL is a connect
// that failed without a recorded cause, as a session esp-tls cannot load does.
bool failedInHandshake(esp_err_t err) {
  switch (err) {
    case ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME:
    case ESP_ERR_ESP_TLS_CANNOT_CREATE_SOCKET:
    case ESP_ERR_ESP_TLS_UNSUPPORTED_PROTOCOL_FAMILY:
    case ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST:
    case ESP_ERR_ESP_TLS_SOCKET_SETOPT_FAILED:
    case ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT:
      return false;
    default:
      return err == ESP_FAIL || (err >= ESP_ERR_ESP_TLS_BASE && err < ESP_ERR_ESP_TLS_BASE + 0x100);
  }
}

// Free internal RAM, all of it and the DMA-capable part: what Wi-Fi, lwIP and
// the SD driver need.
struct HeapFigures {
  unsigned internal = 0;
  unsigned fast = 0;

  static HeapFigures now() {
    HeapFigures figures;
    figures.internal = static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    figures.fast =
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT));
    return figures;
  }
};

// The `tls` log line, one per https request (fetch or upload): how long the
// connection took, whether it offered a saved session, how long the whole
// request took, and internal RAM at the start, once connected and at the end.
// A request that never got a response logs `tls failed` with esp-tls's error
// and the certificate verify flags instead, which tells a chain that is not
// trusted apart from no network. Both name the origin only: a URL's path or
// query can be a credential (a presigned link). Plain http logs neither.
class TlsRequestLog {
 public:
  TlsRequestLog(const char *kind, const gea::host::fetch_upload::Target &target)
      : kind_(kind), https_(target.tls), origin_(originText(target)) {}

  TlsRequestLog(const char *kind, const std::string &url) : kind_(kind) {
    gea::host::fetch_upload::Target target;
    if (gea::host::fetch_upload::parseUrl(url, target)) {
      https_ = target.tls;
      origin_ = originText(target);
    } else {
      // A URL the upload parser refuses (credentials in it, a space in the
      // path) may still be one esp_http_client sends.
      origin_ = originOf(url);
      std::string scheme = origin_.substr(0, 8);
      for (auto &c : scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      https_ = scheme == "https://";
    }
  }

  bool https() const { return https_; }

  // An attempt starts; `offered` says it would offer a saved TLS session if it
  // has to connect. One that rides a connection already open never calls
  // markConnected(), and logs kept=1 and connect_ms=0.
  void attempt(bool offered) {
    offered_ = offered;
    connected_ = false;
    attempt_us_ = esp_timer_get_time();
    connect_us_ = attempt_us_;
    at_connect_ = HeapFigures::now();
  }

  void markConnected() {
    connected_ = true;
    connect_us_ = esp_timer_get_time();
    at_connect_ = HeapFigures::now();
  }

  // Whether this attempt made a new connection, and whether it offered a session.
  bool connected() const { return connected_; }
  bool offered() const { return offered_; }

  void finish(int status) const {
    if (!https_) return;
    const HeapFigures end = HeapFigures::now();
    const std::int64_t now = esp_timer_get_time();
    ESP_LOGI("gea::host::fetch",
             "tls origin=%s kind=%s worker=%d kept=%d offered=%d connect_ms=%lld total_ms=%lld status=%d "
             "int_free=%u/%u/%u fast_free=%u/%u/%u int_min=%u psram_free=%u",
             origin_.c_str(), kind_, g_fetch_worker, connected_ ? 0 : 1, offered_ ? 1 : 0,
             static_cast<long long>((connect_us_ - attempt_us_) / 1000), static_cast<long long>((now - start_us_) / 1000),
             status, start_.internal, at_connect_.internal, end.internal, start_.fast, at_connect_.fast, end.fast,
             static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
  }

  // `err` is the call's own error; esp-tls's last error, when it kept one, is
  // the more precise cause and is logged instead. Returns what it logged.
  esp_err_t failed(esp_err_t err, esp_tls_t *tls) const {
    int code = 0;
    int flags = 0;
    esp_tls_error_handle_t errors = nullptr;
    esp_err_t tls_err = ESP_OK;
    if (tls && esp_tls_get_error_handle(tls, &errors) == ESP_OK && errors) {
      tls_err = esp_tls_get_and_clear_last_error(errors, &code, &flags);
    }
    return logFailure(err, tls_err, code, flags);
  }

  esp_err_t failed(esp_err_t err, esp_http_client_handle_t client) const {
    int code = 0;
    int flags = 0;
    const esp_err_t tls_err = esp_http_client_get_and_clear_last_tls_error(client, &code, &flags);
    return logFailure(err, tls_err, code, flags);
  }

 private:
  esp_err_t logFailure(esp_err_t err, esp_err_t tls_err, int code, int flags) const {
    if (tls_err >= ESP_ERR_ESP_TLS_BASE && tls_err < ESP_ERR_ESP_TLS_BASE + 0x100) err = tls_err;
    if (!https_) return err;
    ESP_LOGW("gea::host::fetch",
             "tls failed origin=%s kind=%s worker=%d offered=%d err=%s tls_code=-0x%04X verify_flags=0x%x",
             origin_.c_str(), kind_, g_fetch_worker, offered_ ? 1 : 0, esp_err_to_name(err),
             static_cast<unsigned>(code < 0 ? -code : code), static_cast<unsigned>(flags));
    return err;
  }

  static std::string originText(const gea::host::fetch_upload::Target &target) {
    const std::string host = target.host.find(':') != std::string::npos ? "[" + target.host + "]" : target.host;
    return std::string(target.tls ? "https://" : "http://") + host + ":" + std::to_string(target.port);
  }

  const char *kind_;
  bool https_ = false;
  std::string origin_;
  bool connected_ = false;
  bool offered_ = false;
  std::int64_t start_us_ = esp_timer_get_time();
  std::int64_t attempt_us_ = start_us_;
  std::int64_t connect_us_ = start_us_;
  HeapFigures start_ = HeapFigures::now();
  HeapFigures at_connect_ = start_;
};

// The request esp_http_client_perform() is running on this task, for the
// connect event below.
thread_local TlsRequestLog *g_tls_log = nullptr;
// Its turn at the connect gate, given back by the connect event: perform()
// connects, sends and reads in one call.
thread_local gea::host::fetch_tls::ConnectGate::Turn *g_connect_turn = nullptr;

// Connection reuse (keep-alive) only works through esp_http_client_perform(),
// which delivers the body in chunks via HTTP_EVENT_ON_DATA. This accumulator
// collects those chunks. It is thread_local like the client: the event handler
// runs synchronously inside perform() on the calling task, so each task's
// accumulator only ever sees its own request.
struct BodyAccumulator {
  static constexpr std::size_t kMaxBytes = 2u * 1024u * 1024u;
  std::uint8_t *buffer = nullptr;
  std::size_t capacity = 0;
  std::size_t size = 0;

  void reset() { size = 0; }  // keep the buffer allocated for reuse across tiles

  void release() {
    gea::framework::memory::Allocator::free(buffer);
    buffer = nullptr;
    capacity = 0;
    size = 0;
  }

  void append(const char *data, int len) {
    if (len <= 0) return;
    std::size_t need = size + static_cast<std::size_t>(len);
    if (need > kMaxBytes) need = kMaxBytes;
    if (need > capacity) {
      std::size_t next = capacity ? capacity : 4096;
      while (next < need) next *= 2;
      if (next > kMaxBytes) next = kMaxBytes;
      auto *grown = static_cast<std::uint8_t *>(
          gea::framework::memory::Allocator::reallocatePreferSpiram(buffer, next));
      if (!grown) return;  // realloc failed — keep what we have
      buffer = grown;
      capacity = next;
    }
    const std::size_t room = capacity - size;
    const std::size_t take = static_cast<std::size_t>(len) < room ? static_cast<std::size_t>(len) : room;
    std::memcpy(buffer + size, data, take);
    size += take;
  }
};

thread_local BodyAccumulator g_body;

esp_err_t onHttpEvent(esp_http_client_event_t *evt) {
  if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0) {
    g_body.append(static_cast<const char *>(evt->data), evt->data_len);
  } else if (evt->event_id == HTTP_EVENT_ON_CONNECTED) {
    // Sent once the TCP connect and the TLS handshake are done.
    if (g_tls_log) g_tls_log->markConnected();
    if (g_connect_turn) g_connect_turn->release();
  } else if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
    std::string key = evt->header_key;
    for (auto &c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (key == "location") g_location = evt->header_value;
  } else if (evt->event_id == HTTP_EVENT_ON_HEADERS_COMPLETE) {
    g_status = esp_http_client_get_status_code(evt->client);
  }
  return ESP_OK;
}

}  // namespace

class FetchResponseBuilder {
 public:
  static constexpr std::size_t max_body_bytes = 2u * 1024u * 1024u;
  static constexpr std::size_t initial_body_capacity = 4096;
  static constexpr int timeout_ms = 30000;

  FetchResponseBuilder(const std::string &url, const gea::host::FetchRequestInit &init)
      : url_(url), init_(init) {}

  // Redirects followed before the last one's response is handed back as it
  // is: esp_http_client's own limit.
  static constexpr int max_redirects = 10;

  gea::host::FetchResponse get() const {
    gea::host::FetchResponse result{};
    result.ok = false;
    result.status = 0;

    // WiFi/lwip is opt-in and only initialized during deferred WiFi bring-up
    // (see docs/esp32-connectivity-and-ram.md). Calling esp_http_client before
    // the TCP/IP stack is up triggers an lwip "Invalid mbox" assert that panics
    // and reboots the whole device. Bail with a normal failed response instead,
    // matching browser semantics where fetch rejects on network failure.
    if (!gea::framework::network::online()) {
      ESP_LOGW(logTag(), "fetch(%s) skipped: no network connection", url_.c_str());
      return result;
    }

    // Per-request timeout: callers (e.g. the tile loader) set a short timeout so
    // a transient WiFi/TCP stall fails fast and is retried on a fresh socket,
    // instead of waiting out lwip's multi-RTO retransmit (~15s). Default callers
    // (weather, nominatim) leave it 0 and keep the full timeout_ms.
    const int effective_timeout_ms = init_.timeout_ms > 0 ? init_.timeout_ms : timeout_ms;

    // fetch follows redirects itself (esp_http_client's own would point this
    // task's handle, and the TLS session it holds, at the new host): one to the
    // same origin goes out on the same handle, one to another origin on a new
    // handle, since request() drops the old one on an origin change. The
    // method, headers and body go along, except for what `dropped` names.
    std::string url = url_;
    Dropped dropped;
    for (int redirects = 0;; ++redirects) {
      std::string location;
      result = request(url, dropped, effective_timeout_ms, location);
      if (location.empty()) return result;
      if (redirects >= max_redirects) {
        ESP_LOGW(logTag(), "fetch: stopped after %d redirects", max_redirects);
        return result;
      }
      // The Fetch standard's rule for when a redirect turns the request into a GET.
      const int status = static_cast<int>(result.status);
      const esp_http_client_method_t method = methodFromInit();
      if (status == 303 ? method != HTTP_METHOD_GET && method != HTTP_METHOD_HEAD
                        : (status == 301 || status == 302) && method == HTTP_METHOD_POST) {
        dropped.body = true;
      }
      url = gea::host::fetch_tls::resolveLocation(url, location);
      // The handle still belongs to the origin that answered.
      if (gea::host::fetch_tls::origin(url) != g_client_origin) dropped.credentials = true;
    }
  }

 private:
  // What redirects took off the request. Neither comes back on a later one, not
  // even on one that returns to the first origin.
  struct Dropped {
    bool credentials = false;  // a redirect led to another origin
    bool body = false;         // the request became a GET
  };

  // One request to `url` on this task's handle. `location` is set when the
  // answer is a redirect with a Location header.
  gea::host::FetchResponse request(const std::string &url, const Dropped &dropped, int request_timeout_ms,
                                   std::string &location) const {
    gea::host::FetchResponse result{};
    result.ok = false;
    result.status = 0;

    // Acquire THIS TASK's connection: reuse the thread-local keep-alive client
    // when the origin matches (skips the handshake), otherwise (re)create it.
    // Keep-alive reuse requires esp_http_client_perform() (the manual open/read
    // API always opens a fresh socket and never reuses), so the body arrives
    // via onHttpEvent into the thread-local accumulator. No locking: every
    // task owns its own client + accumulator, so fetches run in parallel.
    g_body.reset();
    const std::string origin = gea::host::fetch_tls::origin(url);
    static gea::host::fetch_tls::ConnectGate s_connect_gate;
    // The handle, its connection and its TLS session belong to one origin.
    if (g_client && g_client_origin != origin) dropCachedClient("origin");
    // Reuse the parked connection only while it's plausibly still open on the
    // server side. Most servers (open-meteo's nginx front included) drop idle
    // keep-alive sockets after a few seconds, and esp_http_client_perform() on
    // a dead socket can block for up to the timeout before failing. Outside the
    // window we reconnect proactively instead of gambling on the stall; inside
    // it, ms-apart tile bursts ride the warm connection. Reconnecting keeps the
    // handle, so it offers the saved session.
    constexpr std::int64_t kReuseWindowUs = 8 * 1000 * 1000;
    bool warm = g_client && g_client_open && (esp_timer_get_time() - g_client_last_use_us) < kReuseWindowUs;
    if (!warm) closeCachedClient();
    TlsRequestLog tls_log("fetch", url);

    for (int attempt = 0; attempt < 2; ++attempt) {
      // Serialize cold connections only. Without
      // CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC a TLS handshake takes tens of KB of
      // internal RAM, and two at once can exhaust it. A request riding an
      // already-warm keep-alive connection skips the gate entirely, so parallel
      // tile downloads stay parallel after each worker's first fetch. A cold
      // one gives its turn back once connected (onHttpEvent), so a long-poll
      // waiting for its answer holds up no other task's connect.
      using Turn = gea::host::fetch_tls::ConnectGate::Turn;
      Turn connect_turn = warm ? Turn() : Turn(s_connect_gate);
      if (!g_client) {
        esp_http_client_config_t config = {};
        config.url = url.c_str();
        config.keep_alive_enable = true;
        config.disable_auto_redirect = true;
        config.event_handler = onHttpEvent;
        config.user_data = &g_body;
#if GEA_EMBEDDED_ENABLE_HTTPS
        config.crt_bundle_attach = esp_crt_bundle_attach;
#endif
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
        // Each connect saves the session it ends with; the next connect on this
        // handle offers it.
        config.save_client_session = tls_log.https();
#endif
        g_client = esp_http_client_init(&config);
        if (!g_client) {
          ESP_LOGE(logTag(), "init failed for %s", url.c_str());
          return result;
        }
        char *host = nullptr;
        esp_http_client_get_header(g_client, "Host", &host);
        g_client_origin = origin;
        g_client_host = host ? host : "";
        g_client_open = false;
        g_client_session = false;
      }
      esp_http_client_handle_t client = g_client;
      if (!prepare(client, url, dropped, request_timeout_ms)) {
        ESP_LOGE(logTag(), "cannot request %s", url.c_str());
        return result;
      }

      g_location.clear();
      g_status = 0;
      tls_log.attempt(g_client_session);
      g_tls_log = &tls_log;
      g_connect_turn = &connect_turn;
      const esp_err_t err = esp_http_client_perform(client);
      g_connect_turn = nullptr;
      g_tls_log = nullptr;
      // The handle keeps the body's address, not a copy, and outlives the body.
      esp_http_client_set_post_field(client, "", 0);
      // Still held only when perform() never connected.
      connect_turn.release();
      g_client_open = true;
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
      // esp_http_client saved the session as soon as the connect succeeded.
      if (tls_log.connected() && tls_log.https()) {
        g_client_session = true;
        ESP_LOGI(logTag(), "tls session stored host=%s kind=fetch worker=%d", hostPortOf(origin).c_str(),
                 g_fetch_worker);
      }
#endif
      if (err != ESP_OK) {
        const bool rode_kept = warm && !tls_log.connected();
        ESP_LOGE(logTag(), "perform failed for %s: %s%s", url.c_str(), esp_err_to_name(err),
                 rode_kept ? " (reused connection went stale; retrying on a fresh one)" : "");
        // An HTTP rejection is still a Fetch Response. ESP-IDF's automatic
        // auth handler can return NOT_SUPPORTED for a Bearer 401 without a
        // WWW-Authenticate challenge; do not turn that into opaque HTTP 0.
        const int status = g_status;
        if (status >= 400) {
          result.status = status;
          readResponseHeaders(result, client);
          if (g_body.size) result.body.assign(g_body.buffer, g_body.buffer + g_body.size);
          // perform() delivers body bytes through HTTP_EVENT_ON_DATA without
          // populating esp_http_client_read()'s cache. Reading that cache after
          // an auth error dereferences raw_data=null with raw_len still set.
          // Preserve the body already delivered to our event handler.
          ESP_LOGW(logTag(), "HTTP rejection status=%d bytes=%u", status,
            static_cast<unsigned>(result.body.size()));
          tls_log.finish(status);
          // The server answered: the connection may be in any state, but the
          // handle and its session are good for the next request.
          closeCachedClient();
          return result;
        }
        const esp_err_t why = tls_log.failed(err, client);
        // A parked socket that died inside the reuse window keeps the handle
        // and its session; a new connection that failed takes them with it.
        if (rode_kept) closeCachedClient();
        else dropCachedClient("error");
        // Retry exactly once: on a fresh connection after a stale socket, so a
        // server-side early close doesn't surface as a failed fetch to the app,
        // and with a full handshake after a resumed one failed in the handshake.
        if (attempt == 0 && (warm || (tls_log.offered() && failedInHandshake(why)))) {
          warm = false;
          g_body.reset();
          continue;
        }
        return result;
      }
      g_client_last_use_us = esp_timer_get_time();

      result.status = static_cast<double>(g_status);
      readResponseHeaders(result, client);
      result.body.assign(g_body.buffer, g_body.buffer + g_body.size);
      // No close/cleanup: keep_alive_enable parks the connection for the next
      // same-origin request.

      result.ok = result.status >= 200.0 && result.status < 300.0;
      ESP_LOGI(logTag(), "%s %s -> %.0f %u bytes", dropped.body ? "GET" : init_.method.c_str(), url.c_str(),
               result.status, static_cast<unsigned>(result.body.size()));
      tls_log.finish(static_cast<int>(result.status));
      const int code = static_cast<int>(result.status);
      if ((code == 301 || code == 302 || code == 303 || code == 307 || code == 308) && !g_location.empty()) {
        location = g_location;
      }
      return result;
    }
    return result;
  }

  // Writes this request on `client`, new or kept. A handle keeps all a request
  // put on it (headers, the body's address, credentials from the URL) and what
  // the client added itself (an Authorization header, the auth type, a count of
  // refused requests and redirects) until each is changed. So this first puts
  // back what esp_http_client_init() leaves, then adds this request and no
  // more, without what redirects dropped; only the connection and the TLS
  // session carry over. False when the client cannot take the URL: the handle
  // then still names the last one, so the request must not go out.
  bool prepare(esp_http_client_handle_t client, const std::string &url, const Dropped &dropped,
               int request_timeout_ms) const {
    esp_http_client_set_post_field(client, nullptr, 0);
    esp_http_client_delete_all_headers(client);
    // Before set_url(), which stores the ones the URL names.
    esp_http_client_set_username(client, nullptr);
    esp_http_client_set_password(client, nullptr);
    esp_http_client_set_authtype(client, HTTP_AUTH_TYPE_NONE);
    esp_http_client_reset_redirect_counter(client);

    // The handle's own origin, so this never closes the connection.
    if (esp_http_client_set_url(client, url.c_str()) != ESP_OK) return false;
    esp_http_client_set_method(client, dropped.body ? HTTP_METHOD_GET : methodFromInit());
    // On a reused socket too, so a stalled reuse fails fast and the retry
    // reconnects.
    esp_http_client_set_timeout_ms(client, request_timeout_ms);

    // OSM's tile usage policy (and other policy-bound APIs) throttle or block
    // the generic esp_http_client default User-Agent ("ESP32 HTTP Client/1.0"),
    // which manifests as intermittent multi-second tarpitted responses. Send an
    // identifying UA on every request; caller headers below may override it.
    esp_http_client_set_header(client, "User-Agent", "gea-embedded/1.0");
    // The client writes Host only for a new handle or another host.
    if (esp_http_client_set_header(client, "Host", g_client_host.c_str()) != ESP_OK) return false;
    for (const auto &kv : init_.headers) {
      esp_http_client_set_header(client, kv.first.c_str(), kv.second.c_str());
    }
    if (dropped.credentials) {
      removeHeaders(client, {"Authorization", "Cookie", "Proxy-Authorization"});
      // A Host among the caller's headers names the first origin.
      if (esp_http_client_set_header(client, "Host", g_client_host.c_str()) != ESP_OK) return false;
    }
    if (dropped.body) {
      // The client itself leaves Content-Length and Transfer-Encoding off a GET without a body.
      removeHeaders(client, {"Content-Type", "Content-Encoding", "Content-Language", "Content-Location"});
    } else if (!init_.body.empty()) {
      esp_http_client_set_post_field(client, reinterpret_cast<const char *>(init_.body.data()),
                                     static_cast<int>(init_.body.size()));
    }
    return true;
  }

  // Takes headers off `client`, whatever the case of their names. It stores a
  // name without its outer spaces but looks it up as given, so "Cookie" and
  // "Cookie " are two headers with one name: remove until none is left.
  static void removeHeaders(esp_http_client_handle_t client, std::initializer_list<const char *> names) {
    for (const char *name : names) {
      while (esp_http_client_delete_header(client, name) == ESP_OK) {
      }
    }
  }

  esp_http_client_method_t methodFromInit() const {
    const std::string &m = init_.method;
    if (m == "POST") return HTTP_METHOD_POST;
    if (m == "PUT") return HTTP_METHOD_PUT;
    if (m == "DELETE") return HTTP_METHOD_DELETE;
    if (m == "PATCH") return HTTP_METHOD_PATCH;
    if (m == "HEAD") return HTTP_METHOD_HEAD;
    return HTTP_METHOD_GET;
  }

  static const char *logTag() {
    return "gea::host::fetch";
  }

  static std::string lowercase(const std::string &s) {
    std::string out(s.size(), '\0');
    std::transform(s.begin(), s.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
    return out;
  }

  static void readResponseHeaders(gea::host::FetchResponse &result, esp_http_client_handle_t client) {
    // esp_http_client doesn't expose a header iterator; sniff the common ones explicitly.
    // Keys are stored lowercased for browser-parity case-insensitive lookup.
    static constexpr const char *common_headers[] = {
      "content-type", "content-length", "set-cookie", "location",
      "www-authenticate", "cache-control",
    };
    for (const char *name : common_headers) {
      char *value = nullptr;
      if (esp_http_client_get_header(client, name, &value) == ESP_OK && value != nullptr) {
        result.headers[lowercase(name)] = value;
      }
    }
  }

  static void *allocate(std::size_t size) {
    return gea::framework::memory::Allocator::allocatePreferSpiram(size);
  }

  static void *reallocate(void *ptr, std::size_t size) {
    return gea::framework::memory::Allocator::reallocatePreferSpiram(ptr, size);
  }

  static std::size_t initialCapacity(int content_length) {
    std::size_t capacity = content_length > 0 ? static_cast<std::size_t>(content_length) : initial_body_capacity;
    return capacity > max_body_bytes ? max_body_bytes : capacity;
  }

  static bool grow(std::uint8_t *&buffer, std::size_t &capacity) {
    std::size_t next_capacity = capacity * 2u;
    if (next_capacity > max_body_bytes) next_capacity = max_body_bytes;
    if (next_capacity <= capacity) return false;

    auto *grown = static_cast<std::uint8_t *>(reallocate(buffer, next_capacity));
    if (!grown) {
      ESP_LOGW(logTag(), "realloc(%u) failed; truncating", static_cast<unsigned>(next_capacity));
      return false;
    }

    buffer = grown;
    capacity = next_capacity;
    return true;
  }

  static void readInto(gea::host::FetchResponse &result, esp_http_client_handle_t client) {
    const int content_length = esp_http_client_fetch_headers(client);
    result.status = static_cast<double>(esp_http_client_get_status_code(client));

    std::size_t capacity = initialCapacity(content_length);
    std::uint8_t *buffer = static_cast<std::uint8_t *>(allocate(capacity));
    if (!buffer) {
      ESP_LOGE(logTag(), "body allocation failed (%u bytes)", static_cast<unsigned>(capacity));
      return;
    }

    std::size_t total = 0;
    while (total < max_body_bytes) {
      if (total == capacity && !grow(buffer, capacity)) break;

      const int to_read = static_cast<int>(capacity - total);
      const int read_len = esp_http_client_read(client, reinterpret_cast<char *>(buffer) + total, to_read);
      if (read_len <= 0) {
        break;
      }
      total += static_cast<std::size_t>(read_len);
    }

    result.body.assign(buffer, buffer + total);
    gea::framework::memory::Allocator::free(buffer);
  }

  const std::string &url_;
  const gea::host::FetchRequestInit &init_;
};

class FetchHost {
 public:
  static gea::host::FetchResponse fetch(const std::string &url) {
    return fetch(url, gea::host::FetchRequestInit{});
  }
  static gea::host::FetchResponse fetch(const std::string &url, const gea::host::FetchRequestInit &init) {
    return FetchResponseBuilder(url, init).get();
  }
  // Frees the calling task's handle (its connection and saved TLS session) and its response buffer. A task
  // that is about to exit must call this: all of it is thread_local, so nothing else would ever free it.
  static void releaseTaskState() {
    dropCachedClient("task-end");
    g_body.release();
  }
  // Between jobs: closes the calling task's connection and frees its response buffer, but keeps the handle
  // and its saved TLS session (a few KB of heap, no socket), so the next request to the same origin
  // resumes the session instead of a full handshake.
  static void parkTaskState() {
    closeCachedClient();
    g_body.release();
  }
  // Names the calling task in the tls log lines: the async workers are 1 and up.
  static void setWorker(int worker) { g_fetch_worker = worker; }
};

#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
// The TLS sessions streamed uploads resume, one per host:port. Shared by all
// tasks, because an upload makes a new connection every time, on whichever
// worker is free.
namespace {
gea::host::fetch_tls::SessionCache<esp_tls_client_session_t> &uploadSessions() {
  static gea::host::fetch_tls::SessionCache<esp_tls_client_session_t> sessions(4, esp_tls_free_client_session);
  return sessions;
}
}  // namespace
#endif

// Streaming upload over a raw socket (esp_tls: TLS for https, plain TCP for
// http) and not esp_http_client, whose manual open/write path leaves the socket
// in EINPROGRESS, so that every write fails with "Connection already in
// progress". Writes the request head, `prefix`, the file in 2 KB chunks and
// `suffix`, then reads and de-chunks the response. The file never sits in RAM.
class UploadStreamer {
 public:
  // Write all `len` bytes, tolerating partial writes and TLS WANT_READ/WANT_WRITE
  // (slow link) by briefly waiting and retrying. False only after a long stall.
  static bool tlsWriteAll(esp_tls_t *tls, const char *data, std::size_t len) {
    std::size_t sent = 0;
    int stalls = 0;
    while (sent < len) {
      const ssize_t w = esp_tls_conn_write(tls, data + sent, len - sent);
      if (w > 0) {
        sent += static_cast<std::size_t>(w);
        stalls = 0;
        continue;
      }
      if (w == ESP_TLS_ERR_SSL_WANT_WRITE || w == ESP_TLS_ERR_SSL_WANT_READ || w == 0) {
        if (++stalls > 6000) {
          std::printf("[upload-diag] write STALL-timeout sent=%u internal_free=%u\n",
                      static_cast<unsigned>(sent),
                      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
          return false;  // ~60 s with no progress -> give up
        }
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      std::printf("[upload-diag] write HARD-ERR esp_tls=%d (-0x%04X) sent=%u internal_free=%u\n",
                  static_cast<int>(w), static_cast<unsigned>(-w), static_cast<unsigned>(sent),
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
      return false;  // hard TLS/socket error
    }
    return true;
  }

  // Strip HTTP/1.1 chunked transfer-encoding framing from a body (raw TLS gives
  // us the framing that esp_http_client would otherwise remove).
  static std::string dechunk(const std::string &body) {
    std::string out;
    std::size_t i = 0;
    while (i < body.size()) {
      const std::size_t eol = body.find("\r\n", i);
      if (eol == std::string::npos) break;
      const long size = std::strtol(body.substr(i, eol - i).c_str(), nullptr, 16);
      if (size <= 0) break;
      const std::size_t start = eol + 2;
      if (start + static_cast<std::size_t>(size) > body.size()) {
        out.append(body, start, body.size() - start);
        break;
      }
      out.append(body, start, static_cast<std::size_t>(size));
      i = start + static_cast<std::size_t>(size) + 2;  // skip chunk + trailing CRLF
    }
    return out;
  }

  static gea::host::FetchResponse upload(const std::string &url, const std::string &authorization,
                                         const std::string &contentType, const std::string &prefix,
                                         const std::string &filePath, const std::string &suffix,
                                         const gea::host::FetchUploadInit &init) {
    gea::host::FetchResponse result{};
    result.ok = false;
    result.status = 0;
    // A URL or a request head this cannot send is refused before connecting.
    gea::host::fetch_upload::Target target;
    std::vector<std::pair<std::string, std::string>> checkedHeaders;
    if (!gea::host::fetch_upload::parseUrl(url, target) ||
        !gea::host::fetch_upload::requestHeaders(authorization, contentType, init, checkedHeaders)) {
      ESP_LOGE("gea::host::fetch", "uploadFile: refused a URL, method or header it cannot send");
      result.status = -13;
      return result;
    }
    const std::string &host = target.host;
    // The log names the host and path, never the query: a presigned URL's
    // query is its credential.
    const std::string where = host + target.path.substr(0, target.path.find('?'));
    if (!gea::framework::network::online()) {
      ESP_LOGW("gea::host::fetch", "uploadFile(%s) skipped: no network connection", where.c_str());
      result.status = -10;  // WiFi link down (e.g. dropped during a prior upload)
      return result;
    }

    FILE *f = std::fopen(filePath.c_str(), "rb");
    if (!f) {
      ESP_LOGE("gea::host::fetch", "uploadFile: cannot open %s", filePath.c_str());
      result.status = -11;  // SD open failed
      return result;
    }
    std::fseek(f, 0, SEEK_END);
    const long fileSize = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (fileSize < 0) {
      std::fclose(f);
      return result;
    }
    const long contentLength =
        static_cast<long>(prefix.size()) + fileSize + static_cast<long>(suffix.size());
    // Reset progress to this upload's body size so the Sync screen bar reflects
    // bytes streamed (prefix + file + suffix). The HTTP head is tiny and not
    // counted. One upload runs at a time, so a single global counter suffices.
    gea::host::uploadProgressReset(contentLength);

    TlsRequestLog tls_log("upload", target);
    // An https upload offers the session the last upload to this host and
    // port ended with, if one is saved; the entry is this connection's until
    // it stores the session it ends with.
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
    const std::string sessionKey = host + ":" + std::to_string(target.port);
    esp_tls_client_session_t *offered = target.tls ? uploadSessions().take(sessionKey) : nullptr;
#endif
    esp_tls_t *tls = nullptr;
    for (int attempt = 0; attempt < 2; ++attempt) {
      esp_tls_cfg_t cfg = {};
      cfg.is_plain_tcp = !target.tls;
#if GEA_EMBEDDED_ENABLE_HTTPS
      if (target.tls) cfg.crt_bundle_attach = esp_crt_bundle_attach;
#endif
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
      cfg.client_session = offered;
      tls_log.attempt(offered != nullptr);
#else
      tls_log.attempt(false);
#endif
      cfg.timeout_ms = 300000;
      tls = esp_tls_init();
      if (!tls) break;
      if (esp_tls_conn_new_sync(host.c_str(), static_cast<int>(host.size()), target.port, &cfg, tls) == 1) break;
      ESP_LOGE("gea::host::fetch", "uploadFile: %s connect to %s:%d failed", target.tls ? "TLS" : "TCP", host.c_str(),
               target.port);
      const esp_err_t why = tls_log.failed(ESP_FAIL, tls);
      esp_tls_conn_destroy(tls);
      tls = nullptr;
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
      if (offered) {
        if (failedInHandshake(why)) {
          // The resumed handshake failed: forget the session and try once more
          // in full. Not after a TCP failure or timeout, which a session does
          // not cause and which may already have waited the whole timeout.
          uploadSessions().discard(offered);
          offered = nullptr;
          ESP_LOGI("gea::host::fetch", "tls session dropped host=%s kind=upload reason=handshake-failed",
                   sessionKey.c_str());
          continue;
        }
        uploadSessions().giveBack(sessionKey, offered);
        offered = nullptr;
      }
#else
      (void)why;
#endif
      break;
    }
    if (!tls) {
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
      uploadSessions().giveBack(sessionKey, offered);  // esp_tls_init() failed before it was offered
#endif
      std::fclose(f);
      result.status = -12;  // TLS/TCP connect failed (link up but couldn't reach host)
      return result;
    }
    tls_log.markConnected();
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
    if (target.tls) {
      // The handshake copied the offered session; keep the one it ended with.
      uploadSessions().discard(offered);
      offered = nullptr;
      esp_tls_client_session_t *saved = esp_tls_get_client_session(tls);
      if (saved) {
        const std::string evicted = uploadSessions().put(sessionKey, saved);
        ESP_LOGI("gea::host::fetch", "tls session stored host=%s kind=upload worker=%d", sessionKey.c_str(),
                 g_fetch_worker);
        if (!evicted.empty()) {
          ESP_LOGI("gea::host::fetch", "tls session dropped host=%s kind=upload reason=full", evicted.c_str());
        }
      }
    }
#endif

    // Always holds a User-Agent and an Accept: some servers reject a request
    // without them.
    const std::string head =
        gea::host::fetch_upload::requestHead(target, authorization, contentType, init, contentLength);

    bool writeOk = tlsWriteAll(tls, head.data(), head.size()) &&
                   (prefix.empty() || tlsWriteAll(tls, prefix.data(), prefix.size()));
    if (writeOk && !prefix.empty()) gea::host::uploadProgressAdd(static_cast<long long>(prefix.size()));
    long bytesStreamed = 0;
    // Diagnostic failure code surfaced as result.status (negative) so the Sync
    // screen distinguishes WHY the body write failed without needing serial:
    // -7 = buffer alloc, -8 = SD short-read (RAM/SD), -9 = TLS/socket write error.
    int failKind = 0;
    if (writeOk) {
      // The SD driver reads straight into DMA-capable internal RAM. For PSRAM
      // it may allocate an internal bounce buffer on every read, which fails
      // partway through a long upload when internal RAM is short, and fread
      // then ends the file early. PSRAM is therefore only the fallback. It
      // reads without such allocations on a mount with
      // SDMMC_HOST_FLAG_ALLOC_ALIGNED_BUF and on a chip whose SD DMA reaches
      // PSRAM. Don't ask for plain MALLOC_CAP_8BIT or MALLOC_CAP_INTERNAL: the
      // block may be RTC fast memory, which DMA can't reach and the driver
      // doesn't bounce.
      constexpr std::size_t kUploadChunk = 2048;
      char *buffer = static_cast<char *>(heap_caps_malloc_prefer(
          kUploadChunk, 2, MALLOC_CAP_DMA | MALLOC_CAP_8BIT,
          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT | MALLOC_CAP_CACHE_ALIGNED));
      if (buffer) {
        std::size_t n;
        while ((n = std::fread(buffer, 1, kUploadChunk, f)) > 0) {
          if (!tlsWriteAll(tls, buffer, n)) {
            writeOk = false;
            failKind = -9;
            break;
          }
          bytesStreamed += static_cast<long>(n);
          gea::host::uploadProgressAdd(static_cast<long long>(n));
        }
        // A short read (SD error, or fewer bytes than the file) truncates the
        // body; fail loudly instead of shipping a partial upload that the
        // server hangs waiting to complete.
        if (writeOk && (std::ferror(f) || bytesStreamed != fileSize)) {
          std::printf("[upload-diag] SHORT-READ %ld/%ld bytes ferror=%d internal_free=%u\n",
                      bytesStreamed, fileSize, std::ferror(f),
                      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
          writeOk = false;
          failKind = -8;
        }
        heap_caps_free(buffer);
      } else {
        writeOk = false;
        failKind = -7;
      }
    }
    std::fclose(f);
    if (writeOk && !suffix.empty()) {
      writeOk = tlsWriteAll(tls, suffix.data(), suffix.size());
      if (writeOk) gea::host::uploadProgressAdd(static_cast<long long>(suffix.size()));
      else failKind = -9;
    }
    if (!writeOk) {
      ESP_LOGE("gea::host::fetch", "uploadFile write failed for %s", where.c_str());
      esp_tls_conn_destroy(tls);
      // -9 default covers head/prefix write failures (the only other writeOk path).
      result.status = failKind ? failKind : -9;
      tls_log.finish(static_cast<int>(result.status));
      return result;
    }

    // Read the whole response (Connection: close).
    std::string resp;
    char rbuf[1024];
    for (;;) {
      const ssize_t r = esp_tls_conn_read(tls, rbuf, sizeof(rbuf));
      if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      if (r <= 0) break;  // 0 = closed, <0 = error/EOF
      resp.append(rbuf, static_cast<std::size_t>(r));
      if (resp.size() > 256u * 1024u) break;
    }
    esp_tls_conn_destroy(tls);

    const std::size_t statusSp = resp.find(' ');
    if (statusSp != std::string::npos) result.status = std::strtod(resp.c_str() + statusSp + 1, nullptr);
    const std::size_t bodyStart = resp.find("\r\n\r\n");
    if (bodyStart != std::string::npos) {
      std::string headers = resp.substr(0, bodyStart);
      std::transform(headers.begin(), headers.end(), headers.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      std::string body = resp.substr(bodyStart + 4);
      if (headers.find("transfer-encoding: chunked") != std::string::npos) body = dechunk(body);
      result.body.assign(body.begin(), body.end());
    }
    // The body was fully written (the !writeOk early-return above is the only
    // path that keeps status 0), so a still-zero status here means the response
    // never arrived — the connection dropped/timed out after the upload. Surface
    // it as -4 to distinguish from a write failure (0).
    if (result.status == 0.0) result.status = -4;
    result.ok = result.status >= 200.0 && result.status < 300.0;
    std::printf("[upload-diag] DONE status=%.0f resp_bytes=%u body_bytes=%u internal_free=%u\n",
                result.status, static_cast<unsigned>(resp.size()),
                static_cast<unsigned>(result.body.size()),
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
    ESP_LOGI("gea::host::fetch", "upload %s -> %.0f (body=%u total=%u file=%ld)", where.c_str(),
             result.status, static_cast<unsigned>(result.body.size()),
             static_cast<unsigned>(resp.size()), fileSize);
    tls_log.finish(static_cast<int>(result.status));
    if (!result.ok) {
      ESP_LOGW("gea::host::fetch", "upload error resp: %.300s", resp.c_str());
    }
    return result;
  }
};

}  // namespace gea::framework::host

gea::host::FetchResponse gea::host::fetch(const std::string &url) {
  return gea::framework::host::FetchHost::fetch(url, FetchRequestInit{});
}

gea::host::FetchResponse gea::host::fetch(const std::string &url, const FetchRequestInit &init) {
  return gea::framework::host::FetchHost::fetch(url, init);
}

gea::host::FetchResponse gea::host::uploadFile(const std::string &url, const std::string &authorization,
                                               const std::string &contentType, const std::string &prefix,
                                               const std::string &filePath, const std::string &suffix) {
  return uploadFile(url, authorization, contentType, prefix, filePath, suffix, FetchUploadInit{});
}

gea::host::FetchResponse gea::host::uploadFile(const std::string &url, const std::string &authorization,
                                               const std::string &contentType, const std::string &prefix,
                                               const std::string &filePath, const std::string &suffix,
                                               const FetchUploadInit &init) {
  return gea::framework::host::UploadStreamer::upload(url, authorization, contentType, prefix, filePath, suffix,
                                                      init);
}

// Streaming GET -> SD file. Uses esp_http_client's manual open/read so the body
// is written to `destPath` chunk-by-chunk (PSRAM scratch), never buffered whole
// in RAM (unlike the perform()-based FetchHost path, which caps at 2 MB). The SD
// is a separate peripheral, so these PSRAM writes never hit a flash-cache-disable
// window. Runs on the async worker; one transfer at a time shares the progress
// byte counters.
gea::host::FetchResponse gea::host::downloadFile(const std::string &url, const std::string &authorization,
                                                 const std::string &destPath) {
  gea::host::FetchResponse result{};
  result.ok = false;
  result.status = 0;
  if (!gea::framework::network::online()) {
    ESP_LOGW("gea::host::fetch", "downloadFile(%s) skipped: no network connection", url.c_str());
    return result;
  }

  esp_http_client_config_t config = {};
  config.url = url.c_str();
  config.timeout_ms = 300000;
  config.method = HTTP_METHOD_GET;
#if GEA_EMBEDDED_ENABLE_HTTPS
  config.crt_bundle_attach = esp_crt_bundle_attach;
#endif
  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (!client) {
    ESP_LOGE("gea::host::fetch", "downloadFile: init failed for %s", url.c_str());
    return result;
  }
  if (!authorization.empty()) esp_http_client_set_header(client, "Authorization", authorization.c_str());
  esp_http_client_set_header(client, "User-Agent", "gea-embedded/1.0");
  esp_http_client_set_header(client, "Accept", "*/*");

  if (esp_http_client_open(client, 0) != ESP_OK) {  // 0 = no request body (GET)
    ESP_LOGE("gea::host::fetch", "downloadFile: open failed for %s", url.c_str());
    esp_http_client_cleanup(client);
    return result;
  }
  const int64_t contentLength = esp_http_client_fetch_headers(client);  // -1 if chunked/unknown
  result.status = static_cast<double>(esp_http_client_get_status_code(client));
  result.ok = result.status >= 200.0 && result.status < 300.0;
  if (!result.ok) {
    ESP_LOGW("gea::host::fetch", "downloadFile %s -> %.0f", url.c_str(), result.status);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return result;
  }

  FILE *f = std::fopen(destPath.c_str(), "wb");
  if (!f) {
    ESP_LOGE("gea::host::fetch", "downloadFile: cannot open %s for write", destPath.c_str());
    result.ok = false;
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return result;
  }

  gea::host::uploadProgressReset(contentLength > 0 ? static_cast<long long>(contentLength) : 0);

  constexpr std::size_t kChunk = 16384;
  char *buffer = static_cast<char *>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!buffer) buffer = static_cast<char *>(heap_caps_malloc(kChunk, MALLOC_CAP_8BIT));
  bool ok = buffer != nullptr;
  long long received = 0;
  if (ok) {
    while (true) {
      const int r = esp_http_client_read(client, buffer, kChunk);
      if (r < 0) {  // read error
        ok = false;
        break;
      }
      if (r == 0) break;  // EOF / connection closed
      if (std::fwrite(buffer, 1, static_cast<std::size_t>(r), f) != static_cast<std::size_t>(r)) {
        ok = false;  // SD write failed (full?)
        break;
      }
      received += r;
      gea::host::uploadProgressAdd(static_cast<long long>(r));
    }
    heap_caps_free(buffer);
  }
  std::fclose(f);
  // A short read against a known Content-Length means the transfer was truncated.
  if (ok && contentLength > 0 && received != contentLength) ok = false;
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  result.ok = result.ok && ok;
  ESP_LOGI("gea::host::fetch", "download %s -> %.0f (%lld bytes -> %s)", url.c_str(), result.status,
           received, destPath.c_str());
  return result;
}

#else  // ESP_PLATFORM

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

#include "platform/file_cache.h"
#include "text_lines.h"
#ifndef __EMSCRIPTEN__
#include <thread>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace gea::framework::host {

#ifdef __EMSCRIPTEN__

namespace {

EM_ASYNC_JS(char *, gea_web_fetch_bridge, (const char *url_ptr, int url_len, const char *method_ptr, int method_len,
                                           const char *body_ptr, int body_len, const char *headers_ptr, int headers_len), {
  const url = UTF8ToString(url_ptr, url_len);
  const method = UTF8ToString(method_ptr, method_len) || "GET";
  const requestBody = body_len > 0 ? HEAPU8.slice(body_ptr, body_ptr + body_len) : new Uint8Array(0);
  const headerText = UTF8ToString(headers_ptr, headers_len);

  // Pack [int32 headerLen][int32 bodyLen][header utf8][raw body bytes] so binary
  // bodies (e.g. PNG tiles) survive the JS->WASM boundary intact. The header is
  // "status\nstatusText\nname: value\n...".
  function pack(status, statusText, responseHeaders, bodyU8) {
    const headerU8 = new TextEncoder().encode(status + "\n" + statusText + "\n" + responseHeaders);
    const out = _malloc(8 + headerU8.length + bodyU8.length);
    const view = new DataView(HEAPU8.buffer, out, 8);
    view.setInt32(0, headerU8.length, true);
    view.setInt32(4, bodyU8.length, true);
    HEAPU8.set(headerU8, out + 8);
    HEAPU8.set(bodyU8, out + 8 + headerU8.length);
    return out;
  }

  try {
    const headers = {};
    if (headerText.length > 0) {
      const parts = headerText.split("\n");
      for (let i = 0; i + 1 < parts.length; i += 2) {
        if (parts[i].length > 0) headers[parts[i]] = parts[i + 1];
      }
    }

    const init = { method, headers };
    if (requestBody.length > 0 && method !== "GET" && method !== "HEAD") init.body = requestBody;

    const response = await fetch(url, init);
    let responseHeaders = "";
    response.headers.forEach((value, key) => {
      responseHeaders += key + ": " + value + "\n";
    });
    const bytes = new Uint8Array(await response.arrayBuffer());
    return pack(String(response.status), String(response.statusText), responseHeaders, bytes);
  } catch (error) {
    const message = error && error.message ? error.message : String(error);
    return pack("0", message, "", new Uint8Array(0));
  }
});

}  // namespace

class BrowserFetchBridge {
 public:
  static gea::host::FetchResponse fetch(const std::string &url, const gea::host::FetchRequestInit &init) {
    gea::host::FetchResponse result{};
    std::string headers = serializeHeaders(init.headers);

    auto *raw = gea_web_fetch_bridge(url.data(), static_cast<int>(url.size()),
                                     init.method.data(), static_cast<int>(init.method.size()),
                                     init.body.data(), static_cast<int>(init.body.size()),
                                     headers.data(), static_cast<int>(headers.size()));

    if (!raw) return result;
    const auto *p = reinterpret_cast<const std::uint8_t *>(raw);
    std::int32_t header_len = 0;
    std::int32_t body_len = 0;
    std::memcpy(&header_len, p, sizeof(header_len));
    std::memcpy(&body_len, p + 4, sizeof(body_len));
    if (header_len < 0) header_len = 0;
    if (body_len < 0) body_len = 0;
    std::string header(reinterpret_cast<const char *>(p + 8), static_cast<std::size_t>(header_len));
    const std::uint8_t *body_ptr = p + 8 + header_len;
    result.body.assign(body_ptr, body_ptr + body_len);
    std::free(raw);

    parseHeaderBlock(header, result);
    result.ok = result.status >= 200.0 && result.status < 300.0;
    return result;
  }

 private:
  static std::string serializeHeaders(const gea::host::FetchHeaderMap &headers) {
    std::string out;
    for (const auto &kv : headers) {
      out += kv.first;
      out += '\n';
      out += kv.second;
      out += '\n';
    }
    return out;
  }

  static void trimTrailingCarriageReturn(std::string &line) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
  }

  static void parseHeaders(const std::string &header_block, gea::host::FetchResponse &result) {
    gea::host::LineReader stream(header_block);
    std::string line;
    while (stream.next(line)) {
      trimTrailingCarriageReturn(line);
      const std::size_t colon = line.find(':');
      if (colon == std::string::npos) continue;

      std::string name = line.substr(0, colon);
      std::string value = line.substr(colon + 1);
      while (!value.empty() && value.front() == ' ') value.erase(value.begin());
      std::transform(name.begin(), name.end(), name.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (!name.empty()) result.headers[name] = value;
    }
  }

  // Parses the text metadata block "status\nstatusText\nname: value\n..."; the
  // raw body is read separately from the length-prefixed binary payload.
  static void parseHeaderBlock(const std::string &header, gea::host::FetchResponse &result) {
    const std::size_t status_end = header.find('\n');
    if (status_end == std::string::npos) {
      result.status = std::strtod(header.c_str(), nullptr);
      return;
    }
    result.status = std::strtod(header.substr(0, status_end).c_str(), nullptr);

    const std::size_t text_end = header.find('\n', status_end + 1);
    if (text_end == std::string::npos) {
      result.status_text = header.substr(status_end + 1);
      trimTrailingCarriageReturn(result.status_text);
      return;
    }
    result.status_text = header.substr(status_end + 1, text_end - status_end - 1);
    trimTrailingCarriageReturn(result.status_text);
    parseHeaders(header.substr(text_end + 1), result);
  }
};

#else

// Test hooks — symbols defined in packages/core/test/fake_esp_http_client.cpp.
// In real non-ESP builds (e.g. the simulator's WASM build) these are weak no-ops.
__attribute__((weak)) void test_record_request(const std::string &, const gea::host::FetchRequestInit &) {}
__attribute__((weak)) gea::host::FetchResponse test_canned_response(const std::string &) {
  return {};
}

#endif

class FetchHost {
 public:
  static gea::host::FetchResponse fetch(const std::string &url) {
    return fetch(url, gea::host::FetchRequestInit{});
  }
  static gea::host::FetchResponse fetch(const std::string &url, const gea::host::FetchRequestInit &init) {
#ifdef __EMSCRIPTEN__
    return BrowserFetchBridge::fetch(url, init);
#else
    test_record_request(url, init);
    return test_canned_response(url);
#endif
  }
};

}  // namespace gea::framework::host

gea::host::FetchResponse gea::host::fetch(const std::string &url) {
  return gea::framework::host::FetchHost::fetch(url, FetchRequestInit{});
}

gea::host::FetchResponse gea::host::fetch(const std::string &url, const FetchRequestInit &init) {
  return gea::framework::host::FetchHost::fetch(url, init);
}

gea::host::FetchResponse gea::host::uploadFile(const std::string &url, const std::string &authorization,
                                               const std::string &contentType, const std::string &prefix,
                                               const std::string &filePath, const std::string &suffix) {
  return uploadFile(url, authorization, contentType, prefix, filePath, suffix, FetchUploadInit{});
}

#ifdef __EMSCRIPTEN__
// The browser has no device files to stream.
gea::host::FetchResponse gea::host::uploadFile(const std::string &, const std::string &,
                                               const std::string &, const std::string &,
                                               const std::string &, const std::string &,
                                               const FetchUploadInit &) {
  return gea::host::FetchResponse{};
}

gea::host::FetchResponse gea::host::downloadFile(const std::string &, const std::string &,
                                                 const std::string &) {
  return gea::host::FetchResponse{};
}
#else
// A desktop host has the memory to hold the file, so both go through the
// ordinary fetch backend; the path is resolved like every other file path. The
// backend sets Host and Content-Length from the URL and the body.
gea::host::FetchResponse gea::host::uploadFile(const std::string &url, const std::string &authorization,
                                               const std::string &contentType, const std::string &prefix,
                                               const std::string &filePath, const std::string &suffix,
                                               const FetchUploadInit &upload) {
  gea::host::FetchResponse result{};
  fetch_upload::Target target;
  std::vector<std::pair<std::string, std::string>> headers;
  if (!fetch_upload::parseUrl(url, target) ||
      !fetch_upload::requestHeaders(authorization, contentType, upload, headers)) {
    result.status = -13;  // same code as a board that refuses the request
    return result;
  }
  std::FILE *file = std::fopen(gea::platform::storage::hostPath(filePath).c_str(), "rb");
  if (!file) {
    result.status = -11;  // same code as a board that cannot open the file
    return result;
  }
  gea::host::FetchRequestInit init;
  init.method = upload.method;
  for (const auto &header : headers) init.headers[header.first] = header.second;
  init.body = prefix;
  char chunk[64 * 1024];
  std::size_t got = 0;
  while ((got = std::fread(chunk, 1, sizeof(chunk), file)) > 0) init.body.append(chunk, got);
  std::fclose(file);
  init.body += suffix;
  return gea::host::fetch(url, init);
}

gea::host::FetchResponse gea::host::downloadFile(const std::string &url, const std::string &authorization,
                                                 const std::string &destPath) {
  gea::host::FetchRequestInit init;
  init.headers["Accept"] = "*/*";
  if (!authorization.empty()) init.headers["Authorization"] = authorization;
  gea::host::FetchResponse result = gea::host::fetch(url, init);
  if (!result.ok) return result;
  gea::host::FetchResponse written = result;
  written.body.clear();
  std::FILE *file = std::fopen(gea::platform::storage::hostPath(destPath).c_str(), "wb");
  const bool saved = file && std::fwrite(result.body.data(), 1, result.body.size(), file) == result.body.size();
  if (file) std::fclose(file);
  if (!saved) written.ok = false;
  return written;
}
#endif

#endif  // ESP_PLATFORM && network capability

namespace gea::host {
namespace {

struct AsyncFetchJob {
  std::string url;
  FetchRequestInit init;
  FetchResponse response;
  bool ready = false;
  // Streaming-upload mode (fetchUploadFileAsync): when is_upload is set, the job
  // runs uploadFile(...) instead of fetch(...), streaming up_path off disk.
  bool is_upload = false;
  std::string up_auth;
  std::string up_ctype;
  std::string up_prefix;
  std::string up_path;
  std::string up_suffix;
  FetchUploadInit up_init;
  // Streaming-download mode (fetchDownloadFileAsync): GET `url` -> `dl_path` on
  // disk, streamed in chunks (never buffered whole in RAM).
  bool is_download = false;
  std::string dl_auth;
  std::string dl_path;
};

std::mutex &asyncFetchMutex() {
  static std::mutex mutex;
  return mutex;
}

std::map<int, std::shared_ptr<AsyncFetchJob>> &asyncFetchJobs() {
  static std::map<int, std::shared_ptr<AsyncFetchJob>> jobs;
  return jobs;
}

int nextAsyncFetchId() {
  static int next = 1;
  return next++;
}

void runAsyncFetchJob(const std::shared_ptr<AsyncFetchJob> &job) {
  FetchResponse response =
      job->is_download ? downloadFile(job->url, job->dl_auth, job->dl_path)
      : job->is_upload ? uploadFile(job->url, job->up_auth, job->up_ctype, job->up_prefix, job->up_path, job->up_suffix,
                                    job->up_init)
                       : fetch(job->url, job->init);
  std::lock_guard<std::mutex> lock(asyncFetchMutex());
  job->response = response;
  job->ready = true;
}

#if defined(ESP_PLATFORM) && !defined(GEA_EMBEDDED_WIFI_DISABLED)
constexpr uint32_t kAsyncFetchStackBytes = 32768;
constexpr UBaseType_t kAsyncFetchQueueDepth = 16;
constexpr int kAsyncFetchWorkers = 2;
constexpr UBaseType_t kAsyncFetchPriority = 5;

// What the workers' TLS can do, for the log line they start with.
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY)
constexpr int kCrossSignedVerify = 1;
#else
constexpr int kCrossSignedVerify = 0;
#endif
#if defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
constexpr int kSessionTickets = 1;
#else
constexpr int kSessionTickets = 0;
#endif

// A small pool of long-lived workers runs the async fetches. A task per request needed a fresh contiguous
// 32 KB stack each time, which a long-running app with fragmented PSRAM eventually cannot find: the
// request then never starts. The workers' stacks are taken once, at the first request, and a second
// worker keeps short requests moving while a long upload or download holds the first.
void asyncFetchWorker(void *raw) {
  auto queue = static_cast<QueueHandle_t>(raw);
  static std::atomic<int> nextWorker{1};
  gea::framework::host::FetchHost::setWorker(nextWorker.fetch_add(1));
  for (;;) {
    std::shared_ptr<AsyncFetchJob> *payload = nullptr;
    if (xQueueReceive(queue, &payload, portMAX_DELAY) != pdTRUE) continue;
    std::unique_ptr<std::shared_ptr<AsyncFetchJob>> holder(payload);
    runAsyncFetchJob(*holder);
    // Drop the job (request body and response), the keep-alive connection and the response buffer
    // between requests, so an idle worker holds no socket and no large buffer. It keeps its handle and
    // the TLS session in it, for the next request to that origin.
    holder.reset();
    gea::framework::host::FetchHost::parkTaskState();
  }
}

// Starts the workers on first use; null while none can be started (the next request tries again).
QueueHandle_t asyncFetchQueue() {
  static std::mutex startMutex;
  static QueueHandle_t queue = nullptr;
  std::lock_guard<std::mutex> lock(startMutex);
  if (queue) return queue;

  QueueHandle_t created = xQueueCreate(kAsyncFetchQueueDepth, sizeof(std::shared_ptr<AsyncFetchJob> *));
  if (!created) return nullptr;

  int started = 0;
  for (int i = 0; i < kAsyncFetchWorkers; ++i) {
    const BaseType_t ok = xTaskCreateWithCaps(asyncFetchWorker, "gea_fetch", kAsyncFetchStackBytes, created,
                                              kAsyncFetchPriority, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok == pdPASS) ++started;
  }
  if (started == 0) {
    vQueueDelete(created);
    return nullptr;
  }
  ESP_LOGI("gea::host::fetch", "fetch workers priority=%u cross_signed=%d tickets=%d",
           static_cast<unsigned>(kAsyncFetchPriority), kCrossSignedVerify, kSessionTickets);

  queue = created;
  return queue;
}
#endif

double spawnAsyncJob(const std::shared_ptr<AsyncFetchJob> &job) {
  int id = 0;
  {
    std::lock_guard<std::mutex> lock(asyncFetchMutex());
    id = nextAsyncFetchId();
    asyncFetchJobs()[id] = job;
  }

#if defined(ESP_PLATFORM) && !defined(GEA_EMBEDDED_WIFI_DISABLED)
  auto *payload = new std::shared_ptr<AsyncFetchJob>(job);
  QueueHandle_t queue = asyncFetchQueue();
  if (!queue || xQueueSend(queue, &payload, 0) != pdTRUE) {
    delete payload;
    std::lock_guard<std::mutex> lock(asyncFetchMutex());
    asyncFetchJobs().erase(id);
    ESP_LOGE("gea::host::fetch", "async fetch not queued (worker missing or queue full); internal largest=%u psram largest=%u",
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
    return 0;
  }
#elif defined(__EMSCRIPTEN__)
  runAsyncFetchJob(job);
#else
  std::thread([job]() {
    runAsyncFetchJob(job);
  }).detach();
#endif

  return static_cast<double>(id);
}

double enqueueAsyncFetch(const std::string &url, const FetchRequestInit &init) {
  auto job = std::make_shared<AsyncFetchJob>();
  job->url = url;
  job->init = init;
  return spawnAsyncJob(job);
}

double enqueueAsyncUpload(const std::string &url, const std::string &authorization,
                          const std::string &contentType, const std::string &prefix,
                          const std::string &filePath, const std::string &suffix,
                          const FetchUploadInit &init) {
  auto job = std::make_shared<AsyncFetchJob>();
  job->is_upload = true;
  job->url = url;
  job->up_auth = authorization;
  job->up_ctype = contentType;
  job->up_prefix = prefix;
  job->up_path = filePath;
  job->up_suffix = suffix;
  job->up_init = init;
  return spawnAsyncJob(job);
}

double enqueueAsyncDownload(const std::string &url, const std::string &authorization,
                            const std::string &destPath) {
  auto job = std::make_shared<AsyncFetchJob>();
  job->is_download = true;
  job->url = url;
  job->dl_auth = authorization;
  job->dl_path = destPath;
  return spawnAsyncJob(job);
}

int fetchId(double id) {
  return static_cast<int>(id);
}

}  // namespace

double fetchAsync(const std::string &url) {
  return fetchAsync(url, FetchRequestInit{});
}

double fetchAsync(const std::string &url, const FetchRequestInit &init) {
  return enqueueAsyncFetch(url, init);
}

double fetchUploadFileAsync(const std::string &url, const std::string &authorization,
                            const std::string &contentType, const std::string &prefix,
                            const std::string &filePath, const std::string &suffix) {
  return enqueueAsyncUpload(url, authorization, contentType, prefix, filePath, suffix, FetchUploadInit{});
}

double fetchUploadFileAsync(const std::string &url, const std::string &authorization,
                            const std::string &contentType, const std::string &prefix,
                            const std::string &filePath, const std::string &suffix,
                            const FetchUploadInit &init) {
  return enqueueAsyncUpload(url, authorization, contentType, prefix, filePath, suffix, init);
}

namespace fetch_upload {
namespace {

bool isToken(const std::string &text) {
  if (text.empty()) return false;
  for (const unsigned char c : text) {
    if (std::isalnum(c)) continue;
    if (std::strchr("!#$%&'*+-.^_`|~", c) && c != 0) continue;
    return false;
  }
  return true;
}

bool isFieldValue(const std::string &text) {
  return text.find_first_of(std::string("\r\n\0", 3)) == std::string::npos;
}

std::string lowered(const std::string &text) {
  std::string out = text;
  for (auto &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

}  // namespace

bool parseUrl(const std::string &url, Target &target) {
  Target parsed;
  std::size_t rest = 0;
  if (lowered(url.substr(0, 8)) == "https://") {
    parsed.tls = true;
    parsed.port = 443;
    rest = 8;
  } else if (lowered(url.substr(0, 7)) == "http://") {
    parsed.tls = false;
    parsed.port = 80;
    rest = 7;
  } else {
    return false;
  }
  const std::size_t pathStart = url.find_first_of("/?#", rest);
  std::string authority = url.substr(rest, pathStart == std::string::npos ? std::string::npos : pathStart - rest);
  // Whitespace and controls would end up in the Host header; '@' ends credentials.
  for (const unsigned char c : authority) {
    if (c <= ' ' || c == 0x7f || c == '@') return false;
  }
  std::string portText;
  if (!authority.empty() && authority.front() == '[') {
    const std::size_t close = authority.find(']');
    if (close == std::string::npos) return false;
    parsed.host = authority.substr(1, close - 1);
    if (close + 1 < authority.size()) {
      if (authority[close + 1] != ':') return false;
      portText = authority.substr(close + 2);
      if (portText.empty()) return false;
    }
  } else {
    const std::size_t colon = authority.rfind(':');
    parsed.host = authority.substr(0, colon);
    if (colon != std::string::npos) {
      portText = authority.substr(colon + 1);
      if (portText.empty()) return false;
    }
  }
  if (parsed.host.empty()) return false;
  if (!portText.empty()) {
    if (portText.size() > 5 || portText.find_first_not_of("0123456789") != std::string::npos) return false;
    parsed.port = std::atoi(portText.c_str());
    if (parsed.port < 1 || parsed.port > 65535) return false;
  }
  if (pathStart == std::string::npos) {
    parsed.path = "/";
  } else {
    // A fragment is never sent.
    const std::size_t fragment = url.find('#', pathStart);
    parsed.path = url.substr(pathStart, fragment == std::string::npos ? std::string::npos : fragment - pathStart);
    if (parsed.path.empty() || parsed.path.front() != '/') parsed.path.insert(parsed.path.begin(), '/');
  }
  if (!isFieldValue(parsed.path) || parsed.path.find(' ') != std::string::npos) return false;
  target = parsed;
  return true;
}

bool requestHeaders(const std::string &authorization, const std::string &contentType, const FetchUploadInit &init,
                    std::vector<std::pair<std::string, std::string>> &headers) {
  if (!isToken(init.method)) return false;
  std::vector<std::pair<std::string, std::string>> list = {{"User-Agent", "gea-embedded/1.0"}, {"Accept", "*/*"}};
  const auto put = [&list](const std::string &name, const std::string &value) {
    const std::string key = lowered(name);
    for (auto &entry : list) {
      if (lowered(entry.first) == key) {
        entry = {name, value};
        return;
      }
    }
    list.emplace_back(name, value);
  };
  if (!authorization.empty()) put("Authorization", authorization);
  if (!contentType.empty()) put("Content-Type", contentType);
  for (const auto &header : init.headers) {
    if (!isToken(header.first) || !isFieldValue(header.second)) return false;
    const std::string key = lowered(header.first);
    if (key == "host" || key == "content-length" || key == "connection" || key == "transfer-encoding") continue;
    put(header.first, header.second);
  }
  if (!isFieldValue(authorization) || !isFieldValue(contentType)) return false;
  headers = std::move(list);
  return true;
}

std::string requestHead(const Target &target, const std::string &authorization, const std::string &contentType,
                        const FetchUploadInit &init, long long contentLength) {
  std::vector<std::pair<std::string, std::string>> headers;
  if (!requestHeaders(authorization, contentType, init, headers)) return {};
  std::string host = target.host.find(':') != std::string::npos ? "[" + target.host + "]" : target.host;
  if (target.port != (target.tls ? 443 : 80)) host += ":" + std::to_string(target.port);
  std::string head = init.method + " " + target.path + " HTTP/1.1\r\nHost: " + host + "\r\n";
  for (const auto &header : headers) head += header.first + ": " + header.second + "\r\n";
  head += "Content-Length: " + std::to_string(contentLength) + "\r\nConnection: close\r\n\r\n";
  return head;
}

}  // namespace fetch_upload

double fetchDownloadFileAsync(const std::string &url, const std::string &authorization,
                              const std::string &destPath) {
  return enqueueAsyncDownload(url, authorization, destPath);
}

bool fetchReady(double id) {
  std::lock_guard<std::mutex> lock(asyncFetchMutex());
  const auto it = asyncFetchJobs().find(fetchId(id));
  return it != asyncFetchJobs().end() && it->second->ready;
}

FetchResponse fetchResult(double id) {
  std::lock_guard<std::mutex> lock(asyncFetchMutex());
  const auto it = asyncFetchJobs().find(fetchId(id));
  return it == asyncFetchJobs().end() ? FetchResponse{} : it->second->response;
}

void fetchRelease(double id) {
  std::lock_guard<std::mutex> lock(asyncFetchMutex());
  asyncFetchJobs().erase(fetchId(id));
}

}  // namespace gea::host
