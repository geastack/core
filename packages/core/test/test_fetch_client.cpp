// SPDX-License-Identifier: Apache-2.0
// fetch on ESP32 keeps one esp_http_client handle per task, for its connection
// and its TLS session. These run fetch.cpp's ESP32 path against a stand-in
// client that keeps a request's state the way ESP-IDF's does
// (fake_idf_http_client.cpp) and check the bytes on the wire: a request on a
// kept handle is the one a new handle sends, whatever the handle sent before,
// and the connection and the session are still reused.
#include "fake_idf_http.h"
#include "host/fetch.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using fake_idf::Request;
using fake_idf::Response;
using gea::host::FetchRequestInit;
using gea::host::FetchResponse;

namespace {

int g_failures = 0;

void check(bool ok, const std::string &what, const std::string &detail = {}) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what.c_str());
  if (ok) return;
  ++g_failures;
  if (!detail.empty()) std::printf("%s\n", detail.c_str());
}

struct Call {
  std::string url;
  std::string method = "GET";
  gea::host::FetchHeaderMap headers = {};
  std::string body = {};
  int timeout_ms = 0;
};

FetchRequestInit initOf(const Call &call) {
  FetchRequestInit init;
  init.method = call.method;
  init.headers = call.headers;
  init.body = call.body;
  init.timeout_ms = call.timeout_ms;
  return init;
}

// The init, and with it the body, is gone when this returns, as the caller's is.
FetchResponse run(const Call &call) { return gea::host::fetch(call.url, initOf(call)); }

// The next request starts on a new handle: one to another origin drops it.
void newHandle() {
  run({"http://elsewhere.example/"});
  fake_idf::takeRequests();
}

std::string wires(const std::vector<Request> &requests) {
  std::string text;
  for (const auto &request : requests) {
    text += "--- timeout " + std::to_string(request.timeout_ms) + " ms\n" + request.raw + "\n";
  }
  return text;
}

// `next` after `before` on one handle and one connection sends what `next`
// sends on a new handle, request for request (its redirects included).
void sameAsOnNewHandle(const std::string &name, const std::vector<Call> &before, const Call &next) {
  newHandle();
  run(next);
  const std::vector<Request> expected = fake_idf::takeRequests();

  newHandle();
  for (const auto &call : before) run(call);
  const std::vector<Request> earlier = fake_idf::takeRequests();
  run(next);
  const std::vector<Request> sent = fake_idf::takeRequests();

  check(wires(sent) == wires(expected), name, "expected\n" + wires(expected) + "sent\n" + wires(sent));
  check(!sent.empty() && !earlier.empty() && sent.front().client == earlier.back().client &&
            sent.front().connection == earlier.back().connection,
        name + ": on the kept connection");
}

const std::string kApi = "https://api.example.com";

const Call kSecretPost = {kApi + "/login",
                          "POST",
                          {{"Authorization", "Bearer first"}, {"Content-Type", "application/json"}, {"X-Trace", "7"}},
                          "{\"password\":\"secret\"}"};

void requestsStartClean() {
  std::puts("a request after another on one handle:");
  sameAsOnNewHandle("GET after a POST with headers", {kSecretPost}, {kApi + "/notes"});
  sameAsOnNewHandle("DELETE after a POST with headers", {kSecretPost}, {kApi + "/notes/1", "DELETE"});
  sameAsOnNewHandle("empty POST after a POST without a Content-Type", {{kApi + "/form", "POST", {}, "a=1"}},
                    {kApi + "/ping", "POST"});
  sameAsOnNewHandle("POST after a longer POST", {kSecretPost}, {kApi + "/form", "POST", {}, "b"});
  sameAsOnNewHandle("GET after its own headers in other letters",
                    {{kApi + "/a", "GET", {{"AUTHORIZATION", "Bearer first"}, {"accept", "text/plain"}}}},
                    {kApi + "/b", "GET", {{"Accept", "application/json"}}});
  sameAsOnNewHandle("GET after a request that set Host and User-Agent",
                    {{kApi + "/a", "GET", {{"Host", "tenant.example.com"}, {"User-Agent", "custom/2"}}}},
                    {kApi + "/b"});
  sameAsOnNewHandle("GET on a port of its own after one that set Host",
                    {{"http://192.0.2.10:8787/a", "GET", {{"host", "tenant.example.com"}}}},
                    {"http://192.0.2.10:8787/b"});
  sameAsOnNewHandle("GET after a header name with spaces around it",
                    {{kApi + "/a", "GET", {{" X-Trace ", "7"}}}}, {kApi + "/b"});
  sameAsOnNewHandle("HEAD after a POST with headers", {kSecretPost}, {kApi + "/notes", "HEAD"});
  sameAsOnNewHandle("GET after a request with a short timeout", {{kApi + "/a", "GET", {}, "", 1500}}, {kApi + "/b"});
  sameAsOnNewHandle("GET after a query", {{kApi + "/a?token=1"}}, {kApi + "/a"});
  sameAsOnNewHandle("three requests on", {kSecretPost, {kApi + "/a"}, kSecretPost}, {kApi + "/notes"});
}

