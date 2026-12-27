// SPDX-License-Identifier: Apache-2.0
#pragma once

// What fetch and the streamed upload need to resume TLS sessions safely: a
// small cache of saved sessions keyed by host and port, the origin two URLs
// must share before one may offer the other's session, where a redirect
// points, and the gate that lets one new connection at a time make its
// handshake. Platform-free, so the desktop tests check it (test_fetch_tls.cpp).

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace gea::host::fetch_tls {

// Saved TLS sessions, one per key ("host:port"), at most `capacity` of them.
// Each entry goes to one connection at a time: take() removes it and the
// caller owns it until it hands it back with giveBack(), frees it with
// discard(), or stores the session its connection ended with through put().
// A handshake reads the session it offers, so an entry left in the cache
// could be freed by another task's put() while a handshake reads it. A second
// connection to the same host while the first holds the entry finds none and
// makes a full handshake.
//
// `Session` is esp_tls_client_session_t on a board, and `release` frees one
// (esp_tls_free_client_session). The cache owns what it holds and frees the
// least recently stored entry when another key needs room.
template <typename Session>
class SessionCache {
 public:
  using Release = void (*)(Session *);

  SessionCache(std::size_t capacity, Release release) : capacity_(capacity ? capacity : 1), release_(release) {}
  SessionCache(const SessionCache &) = delete;
  SessionCache &operator=(const SessionCache &) = delete;
  ~SessionCache() { clear(); }

  // The saved session for `key`, now the caller's; null when there is none.
  Session *take(const std::string &key) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
      if (it->key != key) continue;
      Session *session = it->session;
      entries_.erase(it);
      return session;
    }
    return nullptr;
  }

  // Stores the session a connection to `key` ended with, freeing any entry
  // already there for the key. Returns the key of the entry it freed to make
  // room, or "" when none had to go. A null session stores nothing.
  std::string put(const std::string &key, Session *session) {
    if (!session) return {};
    std::lock_guard<std::mutex> lock(mutex_);
    return store(key, session, true);
  }

  // Hands back a taken session whose connection never got as far as a new
  // one. It goes back only while no newer session for the key arrived;
  // otherwise it is freed. Returns what put() returns.
  std::string giveBack(const std::string &key, Session *session) {
    if (!session) return {};
    std::lock_guard<std::mutex> lock(mutex_);
    return store(key, session, false);
  }

  // Frees a taken session that will not be stored again.
  void discard(Session *session) {
    if (session && release_) release_(session);
  }

  std::size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
  }

  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &entry : entries_) discard(entry.session);
    entries_.clear();
  }

 private:
  struct Entry {
    std::string key;
    Session *session = nullptr;
    std::uint64_t stored = 0;
  };

  std::string store(const std::string &key, Session *session, bool replace) {
    for (auto &entry : entries_) {
      if (entry.key != key) continue;
      if (!replace) {
        discard(session);
        return {};
      }
      discard(entry.session);
      entry.session = session;
      entry.stored = ++clock_;
      return {};
    }
    std::string evicted;
    if (entries_.size() >= capacity_) {
      auto oldest = entries_.begin();
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->stored < oldest->stored) oldest = it;
      }
      evicted = oldest->key;
      discard(oldest->session);
      entries_.erase(oldest);
    }
    entries_.push_back(Entry{key, session, ++clock_});
    return evicted;
  }

  mutable std::mutex mutex_;
  std::vector<Entry> entries_;
  std::size_t capacity_;
  Release release_;
  std::uint64_t clock_ = 0;
};

// One new connection at a time across fetch's tasks, because two TLS
// handshakes at once can exhaust the heap. A request that must connect takes a
// Turn first and gives it back as soon as its connection is up, before it
// sends anything: the server may take long to answer, and the other tasks'
// connects must not wait for that. When the connect fails, the Turn ends with
// its attempt.
class ConnectGate {
 public:
  class Turn {
   public:
    // No turn: a request that rides a connection already open.
    Turn() = default;
    explicit Turn(ConnectGate &gate) : lock_(gate.mutex_) {}

    // The connection is up, or the attempt ended without one: the next
    // connect may start. Safe to call again, and on no turn.
    void release() {
      if (lock_.owns_lock()) lock_.unlock();
    }

    bool held() const { return lock_.owns_lock(); }

   private:
    std::unique_lock<std::mutex> lock_;
  };

 private:
  std::mutex mutex_;
};

namespace detail {

inline std::string lowered(std::string text) {
  for (auto &c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

// Splits `scheme://authority` off a URL; false when it has no scheme. A "://"
// inside a path or query, as in `/login?next=https://host/`, is not one.
inline bool splitUrl(const std::string &url, std::string &scheme, std::string &authority, std::string &rest) {
  const std::size_t colon = url.find_first_of(":/?#");
  if (colon == std::string::npos || colon == 0 || url.compare(colon, 3, "://") != 0) return false;
  scheme = lowered(url.substr(0, colon));
  const std::size_t start = colon + 3;
  const std::size_t end = url.find_first_of("/?#", start);
  authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
  rest = end == std::string::npos ? std::string() : url.substr(end);
  return true;
}

}  // namespace detail

// `scheme://host:port`, lowercased, with the port written out (80 for http,
// 443 for https when the URL names none) and any credentials left out. Two
// URLs may share a connection or a TLS session only when this matches; ""
// for a URL without a scheme.
inline std::string origin(const std::string &url) {
  std::string scheme;
  std::string authority;
  std::string rest;
  if (!detail::splitUrl(url, scheme, authority, rest)) return {};
  const std::size_t at = authority.rfind('@');
  if (at != std::string::npos) authority = authority.substr(at + 1);
  std::string host = authority;
  std::string port;
  if (!authority.empty() && authority.front() == '[') {
    const std::size_t close = authority.find(']');
    host = authority.substr(0, close == std::string::npos ? std::string::npos : close + 1);
    if (close != std::string::npos && close + 1 < authority.size() && authority[close + 1] == ':') {
      port = authority.substr(close + 2);
    }
  } else {
    const std::size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
      host = authority.substr(0, colon);
      port = authority.substr(colon + 1);
    }
  }
  if (port.empty()) port = scheme == "https" ? "443" : scheme == "http" ? "80" : "";
  return scheme + "://" + detail::lowered(host) + ":" + port;
}

// The URL a redirect's Location names, from the URL that answered it: an
// absolute URL as it is, `//host/path` with the answering scheme, `/path` on
// the answering origin, and anything else relative to the answering path's
// directory. The answering URL's query and fragment are never carried over.
inline std::string resolveLocation(const std::string &url, const std::string &location) {
  std::string scheme;
  std::string authority;
  std::string rest;
  if (location.empty() || !detail::splitUrl(url, scheme, authority, rest)) return location;
  std::string probe;
  std::string probeAuthority;
  std::string probeRest;
  if (detail::splitUrl(location, probe, probeAuthority, probeRest)) return location;
  if (location.size() >= 2 && location[0] == '/' && location[1] == '/') return scheme + ":" + location;
  const std::string base = scheme + "://" + authority;
  if (location[0] == '/') return base + location;
  std::string path = rest.substr(0, rest.find_first_of("?#"));
  if (location[0] == '?') return base + (path.empty() ? "/" : path) + location;
  const std::size_t slash = path.rfind('/');
  const std::string directory = slash == std::string::npos ? "/" : path.substr(0, slash + 1);
  return base + directory + location;
}

}  // namespace gea::host::fetch_tls
