// SPDX-License-Identifier: Apache-2.0
// fetch's TLS session resumption, the parts a desktop can check: the upload's
// session cache (one entry per host:port, handed to one connection at a time,
// the oldest freed when a new host needs room), the origin two URLs must share
// before one offers the other's session, and where a redirect's Location points.
#include "host/fetch_tls.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace tls = gea::host::fetch_tls;

namespace {

struct Session {
  int id = 0;
};

std::atomic<int> g_freed{0};
std::atomic<int> g_alive{0};

Session *make(int id) {
  ++g_alive;
  return new Session{id};
}

void release(Session *session) {
  ++g_freed;
  --g_alive;
  delete session;
}

void takeAndPut() {
  tls::SessionCache<Session> cache(4, release);
  assert(cache.take("api.example.com:443") == nullptr);
  assert(cache.put("api.example.com:443", make(1)).empty());
  assert(cache.size() == 1);

  // The entry leaves the cache while a connection offers it.
  Session *offered = cache.take("api.example.com:443");
  assert(offered && offered->id == 1);
  assert(cache.size() == 0);
  assert(cache.take("api.example.com:443") == nullptr && "a second connection meanwhile gets a full handshake");

  // Connected: the new session goes in, the offered one is freed.
  assert(cache.put("api.example.com:443", make(2)).empty());
  cache.discard(offered);
  Session *again = cache.take("api.example.com:443");
  assert(again && again->id == 2);
  cache.discard(again);

  // Only the same host and port.
  assert(cache.put("api.example.com:443", make(3)).empty());
  assert(cache.take("api.example.com:8443") == nullptr);
  assert(cache.take("other.example.com:443") == nullptr);
  assert(cache.put(std::string(), nullptr).empty() && "a null session stores nothing");
  assert(cache.size() == 1);
  std::puts("session cache: take and put OK");
}

void giveBack() {
  tls::SessionCache<Session> cache(4, release);
  assert(cache.put("h:443", make(1)).empty());

  // A connect that never got far (TCP failed) hands its session back.
  Session *offered = cache.take("h:443");
  assert(cache.giveBack("h:443", offered).empty());
  Session *back = cache.take("h:443");
  assert(back && back->id == 1);

  // A newer session stored meanwhile wins over the one handed back.
  assert(cache.put("h:443", make(2)).empty());
  const int freed = g_freed;
  assert(cache.giveBack("h:443", back).empty());
  assert(g_freed == freed + 1);
  Session *kept = cache.take("h:443");
  assert(kept && kept->id == 2);
  cache.discard(kept);

  // A put for a key already stored replaces and frees the older one.
  assert(cache.put("h:443", make(3)).empty());
  const int before = g_freed;
  assert(cache.put("h:443", make(4)).empty());
  assert(g_freed == before + 1 && cache.size() == 1);
  std::puts("session cache: give back and replace OK");
}

void eviction() {
  tls::SessionCache<Session> cache(2, release);
  assert(cache.put("a:443", make(1)).empty());
  assert(cache.put("b:443", make(2)).empty());
  assert(cache.put("a:443", make(3)).empty() && "storing a again makes b the oldest");
  assert(cache.put("c:443", make(4)) == "b:443");
  assert(cache.size() == 2);
  assert(cache.take("b:443") == nullptr);
  Session *a = cache.take("a:443");
  assert(a && a->id == 3);
  cache.discard(a);
  std::puts("session cache: oldest goes first OK");
}

void concurrent() {
  tls::SessionCache<Session> cache(4, release);
  std::vector<std::thread> workers;
  for (int w = 0; w < 4; ++w) {
    workers.emplace_back([&cache, w]() {
      const std::string key = w % 2 ? "a:443" : "b:443";
      for (int i = 0; i < 2000; ++i) {
        Session *offered = cache.take(key);
        if (i % 7 == 0) {
          cache.giveBack(key, offered);
        } else {
          cache.put(key, make(i));
          cache.discard(offered);
        }
      }
    });
  }
  for (auto &worker : workers) worker.join();
  assert(cache.size() <= 2);
  cache.clear();
  std::puts("session cache: four tasks at once OK");
}

void origins() {
  assert(tls::origin("https://API.Example.com/v1/x?y=1") == "https://api.example.com:443");
  assert(tls::origin("HTTPS://api.example.com:443/") == "https://api.example.com:443");
  assert(tls::origin("http://192.0.2.10:8812/objects/7") == "http://192.0.2.10:8812");
  assert(tls::origin("http://host") == "http://host:80");
  assert(tls::origin("https://[::1]:9443/x") == "https://[::1]:9443");
  assert(tls::origin("https://user:pw@host/x") == "https://host:443");
  assert(tls::origin("https://host") != tls::origin("http://host"));
  assert(tls::origin("https://host:8443") != tls::origin("https://host"));
  assert(tls::origin("no scheme").empty());
  std::puts("origins OK");
}

void locations() {
  const std::string from = "https://api.example.com/v1/notes/7?sig=secret";
  assert(tls::resolveLocation(from, "https://bucket.example.com/a?b=1") == "https://bucket.example.com/a?b=1");
  assert(tls::resolveLocation(from, "//cdn.example.com/x") == "https://cdn.example.com/x");
  assert(tls::resolveLocation(from, "/v2/notes/7") == "https://api.example.com/v2/notes/7");
  assert(tls::resolveLocation(from, "8") == "https://api.example.com/v1/notes/8");
  assert(tls::resolveLocation(from, "?page=2") == "https://api.example.com/v1/notes/7?page=2");
  assert(tls::resolveLocation("https://h:8443", "x") == "https://h:8443/x");
  assert(tls::resolveLocation(from, "").empty());
  std::puts("redirect locations OK");
}

}  // namespace

int main() {
  takeAndPut();
  giveBack();
  eviction();
  concurrent();
  origins();
  locations();
  assert(g_alive == 0 && "every session the cache held was freed once");
  std::puts("fetch TLS OK");
  return 0;
}
