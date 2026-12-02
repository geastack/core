// SPDX-License-Identifier: Apache-2.0
// Embedded static bundles served through HttpReply.file = "asset://...":
// resolution, SPA fallback, cache/encoding headers, ETag revalidation, and the
// status reason table the ESP transport builds its status line from.
#include "host/http.h"
#include <cassert>
#include <string>

namespace {

const unsigned char kIndex[] = {0x1f, 0x8b, 0x08, 0x00, 0x01};
const unsigned char kScript[] = {0x1f, 0x8b, 0x08, 0x00, 0x02, 0x03};
const unsigned char kIcon[] = {'<', 's', 'v', 'g', '>'};

const gea::host::HttpEmbeddedAsset kAssets[] = {
    {"/index.html", kIndex, sizeof(kIndex), "text/html; charset=utf-8",
     "\"idx1\"", true, false},
    {"/assets/app-1a2b.js", kScript, sizeof(kScript),
     "text/javascript; charset=utf-8", "\"js1\"", true, true},
    {"/icon.svg", kIcon, sizeof(kIcon), "image/svg+xml", nullptr, false,
     false},
};

const gea::host::HttpEmbeddedBundle kBundle{"dash", kAssets, 3, "/index.html"};
const gea::host::HttpEmbeddedBundle kStrict{"strict", kAssets, 3, nullptr};

// Registration from a namespace-scope initializer, as generated tables do.
const bool kRegistered = gea::host::http::register_embedded_bundle(&kBundle);

std::string header(const gea::host::http::EmbeddedAssetResponse &response,
                   const char *name) {
  return std::string(gea::host::http::find_header(response.headers, name));
}

} // namespace

int main() {
  using namespace gea::host::http;
  assert(kRegistered);
  assert(register_embedded_bundle(&kStrict));
  assert(find_embedded_bundle("dash") == &kBundle);
  assert(find_embedded_bundle("nope") == nullptr);

  assert(is_embedded_asset_file("asset://dash/index.html"));
  assert(!is_embedded_asset_file("/sdcard/note_001.wav"));
  assert(!is_embedded_asset_file("asset:/dash"));

  // Root and bare bundle name serve index.html, gzip + no-cache.
  for (const char *file : {"asset://dash/", "asset://dash"}) {
    const auto root = resolve_embedded_asset(file, "");
    assert(root.status == 200);
    assert(root.asset == &kAssets[0]);
    assert(root.contentType == "text/html; charset=utf-8");
    assert(header(root, "content-encoding") == "gzip");
    assert(header(root, "Cache-Control") == "no-cache");
    assert(header(root, "ETag") == "\"idx1\"");
    assert(header(root, "Vary") == "Accept-Encoding");
  }

  // Hashed assets are immutable for a year.
  const auto script = resolve_embedded_asset("asset://dash/assets/app-1a2b.js", "");
  assert(script.status == 200 && script.asset == &kAssets[1]);
  assert(script.asset->size == sizeof(kScript));
  assert(header(script, "Cache-Control") == "public, max-age=31536000, immutable");

  // Uncompressed asset: no Content-Encoding, no ETag.
  const auto icon = resolve_embedded_asset("asset://dash/icon.svg", "");
  assert(icon.status == 200 && icon.contentType == "image/svg+xml");
  assert(header(icon, "Content-Encoding").empty());
  assert(header(icon, "ETag").empty());
  assert(resolve_embedded_asset("asset://dash/icon.svg", "*").status == 200);

  // Client-side routes fall back to index.html; missing files stay 404.
  const auto route = resolve_embedded_asset("asset://dash/settings/wifi", "");
  assert(route.status == 200 && route.asset == &kAssets[0]);
  assert(resolve_embedded_asset("asset://dash/assets/app-old.js", "").status == 404);
  assert(resolve_embedded_asset("asset://dash/favicon.ico", "").status == 404);
  assert(resolve_embedded_asset("asset://strict/apps", "").status == 404);
  assert(resolve_embedded_asset("asset://missing/index.html", "").status == 404);
  assert(resolve_embedded_asset("/not/an/asset", "").status == 404);

  // Revalidation: exact, weak, list and wildcard matches give 304.
  assert(resolve_embedded_asset("asset://dash/", "\"idx1\"").status == 304);
  assert(resolve_embedded_asset("asset://dash/", "W/\"idx1\"").status == 304);
  assert(resolve_embedded_asset("asset://dash/", "\"x\", \"idx1\"").status == 304);
  assert(resolve_embedded_asset("asset://dash/", "*").status == 304);
  const auto stale = resolve_embedded_asset("asset://dash/", "\"idx0\"");
  assert(stale.status == 200 && stale.asset == &kAssets[0]);
  const auto notModified = resolve_embedded_asset("asset://dash/", "\"idx1\"");
  assert(header(notModified, "ETag") == "\"idx1\"");

  // Re-registering a name replaces the table.
  const gea::host::HttpEmbeddedBundle replacement{"dash", kAssets + 2, 1, nullptr};
  register_embedded_bundle(&replacement);
  assert(find_embedded_bundle("dash") == &replacement);
  assert(resolve_embedded_asset("asset://dash/", "").status == 404);
  register_embedded_bundle(&kBundle);

  // Status reasons used for the transport's status line.
  assert(std::string(status_reason(401)) == "Unauthorized");
  assert(std::string(status_reason(409)) == "Conflict");
  assert(std::string(status_reason(429)) == "Too Many Requests");
  assert(std::string(status_reason(202)) == "Accepted");
  assert(std::string(status_reason(304)) == "Not Modified");
  assert(std::string(status_reason(799)).empty());

  // Request header lookup is case-insensitive.
  const std::vector<gea::host::HttpHeader> request{
      {"If-None-Match", "\"idx1\""}, {"authorization", "Bearer t"}};
  assert(find_header(request, "if-none-match") == "\"idx1\"");
  assert(find_header(request, "Authorization") == "Bearer t");
  assert(find_header(request, "Cookie").empty());
  return 0;
}
