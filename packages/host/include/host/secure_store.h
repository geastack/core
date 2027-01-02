// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "platform/internal_stack.h"
#include "services/storage_service.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gea::host {

// A small byte store for secrets (TS `SecureStore`, core
// runtime/secure-store.ts): tokens, keys, anything an app would not put in
// localStorage. On ESP32 it is its own NVS namespace on StorageService, which
// NVS encryption covers when the app turns it on (encrypted() says whether it
// is); every other target keeps it in memory for the life of the process and
// reports encrypted() false.
//
// Keys are 1-15 printable ASCII characters, the same rule as checkKey() in
// secure-store.ts. NVS takes 15 bytes, and looks a longer key up by its first
// 15. Every call is a flash operation on ESP32, so it runs on an internal-RAM
// stack, like localStorage's flush.
namespace secure_store {
inline constexpr std::size_t kMaxKeyLength = 15;

inline bool validKey(const std::string &key) {
  if (key.empty() || key.size() > kMaxKeyLength) return false;
  for (char c : key)
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e) return false;
  return true;
}

#ifndef ESP_PLATFORM
struct Memory {
  std::mutex mutex;
  std::vector<std::pair<std::string, std::vector<std::uint8_t>>> entries;
};
inline Memory &memory() {
  static Memory instance;
  return instance;
}
#endif
}  // namespace secure_store

struct SecureStoreFacade {
  using Read = gea::framework::services::StorageService::SecureRead;

  // Found fills `out`; Absent means nothing is stored under the key; Failed
  // means that the key is not valid, that this could not be told, or that the
  // value could not be read.
  Read get(const std::string &key, std::vector<std::uint8_t> &out) const {
    out.clear();
    if (!secure_store::validKey(key)) return Read::Failed;
#ifdef ESP_PLATFORM
    Read result = Read::Failed;
    gea::platform::onInternalStack([&] { result = gea::framework::services::StorageService::secureGet(key.c_str(), out); });
    return result;
#else
    auto &memory = secure_store::memory();
    std::lock_guard<std::mutex> lock(memory.mutex);
    for (const auto &entry : memory.entries)
      if (entry.first == key) {
        out = entry.second;
        return Read::Found;
      }
    return Read::Absent;
#endif
  }

  bool set(const std::string &key, const std::vector<std::uint8_t> &value) const {
    if (!secure_store::validKey(key)) return false;
#ifdef ESP_PLATFORM
    bool ok = false;
    gea::platform::onInternalStack([&] {
      ok = gea::framework::services::StorageService::secureSet(key.c_str(), value.data(), value.size());
    });
    return ok;
#else
    auto &memory = secure_store::memory();
    std::lock_guard<std::mutex> lock(memory.mutex);
    for (auto &entry : memory.entries)
      if (entry.first == key) {
        entry.second = value;
        return true;
      }
    memory.entries.emplace_back(key, value);
    return true;
#endif
  }

  // True when the key is gone afterwards, whether or not it was there.
  bool remove(const std::string &key) const {
    if (!secure_store::validKey(key)) return false;
#ifdef ESP_PLATFORM
    bool ok = false;
    gea::platform::onInternalStack([&] { ok = gea::framework::services::StorageService::secureRemove(key.c_str()); });
    return ok;
#else
    auto &memory = secure_store::memory();
    std::lock_guard<std::mutex> lock(memory.mutex);
    for (auto it = memory.entries.begin(); it != memory.entries.end(); ++it)
      if (it->first == key) {
        memory.entries.erase(it);
        break;
      }
    return true;
#endif
  }

  bool clear() const {
#ifdef ESP_PLATFORM
    bool ok = false;
    gea::platform::onInternalStack([&] { ok = gea::framework::services::StorageService::secureClear(); });
    return ok;
#else
    auto &memory = secure_store::memory();
    std::lock_guard<std::mutex> lock(memory.mutex);
    memory.entries.clear();
    return true;
#endif
  }

  // Whether the store is encrypted at rest: NVS encryption is on and NVS came
  // up with its keys.
  bool encrypted() const {
#ifdef ESP_PLATFORM
    return gea::framework::services::StorageService::secureEncrypted();
#else
    return false;
#endif
  }
};

inline constexpr SecureStoreFacade SecureStore{};

}  // namespace gea::host