// The client answers a challenge with an Authorization header it writes itself,
// from the credentials it keeps out of a URL.
void urlCredentials() {
  std::puts("credentials in a URL:");
  fake_idf::basic_auth = true;
  fake_idf::server = [](const Request &request) {
    if (request.raw.find("GET /private") == 0 && request.raw.find("Authorization:") == std::string::npos) {
      return Response{401, {{"WWW-Authenticate", "Basic realm=\"r\""}}};
    }
    return Response{};
  };
  newHandle();
  check(run({"https://user:pw@api.example.com/private"}).status == 200, "a request with credentials signs in");
  const std::vector<Request> signedIn = fake_idf::takeRequests();
  check(signedIn.size() == 2 && signedIn.back().raw.find("Authorization: Basic dXNlcjpwdw==") != std::string::npos,
        "with the client's own Authorization");
  sameAsOnNewHandle("GET without credentials after one with them", {{"https://user:pw@api.example.com/private"}},
                    {kApi + "/notes"});
  sameAsOnNewHandle("GET with only a user after one with a password", {{"https://user:pw@api.example.com/private"}},
                    {"https://other@api.example.com/private"});
  fake_idf::server = nullptr;
  fake_idf::basic_auth = false;
}

void redirects() {
  std::puts("redirects:");
  fake_idf::server = [](const Request &request) {
    if (request.raw.find(" /old ") != std::string::npos) return Response{307, {{"Location", "/new"}}};
    return Response{};
  };
  Call post = kSecretPost;
  post.url = kApi + "/old";
  newHandle();
  run(post);
  const std::vector<Request> sent = fake_idf::takeRequests();
  check(sent.size() == 2 && sent[1].raw.find("POST /new ") == 0 &&
            sent[1].raw.substr(sent[1].raw.find("\r\n")) == sent[0].raw.substr(sent[0].raw.find("\r\n")) &&
            sent[1].connection == sent[0].connection,
        "one to the same origin takes the method, headers and body along", wires(sent));
  sameAsOnNewHandle("GET after a redirected POST", {post}, {kApi + "/notes"});
  sameAsOnNewHandle("redirected GET after a POST", {kSecretPost}, {kApi + "/old"});
  fake_idf::server = nullptr;
}

// The client counts 401 challenges and redirects in one number, and past its
// limit fails every answer that is not a success.
void refusals() {
  std::puts("after refused requests:");
  fake_idf::server = [](const Request &request) {
    if (request.raw.find(" /private ") != std::string::npos) {
      return Response{401, {{"WWW-Authenticate", "Bearer"}}, "no"};
    }
    if (request.raw.find(" /old ") != std::string::npos) return Response{302, {{"Location", "/new"}}};
    Response response{404, {}, "not here"};
    response.body_later = true;
    if (request.raw.find(" /missing ") != std::string::npos) return response;
    return Response{200, {}, "yes"};
  };
  newHandle();
  for (int i = 0; i < 12; ++i) run({kApi + "/private"});
  const FetchResponse missing = run({kApi + "/missing"});
  check(missing.status == 404 && missing.text() == "not here", "a 404 keeps its body");
  for (int i = 0; i < 12; ++i) run({kApi + "/private"});
  const FetchResponse moved = run({kApi + "/old"});
  check(moved.status == 200 && moved.text() == "yes", "a redirect is followed");
  fake_idf::server = nullptr;
}

