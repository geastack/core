#pragma once
// What a test controls and sees of fake_idf_http_client.cpp: the server that
// answers, the bytes each request put on the wire and the connection it used,
// the clock, and the number of tasks that can start.
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fake_idf {

struct Request {
  int client = 0;      // the esp_http_client handle, numbered from 1
  int connection = 0;  // the TCP connection, numbered from 1
  bool offered_session = false;  // the connection was opened with a saved TLS session
  int timeout_ms = 0;
  std::string raw;     // request line, headers, blank line and body
};

struct Response {
  int status = 200;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  bool body_later = false;  // the body arrives after the headers, not with them
  bool dropped = false;  // the server closes the connection without answering
  bool reset = false;    // the connection breaks while the request is written
};

// Answers every request; null answers 200 with an empty body.
extern std::function<Response(const Request &)> server;

// Whether a connect succeeds.
extern bool reachable;

// Every request sent since the last call, oldest first.
std::vector<Request> takeRequests();

// CONFIG_ESP_HTTP_CLIENT_ENABLE_BASIC_AUTH.
extern bool basic_auth;

// Moves the esp_timer clock on.
void advance(std::int64_t us);

// How many more tasks xTaskCreateWithCaps() starts before it fails.
extern int tasks_available;

// Handles that exist and still point at a request body.
int handlesHoldingBody();

}  // namespace fake_idf
