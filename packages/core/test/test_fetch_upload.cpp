// SPDX-License-Identifier: Apache-2.0
// fetchUploadFileAsync's request: any method and extra headers, http or https
// on any port, an exact Content-Length, and the init an app's record lowers
// to. The desktop upload is checked through the fetch backend's test hooks.
#include "host/fetch.h"

#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
std::string root;
std::string lastUrl;
gea::host::FetchRequestInit lastInit;
}  // namespace

namespace gea::platform::storage {
std::string hostPath(const std::string &path) { return root + path; }
}  // namespace gea::platform::storage

// The desktop fetch backend's test hooks (weak in host/fetch.cpp).
namespace gea::framework::host {
void test_record_request(const std::string &url, const gea::host::FetchRequestInit &init) {
  lastUrl = url;
  lastInit = init;
}

gea::host::FetchResponse test_canned_response(const std::string &) {
  gea::host::FetchResponse response;
  response.ok = true;
  response.status = 200;
  return response;
}
}  // namespace gea::framework::host

using gea::host::FetchUploadInit;
namespace upload = gea::host::fetch_upload;

namespace {

// The layers geatsc carries an app's `{ method, headers }` in.
template <typename T>
struct Optional {
  bool present = false;
  T item{};
  bool has_value() const { return present; }
  const T &operator*() const { return item; }
};

template <typename T>
struct Ref {
  const T *pointer = nullptr;
  const T *get() const { return pointer; }
  const T &operator*() const { return *pointer; }
};

using Table = std::vector<std::pair<std::string, std::string>>;

struct Record {
  Optional<std::string> method;
  Optional<Ref<Table>> headers;
};

struct MethodOnly {
  Optional<std::string> method;
};

void urls() {
  upload::Target target;
  assert(upload::parseUrl("https://bucket.example.com/a/b?X-Amz-Signature=x%2Fy&n=1#frag", target));
  assert(target.tls && target.port == 443 && target.host == "bucket.example.com");
  assert(target.path == "/a/b?X-Amz-Signature=x%2Fy&n=1");
  assert(upload::parseUrl("http://192.0.2.10:8812/objects/7", target));
  assert(!target.tls && target.port == 8812 && target.host == "192.0.2.10" && target.path == "/objects/7");
  assert(upload::parseUrl("HTTP://host", target) && target.port == 80 && target.path == "/");
  assert(upload::parseUrl("http://host?q=1", target) && target.path == "/?q=1");
  assert(upload::parseUrl("https://[::1]:9443/x", target) && target.host == "::1" && target.port == 9443);
  assert(!upload::parseUrl("ftp://host/x", target));
  assert(!upload::parseUrl("https:///x", target));
  assert(!upload::parseUrl("http://host:0/x", target));
  assert(!upload::parseUrl("http://host:65536/x", target));
  assert(!upload::parseUrl("http://host:/x", target));
  assert(!upload::parseUrl("http://host:8a/x", target));
  assert(!upload::parseUrl("http://user:pass@host/x", target));
  assert(!upload::parseUrl("http://host/a b", target));
  std::puts("upload URLs OK");
}

void heads() {
  upload::Target target;
  assert(upload::parseUrl("http://192.0.2.10:8812/objects/7?sig=1", target));
  FetchUploadInit init;
  init.method = "PUT";
  init.headers["x-example-test"] = "part-7";
  init.headers["content-length"] = "999";       // the upload's own
  init.headers["Host"] = "elsewhere";            // the upload's own
  init.headers["accept"] = "application/json";   // replaces the default
  const auto head = upload::requestHead(target, "", "application/octet-stream", init, 1966560);
  assert(head ==
         "PUT /objects/7?sig=1 HTTP/1.1\r\n"
         "Host: 192.0.2.10:8812\r\n"
         "User-Agent: gea-embedded/1.0\r\n"
         "accept: application/json\r\n"
         "Content-Type: application/octet-stream\r\n"
         "x-example-test: part-7\r\n"
         "Content-Length: 1966560\r\n"
         "Connection: close\r\n\r\n");

  // The defaults: POST, Authorization and Content-Type from their arguments, no port on 443.
  assert(upload::parseUrl("https://api.example.com/v1/notes", target));
  const auto post = upload::requestHead(target, "Bearer t", "multipart/form-data; boundary=b", FetchUploadInit{}, 12);
  assert(post ==
         "POST /v1/notes HTTP/1.1\r\n"
         "Host: api.example.com\r\n"
         "User-Agent: gea-embedded/1.0\r\n"
         "Accept: */*\r\n"
         "Authorization: Bearer t\r\n"
         "Content-Type: multipart/form-data; boundary=b\r\n"
         "Content-Length: 12\r\n"
         "Connection: close\r\n\r\n");

  // An init header wins over the argument of the same name.
  FetchUploadInit typed;
  typed.headers["CONTENT-TYPE"] = "audio/wav";
  std::vector<std::pair<std::string, std::string>> headers;
  assert(upload::requestHeaders("", "application/octet-stream", typed, headers));
  assert(headers.size() == 3 && headers[2].first == "CONTENT-TYPE" && headers[2].second == "audio/wav");

  // Nothing that could split the request is sent.
  FetchUploadInit bad;
  bad.headers["x-a"] = "1\r\nx-b: 2";
  assert(upload::requestHead(target, "", "", bad, 1).empty());
  bad = {};
  bad.headers["x a"] = "1";
  assert(upload::requestHead(target, "", "", bad, 1).empty());
  bad = {};
  bad.method = "PUT /x";
  assert(upload::requestHead(target, "", "", bad, 1).empty());
  bad = {};
  bad.method = "";
  assert(upload::requestHead(target, "", "", bad, 1).empty());
  assert(upload::requestHead(target, "Bearer\r\nx: y", "", FetchUploadInit{}, 1).empty());
  std::puts("upload request heads OK");
}

void records() {
  const Table table = {{"x-example-test", "part-7"}, {"Content-Type", "application/octet-stream"}};
  Record record;
  record.method = {true, "PUT"};
  record.headers = {true, Ref<Table>{&table}};
  const auto init = upload::initFrom(Ref<Record>{&record});
  assert(init.method == "PUT" && init.headers.size() == 2 && init.headers.at("x-example-test") == "part-7");

  // Absent layers keep the defaults.
  assert(upload::initFrom(Optional<Ref<Record>>{}).method == "POST");
  assert(upload::initFrom(Ref<Record>{}).headers.empty());
  Record empty;
  assert(upload::initFrom(empty).method == "POST");
  MethodOnly methodOnly;
  methodOnly.method = {true, "PATCH"};
  assert(upload::initFrom(methodOnly).method == "PATCH");
  std::puts("upload init from an app's record OK");
}

void desktopUpload() {
  const std::string path = "/upload-test.bin";
  std::FILE *file = std::fopen((root + path).c_str(), "wb");
  assert(file);
  std::string content;
  for (int i = 0; i < 70000; ++i) content.push_back(static_cast<char>((i * 13) & 255));
  std::fwrite(content.data(), 1, content.size(), file);
  std::fclose(file);

  FetchUploadInit init;
  init.method = "PUT";
  init.headers["x-example-test"] = "part-7";
  auto response = gea::host::uploadFile("http://192.0.2.10:8812/objects/7", "", "application/octet-stream", "",
                                        path, "", init);
  assert(response.ok && lastUrl == "http://192.0.2.10:8812/objects/7");
  assert(lastInit.method == "PUT" && lastInit.body == content);
  assert(lastInit.headers.at("x-example-test") == "part-7");
  assert(lastInit.headers.at("Content-Type") == "application/octet-stream");
  assert(lastInit.headers.count("Host") == 0 && lastInit.headers.count("Content-Length") == 0);

  // The six-argument form is still a POST of prefix, file and suffix.
  response = gea::host::uploadFile("https://api.example.com/v1/notes", "Bearer t", "multipart/form-data", "<", path, ">");
  assert(response.ok && lastInit.method == "POST" && lastInit.body == "<" + content + ">");
  assert(lastInit.headers.at("Authorization") == "Bearer t");

  // A request it refuses never reaches the backend.
  lastUrl.clear();
  FetchUploadInit bad;
  bad.headers["x-a"] = "1\n";
  response = gea::host::uploadFile("http://host/x", "", "", "", path, "", bad);
  assert(!response.ok && response.status == -13 && lastUrl.empty());

  // Nor does a URL with whitespace or a control character in its host or port.
  const std::string damaged[] = {
      "http://ho\rst/x",
      "http://ho\nst/x",
      std::string("http://ho") + '\0' + "st/x",
      "http://ho st/x",
      "http://ho\tst/x",
      "http://ho\x7Fst/x",
      "http://192.0.2.10\r\nx-a: b:80/x",
      "http://[::1\r\nx-a: b]:8812/x",
      "http://[::1]\r\n:8812/x",
      "http://host:80\r\n/x",
  };
  for (const auto &url : damaged) {
    response = gea::host::uploadFile(url, "", "", "", path, "", init);
    assert(!response.ok && response.status == -13 && lastUrl.empty());
  }

  response = gea::host::uploadFile("http://host/x", "", "", "", "/missing.bin", "", init);
  assert(!response.ok && response.status == -11);
  std::remove((root + path).c_str());
  std::puts("desktop upload OK");
}

}  // namespace

int main(int argc, char **argv) {
  root = argc > 1 ? argv[1] : ".";
  urls();
  heads();
  records();
  desktopUpload();
  std::puts("fetch upload OK");
  return 0;
}