// The client's status code stays the last answer's until it reads the next one.
void noAnswer() {
  std::puts("a request without an answer, after one answered with an error:");
  bool broken = false;
  fake_idf::server = [&broken](const Request &request) {
    Response response;
    response.status = request.raw.find(" /missing ") != std::string::npos ? 404 : 200;
    response.reset = broken;
    broken = false;
    return response;
  };
  newHandle();
  check(run({kApi + "/missing"}).status == 404, "the error is reported");
  broken = true;
  check(run({kApi + "/notes"}).status == 200, "a kept connection that breaks while writing is replaced");
  check(run({kApi + "/missing"}).status == 404, "the error is reported again");
  fake_idf::advance(9 * 1000 * 1000);
  fake_idf::reachable = false;
  const FetchResponse response = run({kApi + "/notes"});
  check(response.status == 0 && !response.ok, "a connect that fails is no answer",
        "status " + std::to_string(response.status));
  fake_idf::reachable = true;
  check(run({kApi + "/notes"}).status == 200, "and the next request is answered");
  fake_idf::server = nullptr;
  fake_idf::takeRequests();
}

void refusedUrl() {
  std::puts("a URL the client cannot parse:");
  newHandle();
  run(kSecretPost);
  fake_idf::takeRequests();
  Call broken = kSecretPost;
  broken.url = kApi + "/a b";
  const FetchResponse response = run(broken);
  const std::vector<Request> sent = fake_idf::takeRequests();
  check(response.status == 0 && !response.ok, "fails the request");
  check(sent.empty(), "and sends nothing", wires(sent));
  sameAsOnNewHandle("GET after it", {kSecretPost, broken, kSecretPost}, {kApi + "/notes"});
}

void staleConnection() {
  std::puts("a kept connection the server closed:");
  int drops = 0;
  fake_idf::server = [&drops](const Request &) {
    Response response;
    response.dropped = drops > 0 && drops-- > 0;
    return response;
  };
  newHandle();
  run({kApi + "/notes"});
  fake_idf::takeRequests();
  drops = 1;
  check(run(kSecretPost).status == 200, "the request is sent again");
  const std::vector<Request> sent = fake_idf::takeRequests();
  check(sent.size() == 2 && sent[0].raw == sent[1].raw, "as it was", wires(sent));
  check(sent.size() == 2 && sent[0].client == sent[1].client && sent[0].connection != sent[1].connection &&
            sent[1].offered_session,
        "on a new connection that offers the saved session");
  run({kApi + "/notes"});
  const std::vector<Request> after = fake_idf::takeRequests();
  check(after.size() == 1 && after[0].raw.find("secret") == std::string::npos &&
            after[0].raw.find("Bearer") == std::string::npos,
        "the next request is clean", wires(after));
  fake_idf::server = nullptr;
}

void idleConnection() {
  std::puts("a connection idle past the reuse window:");
  newHandle();
  run(kSecretPost);
  const Request first = fake_idf::takeRequests().back();
  fake_idf::advance(9 * 1000 * 1000);
  run({kApi + "/notes"});
  const Request second = fake_idf::takeRequests().back();
  check(second.client == first.client && second.connection != first.connection && second.offered_session,
        "is replaced by one that offers the saved session");
  check(second.raw.find("secret") == std::string::npos && second.raw.find("Bearer") == std::string::npos,
        "with a clean request", second.raw);
}

FetchResponse runAsync(const Call &call) {
  const double id = gea::host::fetchAsync(call.url, initOf(call));
  while (!gea::host::fetchReady(id)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  const FetchResponse response = gea::host::fetchResult(id);
  gea::host::fetchRelease(id);
  return response;
}

// One worker, so both jobs run on it: the first job and its body are freed
// before the second starts.
void asyncJobs() {
  std::puts("fetchAsync jobs on one worker:");
  fake_idf::tasks_available = 1;
  Call post = kSecretPost;
  post.body = std::string(4096, 's');
  runAsync(post);
  const Request first = fake_idf::takeRequests().back();
  check(fake_idf::handlesHoldingBody() == 0, "the parked handle no longer points at the body");
  runAsync({kApi + "/notes"});
  const Request second = fake_idf::takeRequests().back();
  check(second.raw == "GET /notes HTTP/1.1\r\nUser-Agent: gea-embedded/1.0\r\nHost: api.example.com\r\n\r\n",
        "GET after a POST sends its own request only", second.raw);
  check(second.client == first.client && second.connection != first.connection && second.offered_session,
        "on a new connection that offers the saved session");
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  requestsStartClean();
  urlCredentials();
  redirects();
  refusals();
  noAnswer();
  refusedUrl();
  staleConnection();
  idleConnection();
  run({"http://elsewhere.example/"});
  asyncJobs();
  std::printf("fetch client %s\n", g_failures ? "FAILED" : "OK");
  return g_failures ? 1 : 0;
}
