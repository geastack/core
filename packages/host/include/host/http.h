// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// A lightweight device-hosted HTTP server, modeled after Node's `http` package:
// `http.createServer(handler)` returns a server; the handler is called once per
// request and RETURNS a plain reply record `{ status, contentType, body, file,
// download }`. The compiler adapts its typed callable directly at the native
// boundary and invokes it on the FRAME task (drained by
// `runRequests()` from the app frame loop), so app logic stays in TypeScript.
//
// The reply is data, never a live object: there is no `res` with mutating
// methods. A reply that sets `file` streams that path straight off disk on the
// server worker task, so large recordings (tens of MB of WAV) are sent without
// ever materializing in JS or the frame task.

namespace gea::host {

using NativeHttpServerHandle = std::uint32_t;

struct HttpHeader {
  std::string name;
  std::string value;
};

// Reject malformed fields before crossing into an HTTP transport.
inline bool validHttpHeader(const HttpHeader &header) {
  if (header.name.empty())
    return false;
  for (unsigned char ch : header.name) {
    if (!(ch >= 'a' && ch <= 'z') && !(ch >= 'A' && ch <= 'Z') &&
        !(ch >= '0' && ch <= '9') &&
        std::string_view("!#$%&'*+-.^_`|~").find(ch) == std::string_view::npos)
      return false;
  }
  return header.value.find_first_of("\r\n") == std::string::npos &&
         header.value.find('\0') == std::string::npos;
}

inline std::vector<HttpHeader> parseHttpHeaders(std::string_view raw) {
  std::vector<HttpHeader> headers;
  std::size_t begin = 0;
  while (begin < raw.size()) {
    auto end = raw.find_first_of(std::string_view("\r\n\0", 3), begin);
    if (end == std::string_view::npos)
      end = raw.size();
    const auto line = raw.substr(begin, end - begin);
    const auto colon = line.find(':');
    if (colon != std::string_view::npos) {
      auto value = line.substr(colon + 1);
      while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1);
      while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
        value.remove_suffix(1);
      HttpHeader header{std::string(line.substr(0, colon)), std::string(value)};
      if (validHttpHeader(header))
        headers.push_back(std::move(header));
    }
    begin = end + 1;
  }
  return headers;
}

// The request a handler sees (built natively from the incoming HTTP request).
struct HttpRequest {
  std::string method; // "GET", "POST", ...
  std::string path;   // request path, query stripped (e.g. "/note_003.wav")
  std::string query;  // raw query string after '?' (e.g. "tag=Idea"), or ""
  std::vector<std::uint8_t> body;
  std::vector<HttpHeader> headers;
};

// What a handler returns. Either an inline `body`, or a `file` path to stream
// from disk (or "asset://<bundle>/<path>" for a compiled-in bundle, see
// HttpEmbeddedBundle below). `download` (when set) turns the response into an
// attachment. `headers` apply to body, file and embedded replies alike.
struct HttpReply {
  int status = 200;
  std::string contentType = "text/plain";
  std::string body;
  std::string file;
  std::string download;
  std::vector<HttpHeader> headers;
};

// One file of a compiled-in static bundle (a web dashboard served by the
// device). The bytes live in flash `.rodata` and are sent straight from there
// on the server worker task: nothing is copied into JS, the frame task or the
// heap. Tables of these are emitted by a build step (see
// examples/apps/notification-center/relay/web/scripts/emit-device-assets.mjs).
struct HttpEmbeddedAsset {
  const char *path;        // request path, e.g. "/index.html", "/assets/app-1a2b.js"
  const unsigned char *data;
  std::size_t size;
  const char *contentType; // e.g. "text/javascript; charset=utf-8"
  const char *etag;        // strong validator INCLUDING quotes, or nullptr
  bool gzip;               // bytes are gzip: send `Content-Encoding: gzip`
  bool immutable;          // content-hashed name: cache for a year
};

struct HttpEmbeddedBundle {
  const char *name; // addressed as "asset://<name>/<path>" in HttpReply.file
  const HttpEmbeddedAsset *assets;
  std::size_t count;
  // Served (200) for a path that is not in the bundle and does not look like a
  // file (its last segment has no '.'), so client-side routes reload; nullptr
  // makes every miss a 404.
  const char *fallback;
};

namespace http {

// `HttpReply.file` values starting with this scheme are served from a
// registered HttpEmbeddedBundle instead of the filesystem:
//   { file: "asset://relay-dashboard" + req.path }
// The bundle decides Content-Type, Content-Encoding, Cache-Control and ETag,
// and answers a matching If-None-Match with 304.
inline constexpr std::string_view kEmbeddedAssetScheme = "asset://";

inline bool is_embedded_asset_file(std::string_view file) {
  return file.substr(0, kEmbeddedAssetScheme.size()) == kEmbeddedAssetScheme;
}

// Registers a bundle under its name (a later registration of the same name
// replaces the earlier one). Returns true so a generated table can register
// itself from a namespace-scope initializer.
bool register_embedded_bundle(const HttpEmbeddedBundle *bundle);
const HttpEmbeddedBundle *find_embedded_bundle(std::string_view name);

// The transport-independent answer for an embedded-asset reply.
struct EmbeddedAssetResponse {
  int status = 404;                         // 200, 304 or 404
  const HttpEmbeddedAsset *asset = nullptr; // set for 200 and 304
  std::vector<HttpHeader> headers;          // Content-Encoding, Cache-Control, ETag, Vary
  std::string contentType = "text/plain";
};

// Resolves "asset://<bundle>/<path>" against the registered bundles. `path`
// "" or "/" maps to "/index.html". `ifNoneMatch` is the request header value
// ("" when absent).
EmbeddedAssetResponse resolve_embedded_asset(std::string_view file,
                                             std::string_view ifNoneMatch);

// Case-insensitive request header lookup ("" when absent).
inline std::string_view find_header(const std::vector<HttpHeader> &headers,
                                    std::string_view name) {
  for (const auto &header : headers) {
    if (header.name.size() != name.size())
      continue;
    bool same = true;
    for (std::size_t i = 0; i < name.size() && same; ++i) {
      char a = header.name[i], b = name[i];
      if (a >= 'A' && a <= 'Z')
        a = static_cast<char>(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z')
        b = static_cast<char>(b - 'A' + 'a');
      same = a == b;
    }
    if (same)
      return header.value;
  }
  return {};
}

// Reason phrase for a status code ("OK", "Not Found", ...; "" if unknown).
const char *status_reason(int status);

// Handler signature on the native side. Runs on the frame task. Pure value
// types in the signature (no gea_cpp_value), so this file's non-generated TUs
// can store and call it without the dynamic-value runtime.
using RequestHandler = std::function<HttpReply(const HttpRequest &)>;

// Registers a handler, allocates a server handle, returns it. Defined in
// http.cpp; called by create_server() below.
NativeHttpServerHandle register_handler(RequestHandler handler);
void unregister_handler(NativeHttpServerHandle handle);

std::unordered_map<NativeHttpServerHandle, RequestHandler> &handlerTable();

// Frame-loop pump: drains requests posted by the server worker, runs each
// handler on the frame task, fills the reply, and releases the waiting worker.
void runRequests();

// Platform transport (esp_http_server on device; weak no-ops elsewhere).
bool platform_listen(NativeHttpServerHandle handle, int port);
void platform_close(NativeHttpServerHandle handle);

// Stop + unregister a server by its handle. Lets an app persist just the
// numeric handle (a plain double cell — no boxing) instead of the HttpServer
// object across module scope. Handle 0 is a no-op.
inline void close_server(double handle) {
  const NativeHttpServerHandle h = static_cast<NativeHttpServerHandle>(handle);
  if (h == 0)
    return;
  platform_close(h);
  unregister_handler(h);
}

// Test seam (non-ESP): dispatch a request synchronously through the registered
// handler and return its reply, without any sockets.
HttpReply test_dispatch(NativeHttpServerHandle handle,
                        const std::string &method, const std::string &path,
                        const std::string &query);

#ifdef GEA_CPP_VALUE_AVAILABLE
// Builds a native RequestHandler that marshals the request into a JS record,
// invokes the boxed JS callable, and reads back the reply record. Instantiated
// only in generated TUs (where gea_cpp_value exists), matching the WebSocket
// callback lowering.
inline NativeHttpServerHandle create_server(gea_cpp_value handler) {
  if (handler.kind != gea_cpp_value::kind_t::callable || !handler.callable) {
    return register_handler(nullptr);
  }
  auto callable = handler.callable;
  RequestHandler native = [callable](const HttpRequest &req) -> HttpReply {
    gea_cpp_value request;
    request.kind = gea_cpp_value::kind_t::record;
    request.entries =
        std::make_shared<std::vector<std::pair<std::string, gea_cpp_value>>>();
    request.record_set_literal("method", gea_cpp_value(req.method));
    request.record_set_literal("path", gea_cpp_value(req.path));
    request.record_set_literal(
        "url", gea_cpp_value(req.query.empty() ? req.path
                                               : req.path + "?" + req.query));
    request.record_set_literal("query", gea_cpp_value(req.query));

    const gea_cpp_value result =
        (*callable)(std::vector<gea_cpp_value>{request});

    HttpReply reply;
    if (result.kind != gea_cpp_value::kind_t::record) {
      // A handler that returns nothing useful => 404.
      reply.status = 404;
      reply.contentType = "text/plain";
      reply.body = "Not found";
      return reply;
    }

    const gea_cpp_value status = result.record_get_literal("status");
    if (status.kind == gea_cpp_value::kind_t::number && status.number > 0) {
      reply.status = static_cast<int>(status.number);
    }
    const gea_cpp_value contentType = result.record_get_literal("contentType");
    if (contentType.kind == gea_cpp_value::kind_t::string &&
        !contentType.text.empty()) {
      reply.contentType = contentType.text;
    }
    const gea_cpp_value file = result.record_get_literal("file");
    if (file.kind == gea_cpp_value::kind_t::string && !file.text.empty()) {
      reply.file = file.text;
    }
    const gea_cpp_value download = result.record_get_literal("download");
    if (download.kind == gea_cpp_value::kind_t::string &&
        !download.text.empty()) {
      reply.download = download.text;
    }
    const gea_cpp_value body = result.record_get_literal("body");
    if (body.kind == gea_cpp_value::kind_t::string) {
      reply.body = body.text;
    }
    return reply;
  };
  return register_handler(std::move(native));
}
#endif // GEA_CPP_VALUE_AVAILABLE

} // namespace http

// A server handle. `createServer()` lowers to `http::create_server(...)`, whose
// double return is wrapped back into this by the plugin's nativeTypes mapping,
// so `server.listen(...)` / `server.close()` lower to direct native calls.
class HttpServer {
public:
  NativeHttpServerHandle nativeHandle = 0;

  constexpr HttpServer() = default;
  explicit HttpServer(NativeHttpServerHandle h) : nativeHandle(h) {}
  explicit HttpServer(double h)
      : nativeHandle(static_cast<NativeHttpServerHandle>(h)) {}

  constexpr operator double() const {
    return static_cast<double>(nativeHandle);
  }

  // Numeric handle, so apps can persist it as a plain number and close later
  // via `http.close(handle)` without storing (and boxing) the object.
  double id() const { return static_cast<double>(nativeHandle); }
  bool listen(double port) const {
    return http::platform_listen(nativeHandle, static_cast<int>(port));
  }
  void close() const {
    http::platform_close(nativeHandle);
    http::unregister_handler(nativeHandle);
  }
};

} // namespace gea::host
